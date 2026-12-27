#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 OR CECILL-B
"""Measures the start-up time and memory of a WebFront application with a native window (#857, docs/PERFORMANCE.md).

The program is started N times with WEBFRONT_STARTUP_TRACE=1, with empty cache, data and configuration directories
(cold) or after one priming start (warm). Each start is stopped once its window is shown and its page painted, after
the memory of its process tree was sampled. Linux only; nothing here sets a limit.

    StartupBenchmark.py --program build/examples/WebFrontLifeEmbedded --runs 10 --json result.json
"""
import argparse
import json
import os
import pathlib
import platform
import queue
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import time

TRACE = re.compile(r"WebFront startup(?: \((?P<page>[^)]*)\))?: (?P<name>.+?) at (?P<ms>-?\d+) ms")
CACHES = ("cache", "data", "config")


def parse_milestone(line):
    """(name, milliseconds) of a trace line of the application's own window, None otherwise."""
    found = TRACE.search(line)
    if not found or found.group("page") is not None:
        return None
    return found.group("name"), int(found.group("ms"))


def summarize(values):
    ordered = sorted(values)
    quartiles = statistics.quantiles(ordered, n=4, method="inclusive") if len(ordered) > 1 else [ordered[0]] * 3
    return {"median": statistics.median(ordered), "min": ordered[0], "max": ordered[-1],
            "p25": quartiles[0], "p75": quartiles[2], "values": values}


def parse_smaps_rollup(text):
    """PSS, RSS and USS (private pages) in kibibytes."""
    fields = {}
    for line in text.splitlines():
        words = line.split()
        if len(words) >= 3 and words[0].endswith(":") and words[1].isdigit():
            fields[words[0][:-1]] = int(words[1])
    return {"pss": fields.get("Pss", 0), "rss": fields.get("Rss", 0),
            "uss": fields.get("Private_Clean", 0) + fields.get("Private_Dirty", 0)}


def process_table(proc=pathlib.Path("/proc")):
    """pid -> (parent, session)."""
    table = {}
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            stat = (entry / "stat").read_text()
        except OSError:
            continue
        fields = stat[stat.rfind(")") + 2:].split()  # the command name may contain spaces
        table[int(entry.name)] = (int(fields[1]), int(fields[3]))
    return table


def process_tree(root, table):
    """The root, its descendants and the processes of the session it leads (a sandbox helper may be reparented)."""
    found = {root} | {pid for pid, (_, session) in table.items() if session == root}
    grown = True
    while grown:
        grown = False
        for pid, (parent, _) in table.items():
            if parent in found and pid not in found:
                found.add(pid)
                grown = True
    return sorted(found)


def process_name(pid, proc=pathlib.Path("/proc")):
    try:
        arguments = (proc / str(pid) / "cmdline").read_bytes().split(b"\0")
        if arguments and arguments[0]:
            return os.path.basename(arguments[0].decode(errors="replace"))
        return (proc / str(pid) / "comm").read_text().strip()
    except OSError:
        return None


def sample_memory(root, program_name):
    processes, unreadable = {}, []
    for pid in process_tree(root, process_table()):
        name = program_name if pid == root else process_name(pid)
        if name is None:
            continue
        try:
            usage = parse_smaps_rollup(pathlib.Path(f"/proc/{pid}/smaps_rollup").read_text())
        except OSError:
            unreadable.append(name)
            continue
        entry = processes.setdefault(name, {"pss": 0, "rss": 0, "uss": 0})
        for key in entry:
            entry[key] += usage[key]
    total = {key: sum(entry[key] for entry in processes.values()) for key in ("pss", "rss", "uss")}
    return {"total": total, "processes": processes, "unreadable": unreadable}


def stop(application):
    """Ends the application and everything it started."""
    pids = process_tree(application.pid, process_table())
    for signal_number in (signal.SIGTERM, signal.SIGKILL):
        for pid in pids:
            try:
                os.kill(pid, signal_number)
            except OSError:
                pass
        try:
            application.wait(timeout=3)
        except subprocess.TimeoutExpired:
            continue
        if not any(pathlib.Path(f"/proc/{pid}").exists() for pid in pids):
            return
        time.sleep(0.3)


def start_once(command, environment, directory, args):
    """One start: the milestones, and the memory `settle` seconds after the last awaited one."""
    started = {name: str(directory / name) for name in CACHES}
    env = dict(environment, WEBFRONT_STARTUP_TRACE="1", XDG_CACHE_HOME=started["cache"],
               XDG_DATA_HOME=started["data"], XDG_CONFIG_HOME=started["config"])
    env.setdefault("WEBFRONT_PORT", "0")
    for path in started.values():
        os.makedirs(path, exist_ok=True)
    application = subprocess.Popen(command, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace", start_new_session=True)
    lines = queue.Queue()

    def read():
        for line in application.stdout:
            lines.put(line)
        lines.put(None)

    threading.Thread(target=read, daemon=True).start()
    milestones, output = {}, []
    deadline = time.monotonic() + args.timeout
    waiting = set(args.until)
    try:
        while waiting:
            try:
                line = lines.get(timeout=max(0.0, deadline - time.monotonic()))
            except queue.Empty:
                raise RuntimeError(f"no {', '.join(sorted(waiting))} after {args.timeout} s:\n{''.join(output)}")
            if line is None:
                raise RuntimeError(f"the program ended with {application.wait()} before {', '.join(sorted(waiting))}:\n{''.join(output)}")
            output.append(line)
            milestone = parse_milestone(line)
            if milestone:
                milestones.setdefault(*milestone)
                waiting.discard(milestone[0])
        end = time.monotonic() + args.settle
        while time.monotonic() < end:  # late milestones are still read
            try:
                line = lines.get(timeout=max(0.0, end - time.monotonic()))
            except queue.Empty:
                break
            if line is None:
                raise RuntimeError(f"the program ended with {application.wait()} while it settled:\n{''.join(output)}")
            milestone = parse_milestone(line)
            if milestone:
                milestones.setdefault(*milestone)
        memory = sample_memory(application.pid, os.path.basename(command[0]))
    finally:
        stop(application)
    return {"milestones": milestones, "memory": memory}


def run_series(command, environment, temperature, scratch, args):
    runs = []
    warm = scratch / "warm"
    if temperature == "warm":
        start_once(command, environment, warm, args)  # fills the profile and the shader, font and plugin caches
    for index in range(args.runs):
        directory = warm if temperature == "warm" else scratch / f"cold-{index}"
        if temperature == "cold":
            shutil.rmtree(directory, ignore_errors=True)
        runs.append(start_once(command, environment, directory, args))
        print(f"{temperature} start {index + 1}/{args.runs}", file=sys.stderr, flush=True)
    return aggregate(runs)


def aggregate(runs):
    names = []
    for run in runs:
        names += [name for name in run["milestones"] if name not in names]
    milestones = {name: summarize([run["milestones"][name] for run in runs if name in run["milestones"]])
                  for name in names}
    processes = sorted({name for run in runs for name in run["memory"]["processes"]})
    empty = {"pss": 0, "rss": 0, "uss": 0}
    memory = {name: {key: statistics.median([run["memory"]["processes"].get(name, empty)[key] for run in runs])
                     for key in empty} for name in processes}
    memory["total"] = {key: statistics.median([run["memory"]["total"][key] for run in runs]) for key in empty}
    unreadable = sorted({name for run in runs for name in run["memory"]["unreadable"]})
    samples = [{"total": run["memory"]["total"], "processes": run["memory"]["processes"]} for run in runs]
    return {"runs": len(runs), "milestones": milestones, "memoryKiB": memory, "memorySamplesKiB": samples,
            "unreadable": unreadable}


def table(temperature, series):
    lines = [f"{temperature} cache, {series['runs']} starts", f"{'milestone':32}{'median':>9}{'min':>8}{'max':>8}"]
    for name, value in sorted(series["milestones"].items(), key=lambda item: item[1]["median"]):
        lines.append(f"{name:32}{value['median']:>9.0f}{value['min']:>8}{value['max']:>8}")
    lines.append(f"{'process (MiB)':32}{'PSS':>9}{'RSS':>8}{'USS':>8}")
    for name, value in series["memoryKiB"].items():
        lines.append(f"{name:32}{value['pss'] / 1024:>9.0f}{value['rss'] / 1024:>8.0f}{value['uss'] / 1024:>8.0f}")
    if series["unreadable"]:
        lines.append("memory not readable for: " + ", ".join(series["unreadable"]))
    return "\n".join(lines)


def size_line(program, size):
    return f"{program}: {size} bytes ({size / 1024 / 1024:.2f} MiB)"


def host_description():
    processor = ""
    try:
        for line in pathlib.Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                processor = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    return {"system": platform.platform(), "processor": processor, "processors": os.cpu_count(),
            "session": os.environ.get("XDG_SESSION_TYPE", ""), "loadAverage": list(os.getloadavg())}


def parse_arguments(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--program", required=True, help="the application, built for distribution to be representative")
    parser.add_argument("--runs", type=int, default=10)
    parser.add_argument("--temperature", choices=("cold", "warm", "both"), default="both")
    parser.add_argument("--settle", type=float, default=5.0, help="seconds between the last milestone and the memory sample")
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--until", action="append", help="milestone to wait for (default: window shown, and the page's first contentful paint)")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--json", help="write the result to this file")
    parser.add_argument("--baseline", help="compare the cold series with this file, and exit 1 when a figure is over its limit")
    parser.add_argument("argument", nargs="*", help="arguments of the program, after --")
    args = parser.parse_args(arguments)
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    args.until = args.until or ["window shown", "page first contentful paint"]
    return args


def compare(result, baseline):
    """The lines that compare a result with a baseline, and whether a figure is over its tolerance. A figure that the
    result does not have is over it: a comparison that measured nothing must not pass."""
    series = result["series"].get("cold", {})
    measured = {"programBytes": result.get("programBytes"),
                "totalPssKiB": series.get("memoryKiB", {}).get("total", {}).get("pss")}
    lines, over = [], False
    if unreadable := series.get("unreadable"):  # the total leaves those processes out: it says nothing
        measured["totalPssKiB"] = None
        lines.append("memory not readable for: " + ", ".join(unreadable))
    for name, value in measured.items():
        expected = baseline[name]["value"]
        limit = expected * (1 + baseline[name]["tolerance"])
        if value is None:
            lines.append(f"{name}: not measured")
            over = True
            continue
        verdict = "over its limit" if value > limit else "within its limit"
        over = over or value > limit
        lines.append(f"{name}: {value:.0f}, baseline {expected} ({(value - expected) / expected:+.1%}), {verdict} of {limit:.0f}")
    return lines, over


def main(arguments=None):
    args = parse_arguments(arguments)
    baseline = None
    if args.baseline:
        baseline = json.loads(pathlib.Path(args.baseline).read_text(encoding="utf-8"))
    program = os.path.abspath(args.program)
    environment = dict(os.environ)
    environment.update(entry.split("=", 1) for entry in args.env)
    command = [program, *args.argument]
    result = {"program": os.path.basename(program), "programBytes": os.path.getsize(program),
              "settleSeconds": args.settle, "host": host_description(), "series": {}}
    print(size_line(result["program"], result["programBytes"]), flush=True)
    with tempfile.TemporaryDirectory(prefix="wf-startup-", ignore_cleanup_errors=True) as scratch:
        for temperature in ("cold", "warm") if args.temperature == "both" else (args.temperature,):
            series = run_series(command, environment, temperature, pathlib.Path(scratch), args)
            result["series"][temperature] = series
            print(table(temperature, series), flush=True)
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(result, indent=1) + "\n")
    if baseline:
        lines, over = compare(result, baseline)
        print("\n".join(["against " + args.baseline, *lines]), flush=True)
        return 1 if over else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
