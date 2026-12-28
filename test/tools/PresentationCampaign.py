#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 OR CECILL-B
"""Cadence of the Linux native rendering example on the screen of a GNOME session (docs/NATIVE_RENDERING_LINUX.md).

The example's window is opened on the screen of the running session, once per layout (panel, static-hud, animated-hud), per
backend (native Wayland, or an X11 client through Xwayland) and per repetition, interleaved so that a drift of the machine's
load reaches every layout alike. No event is injected. Times that observe the display:

* Wayland: the compositor's `wp_presentation` events for the window's surface, read from the protocol log
  (`WAYLAND_DEBUG=client`), limited to the span of the engine's frames (both are CLOCK_MONOTONIC). GTK's own presentation
  times are estimates there and are not used.
* X11: the window manager's report, as the example's `--report` records it (`_NET_WM_FRAME_TIMINGS`).

A run is discarded when the session is locked, the screen saver is active or the screen is off before or after it, when the
program fails, or when the window stopped being presented: a covered window is not repainted, so a second without any presented
frame, or presented times that do not span the engine's run, discard it. A layout that is only slow keeps presenting: its run is
kept, with a warning under 90 % of the expected frames. A run is also discarded when the scene it rendered is not the size asked
for (a window the screen constrains): the layouts would not do the same work. With --change-screen the window visits another
monitor for 1 s in the middle of each run; it must fit on both. GNOME only:
the state comes from logind, org.gnome.ScreenSaver and org.gnome.Mutter.DisplayConfig. Linux only; nothing here sets a limit.

    PresentationCampaign.py --program build/examples/WebFrontNativeRendering --json result.json \
        --size wayland=1100x677,x11=1100x640 --size wayland=2560x1477,x11=2560x1440
"""
import argparse
import datetime
import glob
import json
import math
import os
import pathlib
import platform
import re
import resource
import subprocess
import sys
import tempfile
import threading
import time

LAYOUTS = ('panel', 'static-hud', 'animated-hud')
# Variables a Snap-packaged terminal or editor leaves behind, which break GTK and WebKit; the renderer is the platform's choice.
REMOVED = ('GIO_MODULE_DIR', 'GTK_PATH', 'GTK_EXE_PREFIX', 'GTK_IM_MODULE_FILE', 'GSETTINGS_SCHEMA_DIR', 'LOCPATH', 'XDG_DATA_DIRS',
           'GSK_RENDERER')
UNLOCKED = {'lockedHint': 'no', 'screenSaver': '(false,)', 'powerSaveMode': '(<0>,)'}


def command(*arguments):
    return subprocess.run(arguments, capture_output=True, text=True, check=False).stdout.strip()


def graphical_session():
    for line in command('loginctl', 'list-sessions', '--no-legend').splitlines():
        identifier = line.split()[0]
        properties = dict(entry.split('=', 1) for entry in
                          command('loginctl', 'show-session', identifier, '-p', 'Type', '-p', 'Active').splitlines())
        if properties.get('Active') == 'yes' and properties.get('Type') in ('wayland', 'x11'):
            return identifier
    sys.exit('no active graphical session')


def mutter(method, *arguments):
    return command('gdbus', 'call', '--session', '--dest', 'org.gnome.Mutter.DisplayConfig', '--object-path',
                   '/org/gnome/Mutter/DisplayConfig', '--method', method, *arguments)


def session_state(session):
    return {
        'lockedHint': command('loginctl', 'show-session', session, '-p', 'LockedHint', '--value'),
        'screenSaver': command('gdbus', 'call', '--session', '--dest', 'org.gnome.ScreenSaver', '--object-path',
                               '/org/gnome/ScreenSaver', '--method', 'org.gnome.ScreenSaver.GetActive'),
        'powerSaveMode': mutter('org.freedesktop.DBus.Properties.Get', 'org.gnome.Mutter.DisplayConfig', 'PowerSaveMode'),
    }


def screens():
    """Each monitor's current mode, then its place in the logical layout (scale, rotation, primary)."""
    state = mutter('org.gnome.Mutter.DisplayConfig.GetCurrentState')
    mode = re.compile(r"\('([0-9]+x[0-9]+@[0-9.]+(?:\+vrr)?)', [0-9]+, [0-9]+, [0-9.]+, [0-9.]+, \[[^\]]*\], "
                      r"(?:@a\{sv\} )?\{[^}]*'is-current'")
    monitor = re.compile(r"\(\('([^']+)', '[^']*', '([^']*)', '[^']*'\), \[")
    logical = re.compile(r"\(-?[0-9]+, -?[0-9]+, ([0-9.]+), (?:uint32 )?([0-9]+), (true|false), \[\('([^']+)'")
    found = {}
    starts = [(match.start(), match[1], match[2]) for match in monitor.finditer(state)]
    for match in mode.finditer(state):
        owner = [entry for entry in starts if entry[0] < match.start()]
        if owner:
            found[owner[-1][1]] = {'connector': owner[-1][1], 'product': owner[-1][2], 'mode': match[1]}
    for match in logical.finditer(state):
        if match[4] in found:
            found[match[4]].update(scale=float(match[1]), transform=int(match[2]), primary=match[3] == 'true')
    return list(found.values())


def percentile(ordered, p):
    return ordered[min(len(ordered), max(1, math.ceil(p * len(ordered)))) - 1]


def cadence(stamps_ns, rate):
    """Nearest-rank percentiles, as webfront::graphics::measure computes them."""
    intervals = [(b - a) / 1e6 for a, b in zip(stamps_ns, stamps_ns[1:])]
    if not intervals:
        return {'presented': len(stamps_ns)}
    ordered = sorted(intervals)
    return {
        'presented': len(stamps_ns),
        'presentedHz': round((len(stamps_ns) - 1) / ((stamps_ns[-1] - stamps_ns[0]) / 1e9), 3),
        'intervalMs': {name: round(percentile(ordered, p), 3) for name, p in (('p50', .5), ('p95', .95), ('p99', .99))}
        | {'max': round(ordered[-1], 3)},
        'missedIntervals': sum(1 for value in intervals if value > 1.5 * 1000 / rate),
    }


def wayland_feedback(log, first_ns, last_ns):
    """The wp_presentation events of the surface that was presented most (the window's), between two CLOCK_MONOTONIC instants."""
    surfaces, events, clocks = {}, [], set()
    request = re.compile(r'-> wp_presentation#\d+\.feedback\(wl_surface[#@](\d+), new id wp_presentation_feedback[#@](\d+)\)')
    presented = re.compile(r'wp_presentation_feedback[#@](\d+)\.presented\((\d+), (\d+), (\d+), (\d+), (\d+), (\d+), (\d+)\)')
    discarded = re.compile(r'wp_presentation_feedback[#@](\d+)\.discarded\(\)')
    clock = re.compile(r'wp_presentation#\d+\.clock_id\((\d+)\)')
    with open(log, errors='replace') as lines:
        for line in lines:
            if found := request.search(line):
                surfaces[found[2]] = found[1]
            elif found := presented.search(line):
                high, low, nanoseconds, refresh, _, _, flags = map(int, found.groups()[1:])
                events.append((surfaces.get(found[1]), ((high << 32) | low) * 10**9 + nanoseconds, refresh, flags))
            elif found := discarded.search(line):
                events.append((surfaces.get(found[1]), None, None, None))
            elif found := clock.search(line):
                clocks.add(int(found[1]))
    counts = {}
    for surface, stamp, _, _ in events:
        if stamp is not None:
            counts[surface] = counts.get(surface, 0) + 1
    if not counts:
        return [], {'clockIds': sorted(clocks), 'refreshNs': [], 'flags': {}, 'discarded': 0}
    window = max(counts, key=counts.get)
    inside, stamps, refreshes, flags, dropped, pending = False, [], set(), {}, 0, 0
    for surface, stamp, refresh, bits in events:
        if surface != window:
            continue
        if stamp is None:
            pending += inside  # counted only if a presented frame of the span follows
            continue
        inside = first_ns <= stamp <= last_ns
        if inside:
            stamps.append(stamp)
            refreshes.add(refresh)
            flags[bits] = flags.get(bits, 0) + 1
            dropped, pending = dropped + pending, 0
    # wp_presentation_feedback.kind: 1 vsync, 2 hardware clock, 4 hardware completion, 8 zero copy.
    return sorted(stamps), {'clockIds': sorted(clocks), 'refreshNs': sorted(refreshes), 'flags': flags, 'discarded': dropped}


def rejection(stamps, produced, completed, clocks, rate, seconds):
    """Why the presented times of a run are no measure of its layout, or None, and what to keep in mind about them."""
    if clocks is not None and clocks != [1]:  # CLOCK_MONOTONIC, the clock of the engine's stamps
        return f'the presentation clock of the compositor is not CLOCK_MONOTONIC: {clocks}', None
    if max(completed) - min(produced) < 0.9 * seconds * 1e9:  # a slow engine still runs that long: a window closed early does not
        return f'the engine ran {(max(completed) - min(produced)) / 1e9:.1f} s of {seconds:g}: the run ended early', None
    if len(stamps) < 2 or stamps[-1] - stamps[0] < 0.9 * (max(completed) - min(produced)):
        return f'{len(stamps)} frames presented, not over the whole run: the window was covered or not painted', None
    longest = max(b - a for a, b in zip(stamps, stamps[1:]))
    if longest > 10**9:
        return f'nothing was presented for {longest / 1e9:.1f} s: the window was covered or not painted', None
    if len(stamps) < 0.9 * rate * seconds:
        return None, f'only {len(stamps)} of {round(rate * seconds)} expected frames were presented'
    return None, None


def scene_size(output, requested):
    """The size of the scene the run rendered, and why it cannot be compared, or None. The height asked for includes the title
    bar where the client draws it (Wayland)."""
    width, height = (int(value) for value in requested.split('x'))
    for line in output:
        if found := re.match(r'scene (\d+)x(\d+),', line):
            actual = (int(found[1]), int(found[2]))
            if actual[0] != width or not height - 64 <= actual[1] <= height:
                return list(actual), f'the scene was {actual[0]}x{actual[1]}, not the size asked for ({requested}): the window was constrained'
            return list(actual), None
    return None, 'the program did not say the size of its scene'


def compare_scenes(runs):
    """Discards the runs whose scene is not the one most of their group rendered (same size asked for, same backend): the
    height allowed for a title bar must not let two layouts with different scenes be compared."""
    groups = {}
    for run in runs:
        if 'discarded' not in run:
            groups.setdefault((run['size'], run['backend']), []).append(run)
    for group in groups.values():
        scenes = [tuple(run['scene']) for run in group]
        usual = max(sorted(set(scenes), reverse=True), key=scenes.count)  # a tie goes to the larger, unconstrained scene
        for run, scene in zip(group, scenes):
            if scene != usual:
                run['discarded'] = f'the scene was {scene[0]}x{scene[1]}, other layouts rendered {usual[0]}x{usual[1]}'


def visit(output, stamps):
    """What `--change-screen` displayed: the cadence on each side of the two moves, and the longest time without a new frame around
    each. A move goes from the request to the window back at its size on the other monitor."""
    for line in output:
        found = re.match(r'visit (\S*) ([0-9.]+) Hz to (\S*) ([0-9.]+) Hz, left (\d+) arrived (\d+) leaving (\d+) returned (\d+)', line)
        if not found:
            continue
        left, arrived, leaving, returned = (int(value) for value in found.groups()[4:])
        home, away = float(found[2]), float(found[4])

        def between(first, last, rate):
            return cadence([stamp for stamp in stamps if first <= stamp <= last], rate)

        def longest(first, last):
            return round(max((b - a for a, b in zip(stamps, stamps[1:]) if b > first and a < last), default=0) / 1e6, 3)

        if not stamps:
            return None
        return {'home': found[1], 'homeHz': home, 'away': found[3], 'awayHz': away,
                'before': between(0, left, home), 'there': between(arrived, leaving, away), 'after': between(returned, stamps[-1], home),
                'goingMs': round((arrived - left) / 1e6, 1), 'comingBackMs': round((returned - leaving) / 1e6, 1),
                'longestGapGoingMs': longest(left, arrived), 'longestGapComingBackMs': longest(leaving, returned)}
    return None


def column(path, name):
    with open(path) as lines:
        index = lines.readline().strip().split(',').index(name)
        return [int(cells[index]) for cells in (line.split(',') for line in lines) if cells[index].strip()]


def gpu_busy():
    values = []
    for path in glob.glob('/sys/class/drm/card[0-9]*/device/gpu_busy_percent'):
        try:
            values.append(int(pathlib.Path(path).read_text()))
        except OSError:
            pass
    return max(values) if values else None


def measure(options, session, work, size, backend, mode):
    record = {'size': size, 'backend': backend, 'layout': mode, 'start': datetime.datetime.now().isoformat(timespec='seconds'),
              'loadAverageBefore': round(os.getloadavg()[0], 2), 'stateBefore': session_state(session)}
    if record['stateBefore'] != UNLOCKED:
        record['discarded'] = 'the session was not unlocked before the run'
        return record
    directory = pathlib.Path(tempfile.mkdtemp(dir=work))
    environment = {name: value for name, value in os.environ.items() if name not in REMOVED}
    environment.update(GDK_BACKEND=backend, WEBFRONT_DISPLAY_KIND=options.display, XDG_DATA_HOME=str(work / 'xdg'))
    if backend == 'wayland':
        environment['WAYLAND_DEBUG'] = 'client'
    samples, stop = [], threading.Event()

    def sample():
        while not stop.wait(0.5):
            samples.append(gpu_busy())

    sampler = threading.Thread(target=sample)
    sampler.start()
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    try:
        with open(directory / 'stdout', 'w') as out, open(directory / 'stderr', 'w') as errors:
            status = subprocess.run([options.program, '--window', '--mode', mode, '--seconds', str(options.seconds), '--rate',
                                     str(options.rate), '--load', str(options.load), '--size', size, '--output', str(directory)]
                                    + (['--change-screen'] if options.change_screen else []),
                                    env=environment, stdout=out, stderr=errors, timeout=options.seconds + 60, check=False).returncode
    except subprocess.TimeoutExpired:
        status = None  # killed by subprocess.run
    finally:
        stop.set()
        sampler.join()
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    record.update(status=status, stateAfter=session_state(session), loadAverageAfter=round(os.getloadavg()[0], 2),
                  processCpuSeconds=round(after.ru_utime + after.ru_stime - before.ru_utime - before.ru_stime, 2),
                  gpuBusyPercent={'samples': len(samples), 'mean': round(sum(samples) / len(samples), 1),
                                  'max': max(samples)} if samples and None not in samples else None,
                  output=[line for line in (directory / 'stdout').read_text().splitlines()
                          if line.startswith(('GTK ', 'presentation:', 'scene ', 'the page ', 'visit '))])
    if status != 0:
        said = [line.strip() for line in (directory / 'stderr').read_text(errors='replace').splitlines()
                if line.strip() and not line.startswith(('[', 'WARNING', 'WebFront:'))]  # not the protocol log
        record['discarded'] = 'the program did not end in time' if status is None else (
            f'the program ended with status {status}' + (f': {said[-1]}' if said else ''))
        return record
    engine = directory / f'{mode}-engine.csv'
    produced, completed = column(engine, 'production_ns'), column(engine, 'presentation_ns')
    if not produced or not completed:
        record['discarded'] = 'the engine recorded no frame'
        return record
    record['engine'] = cadence(completed, options.rate)
    if backend == 'wayland':
        stamps, record['compositor'] = wayland_feedback(directory / 'stderr', min(produced), max(completed))
    else:
        stamps = column(directory / f'{mode}-window.csv', 'display_ns')
        notes = json.loads((directory / f'{mode}-window.json').read_text()).get('notes', [])
        record['windowManager'] = [note for note in notes if note.startswith('refresh interval')]
    clocks = record['compositor']['clockIds'] if backend == 'wayland' else None
    if options.change_screen:  # two refresh rates in one run: each side of the moves has its own cadence
        record['visit'] = visit(record['output'], stamps)
    else:
        record['display'] = cadence(stamps, options.rate)
    record['displayIntervalsUs'] = [round((b - a) / 1000) for a, b in zip(stamps, stamps[1:])]
    rejected, warning = rejection(stamps, produced, completed, clocks, options.rate, options.seconds)
    record['scene'], constrained = scene_size(record['output'], size)
    rejected = constrained or rejected
    if record['stateAfter'] != UNLOCKED:
        rejected = 'the session was not unlocked after the run'
    if rejected:
        record['discarded'] = rejected
    elif warning and not options.change_screen:
        record['warning'] = warning
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--program', required=True, help='WebFrontNativeRendering')
    parser.add_argument('--json', required=True, help='where the campaign is written')
    parser.add_argument('--size', action='append', required=True, help='wayland=WxH,x11=WxH: the window without the panel')
    parser.add_argument('--backend', action='append', choices=('wayland', 'x11'), help='default: both')
    parser.add_argument('--runs', type=int, default=5)
    parser.add_argument('--seconds', type=float, default=10)
    parser.add_argument('--rate', type=float, default=60)
    parser.add_argument('--load', type=int, default=2)
    parser.add_argument('--layout', action='append', choices=LAYOUTS, help='default: the three')
    parser.add_argument('--change-screen', action='store_true', help='the window visits another monitor for 1 s in the middle of each run')
    parser.add_argument('--display', default='physical', help='WEBFRONT_DISPLAY_KIND of the runs')
    options = parser.parse_args()
    options.program = os.path.abspath(options.program)
    backends = options.backend or ['wayland', 'x11']
    sizes = [dict(entry.split('=') for entry in size.split(',')) for size in options.size]
    session = graphical_session()
    campaign = {
        'format': 'webfront.linux-screen-campaign.v1',
        'date': datetime.date.today().isoformat(),
        'kernel': platform.release(),
        'cpus': os.cpu_count(),
        'desktop': command('gnome-shell', '--version'),
        'gtk': command('pkg-config', '--modversion', 'gtk4'),
        'screens': screens(),
        'parameters': {'runs': options.runs, 'seconds': options.seconds, 'rate': options.rate, 'load': options.load,
                       'changeScreen': options.change_screen,
                       'sizes': options.size},
        'runs': [],
    }
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        for repetition in range(1, options.runs + 1):
            for size in sizes:
                for backend in backends:
                    for mode in options.layout or LAYOUTS:
                        record = measure(options, session, work, size[backend], backend, mode)
                        record['repetition'] = repetition
                        campaign['runs'].append(record)
                        print(repetition, record['size'], backend, mode,
                              record.get('discarded') or record.get('visit') or record.get('display'), record.get('warning', ''), flush=True)
                        with open(options.json, 'w') as out:
                            json.dump(campaign, out, separators=(',', ':'))
    compare_scenes(campaign['runs'])
    campaign['screensAfter'] = screens()
    with open(options.json, 'w') as out:
        json.dump(campaign, out, separators=(',', ':'))
        out.write('\n')
    return 1 if all('discarded' in run for run in campaign['runs']) else 0


if __name__ == '__main__':
    sys.exit(main())
