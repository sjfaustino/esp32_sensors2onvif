"""Checks a hub on the network for what only the board can show, as after an update: the firmware it says it runs and
its firmware check, its storage and sensors, the main loop's stack after the heaviest requests, its free memory, and
which Wi-Fi network it is on. The PC tests cannot show any of these: the PC's stack and memory are far larger.

    python tools/hub_smoke.py 192.168.1.50                # checks it, and that it runs this checkout's commit
    python tools/hub_smoke.py 192.168.1.50 --port 8080 --any-version

The hub's password is read as tools/update_hub.py reads it, and never printed. Exits 1 if anything is wrong.
"""
import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from update_hub import Hub, password  # noqa: E402

STACK_LEAST = 4096         # bytes the main loop's stack must keep free, after the heaviest requests
MEMORY_LEAST = 120 * 1024  # bytes of memory free: 144 KB with Telegram listening, 122 before its TLS moved to PSRAM
# The requests that go deepest into the loop's stack, as Device info's figure showed when it was first measured.
HEAVY = ['/api/events.csv', '/api/overview', '/api/espnow', '/api/tree', '/api/health-history', '/events', '/api/info']


def main():
    parser = argparse.ArgumentParser(description='Check a hub for what only the board can show.')
    parser.add_argument('host')
    parser.add_argument('--port', type=int, default=80)
    parser.add_argument('--any-version', action='store_true', help="don't check that it runs this checkout's commit")
    args = parser.parse_args()
    hub = Hub(args.host, password(), args.port)
    failures, notes = [], []

    def check(ok, what, detail=''):
        print(('ok    ' if ok else 'FAIL  ') + what + (': ' + detail if detail else ''))
        if not ok:
            failures.append(what)

    for path in HEAVY:  # first, so the stack figure below covers them
        hub.request('GET', path, timeout=30)
    rows = dict(hub.json('/api/device')['rows'])
    overview = hub.json('/api/overview')

    version = rows.get('Firmware version', '')
    if not args.any_version:
        head = subprocess.run(['git', 'rev-parse', '--short=7', 'HEAD'], capture_output=True, text=True).stdout.strip()
        # A build of a tagged commit is named after the tag alone, as v0.10.2, with no commit in it.
        tags = subprocess.run(['git', 'tag', '--points-at', 'HEAD'], capture_output=True, text=True).stdout.split()
        check(head and (head in version or version in tags), 'runs this commit', f'{version}, this checkout is {head}')
    check(rows.get('Firmware check') == 'Good', 'its firmware check is Good', rows.get('Firmware check', ''))
    check(not overview.get('storageFailed'), 'its storage mounted')
    sensors = int(rows.get('Sensors', '0') or 0)
    check(sensors >= 1, 'it knows its sensors', str(sensors))
    stack = re.match(r'(\d+) of (\d+) bytes', rows.get('Least free stack of the main loop', ''))
    check(stack and int(stack.group(1)) >= STACK_LEAST, f'the main loop keeps {STACK_LEAST} bytes of stack free',
          rows.get('Least free stack of the main loop', 'not shown'))
    memory = re.match(r'(\d+) KB', rows.get('Free memory', ''))
    check(memory and int(memory.group(1)) * 1024 >= MEMORY_LEAST, f'{MEMORY_LEAST // 1024} KB of memory free', rows.get('Free memory', ''))
    network = overview.get('network') or {}
    check(not network.get('backup'), 'on its main Wi-Fi network', network.get('name') or rows.get('WiFi network', ''))
    dropped = rows.get('Work dropped for lack of memory', '0')
    if dropped not in ('', '0'):
        notes.append(f'work dropped for lack of memory: {dropped}')
    for note in notes:
        print('note  ' + note)
    if failures:
        sys.exit(f'{len(failures)} check(s) failed: ' + '; '.join(failures))
    print('all good')


if __name__ == '__main__':
    main()
