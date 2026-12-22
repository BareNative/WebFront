#!/usr/bin/env python3
"""Writes the summary of a CI job: how long its phases took, its slowest CTest cases and what the compiler cache did (#966).

It reads the JUnit reports CTest wrote (`--output-junit`), and optionally the statistics of `sccache` and the compiler
that the build directory records. It prints Markdown, meant for `$GITHUB_STEP_SUMMARY`, and never fails a job: what is
missing (a build that failed before any test ran) is said as missing.

    python3 test/tools/CiTimings.py --junit 'build/test-results-*.xml' --phase Build=312 --build-dir build \
        --sccache-stats sccache.json
"""
import argparse
import glob
import json
import pathlib
import re
import sys
import xml.etree.ElementTree as ElementTree


def read_cases(paths):
    """The (name, seconds, outcome) of every execution in the JUnit reports; an unreadable report is reported and skipped."""
    executions = []
    for path in paths:
        try:
            root = ElementTree.parse(path).getroot()
        except (OSError, ElementTree.ParseError) as error:
            print(f"CiTimings: {path}: {error}", file=sys.stderr)
            continue
        for case in root.iter("testcase"):
            if case.find("failure") is not None or case.get("status") == "fail":
                outcome = "failed"
            elif case.find("skipped") is not None or case.get("status") in ("notrun", "disabled"):
                outcome = "skipped"
            else:
                outcome = "passed"
            executions.append((case.get("name", ""), float(case.get("time") or 0), outcome))
    return executions


def slowest(executions, count):
    """The longest execution of each case, longest first."""
    longest = {}
    for name, seconds, _ in executions:
        longest[name] = max(seconds, longest.get(name, 0.0))
    return sorted(longest.items(), key=lambda item: (-item[1], item[0]))[:count]


def duration(seconds):
    minutes, rest = divmod(int(round(seconds)), 60)
    return f"{minutes} min {rest:02d} s" if minutes else f"{rest} s"


def compiler_of(build_dir):
    """The compiler CMake identified for the build directory, or None."""
    for path in sorted(pathlib.Path(build_dir).glob("CMakeFiles/*/CMakeCXXCompiler.cmake")):
        text = path.read_text(encoding="utf-8", errors="replace")
        fields = dict(re.findall(r'set\(CMAKE_CXX_COMPILER_(ID|VERSION) "([^"]*)"\)', text))
        if "ID" in fields:
            return f"{fields['ID']} {fields.get('VERSION', '')}".strip()
    return None


def cache_line(path):
    """What `sccache --show-stats --stats-format=json` says of the hits, or None."""
    try:
        stats = json.loads(pathlib.Path(path).read_text(encoding="utf-8-sig"))["stats"]
        hits = sum(stats["cache_hits"]["counts"].values())
        misses = sum(stats["cache_misses"]["counts"].values())
    except (OSError, UnicodeError, ValueError, KeyError, TypeError, AttributeError):
        return None
    if hits + misses == 0:
        return "no compilation asked the cache"
    return f"{hits} hits, {misses} misses ({100 * hits / (hits + misses):.0f} % hits)"


def summary(executions, phases, compiler, cache, count, title):
    lines = [f"### {title}", ""]
    if compiler:
        lines.append(f"Compiler: {compiler}.")
    if cache:
        lines.append(f"Compiler cache: {cache}.")
    for name, seconds in phases:
        lines.append(f"{name}: {duration(seconds)}.")
    if not executions:
        lines += ["", "No CTest report: the job stopped before its tests."]
        return "\n".join(lines) + "\n"
    failed = sum(1 for _, _, outcome in executions if outcome == "failed")
    skipped = sum(1 for _, _, outcome in executions if outcome == "skipped")
    total = sum(seconds for _, seconds, _ in executions)
    lines += [f"Tests: {len(executions)} executions, {failed} failed, {skipped} skipped, {duration(total)} of worker time.",
              "", "| Slowest cases | Duration |", "| --- | ---: |"]
    lines += [f"| {name.replace('|', chr(92) + '|')} | {seconds:.1f} s |" for name, seconds in slowest(executions, count)]
    return "\n".join(lines) + "\n"


def phase(value):
    name, separator, seconds = value.partition("=")
    if not separator or not name:
        raise argparse.ArgumentTypeError(f"'{value}' is not NAME=SECONDS")
    try:
        return name, float(seconds) if seconds else None
    except ValueError:
        raise argparse.ArgumentTypeError(f"'{value}' is not NAME=SECONDS") from None


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--junit", nargs="+", default=[], help="JUnit reports or glob patterns")
    parser.add_argument("--phase", type=phase, action="append", default=[], help="NAME=SECONDS; an empty value is left out")
    parser.add_argument("--build-dir", help="build directory whose compiler is named")
    parser.add_argument("--sccache-stats", help="output of sccache --show-stats --stats-format=json")
    parser.add_argument("--slowest", type=int, default=10)
    parser.add_argument("--title", default="Build and test timings")
    options = parser.parse_args(arguments)
    paths = sorted({path for pattern in options.junit for path in glob.glob(pattern)})
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")  # also on Windows
    sys.stdout.write(summary(read_cases(paths), [item for item in options.phase if item[1] is not None],
                             compiler_of(options.build_dir) if options.build_dir else None,
                             cache_line(options.sccache_stats) if options.sccache_stats else None,
                             options.slowest, options.title))


if __name__ == "__main__":
    main()
