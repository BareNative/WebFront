# Runs display-times alone, beside programs that keep the processors busy, and beside other scenes drawn by the software device.
import glob, os, subprocess, sys, threading, time
os.environ['PATH'] = os.path.join(os.environ['RUNNER_TEMP'], 'vulkan') + os.pathsep + os.environ['PATH']
test = os.path.abspath(glob.glob('build/**/webview2_surface.exe', recursive=True)[0])
os.chdir('test/web')
print('cores', os.cpu_count(), flush=True)
def scenes(mode, stop):
    while not stop.is_set():
        subprocess.run([test, mode], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
deadline = time.monotonic() + 50 * 60
turn = 0
while time.monotonic() < deadline:
    turn += 1
    for load in ('none', 'cpu4', 'cpu12', 'scenes2', 'scenes4'):
        stop, busy, neighbours = threading.Event(), [], []
        count = int(''.join(c for c in load if c.isdigit()) or 0)
        if load.startswith('cpu'):
            busy = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(count)]
        if load.startswith('scenes'):
            neighbours = [threading.Thread(target=scenes, args=(m, stop)) for m in ('present', 'animated-hud', 'measured-modes', 'static-hud')[:count]]
            for n in neighbours: n.start()
            time.sleep(2)
        start = time.monotonic()
        try:
            r = subprocess.run([test, 'display-times'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
            status, text = r.returncode, r.stdout.decode('utf-8', 'replace')
        except subprocess.TimeoutExpired as late:
            status, text = 'timeout', (late.stdout or b'').decode('utf-8', 'replace')
        print(f'RUN turn={turn} load={load} status={status} seconds={time.monotonic() - start:.1f}')
        for line in text.splitlines():
            print(f'  {load} {line}')
        sys.stdout.flush()
        stop.set()
        for b in busy: b.kill()
        for n in neighbours: n.join()
