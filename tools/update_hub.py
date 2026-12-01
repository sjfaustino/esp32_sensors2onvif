"""Updates a hub over the network, from this checkout, and watches that it keeps the new firmware.

    python tools/update_hub.py 192.168.1.50            # build, sign, check, send, and watch it for 5 minutes
    python tools/update_hub.py 192.168.1.50 --watch 10 # watch it for 10 minutes
    python tools/update_hub.py 192.168.1.50 --untested # a build CI has not passed, such as while finding a fault
    python tools/update_hub.py 192.168.1.50 --release v0.6.0  # a published release, as CI built and signed it
    python tools/update_hub.py 192.168.1.50 --port 8080  # a hub whose web page is on another port

It refuses, before sending anything:
  - a build with changes not committed, or a commit not pushed, as nobody could tell later what the hub runs;
  - a commit whose CI checks have not passed, unless --untested: the PC tests cannot show the board's limits, and CI
    is the least a build must pass before it goes on a hub that guards a home;
  - while an alert is active, as an update pauses the video the NVR records. Alerts waiting their turn, as while the
    NVR is away, do not stop it: the hub keeps them in flash and replays them after the restart, as after any other.

Then it builds the 16 MB board's firmware (--env for another), signs it with the project's key (tools/sign_firmware.py),
sends it to the hub's /api/firmware, and waits for it to come back with the new version. A new firmware is only on
trial: the hub goes back to the previous one by itself if it crashes or cannot reach what it needs. So this watches
until the hub says its firmware check is Good and it has run for --watch minutes without restarting, and says plainly
if it went back. The hub's password is read from HUB_PASSWORD, or else include/secrets.h, and never printed.
"""
import argparse
import hashlib
import http.client
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

from hub_login import DigestLogin, send
from hub_reach import diagnose

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if sys.stdout is not None:  # None under pyw, as when tools/watch_hub.py runs with no console
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')


def fail(text):
    print('refused: ' + text if not text.startswith('FAILED') else text)
    sys.exit(1)


def git(*args):
    return subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True).stdout.strip()


def password():
    if os.environ.get('HUB_PASSWORD'):
        return os.environ['HUB_PASSWORD']
    try:
        text = open(os.path.join(ROOT, 'include', 'secrets.h'), encoding='utf-8').read()
    except OSError:
        fail('no HUB_PASSWORD, and no include/secrets.h to read it from')
    for name in ('WEB_PASSWORD', 'SETUP_AP_PASSWORD'):  # the web password, or the setup one the hub starts with
        m = re.search(r'^\s*#define\s+' + name + r'\s+"([^"]*)"', text, re.M)
        if m and m.group(1):
            return m.group(1)
    fail('no password in HUB_PASSWORD or include/secrets.h')


class Hub:
    """The hub's web API, logged in with Digest (tools/hub_login.py), as its pages are: the password never crosses the
    network."""

    def __init__(self, host, secret, port=80):
        self.host = host
        self.port = port
        self.login = DigestLogin('admin', secret)

    def request(self, method, path, body=None, timeout=10):
        # A large body is not sent only to be refused for want of a nonce: one is taken first.
        if body is not None and len(body) > 4096 and not self.login.ready():
            self.login.prime(self.host, self.port, timeout)
        status, _, data = send(self.host, self.port, method, path, self.login, body, timeout=timeout)
        return status, data

    def json(self, path):
        status, data = self.request('GET', path)
        if status == 401:
            fail('the hub refused the password')
        if status != 200:
            raise OSError(f'{path} answered {status}')
        return json.loads(data)

    def device(self):
        return dict(self.json('/api/device')['rows'])

    def status(self):
        return self.json('/status')


def check_commit(untested):
    if git('status', '--porcelain', '--untracked-files=no'):
        if not untested:
            fail('this checkout has changes not committed; commit them, or add --untested')
        print('note: building with changes not committed (--untested)')
    sha = git('rev-parse', 'HEAD')
    if not git('branch', '-r', '--contains', sha):
        if not untested:
            fail(f'commit {sha[:7]} is not pushed, so CI has not checked it; push it, or add --untested')
        return sha
    if untested:
        print('note: CI is not consulted (--untested)')
        return sha
    gh = shutil.which('gh')
    if not gh:
        fail("the GitHub CLI (gh) is needed to see CI's verdict; install it, or add --untested")
    # A commit can have several runs: its branch's, main's, and a release tag's, which starts after the others passed.
    # One that passed is enough; otherwise the newest says why not.
    out = subprocess.run([gh, 'run', 'list', '--commit', sha, '--workflow', 'Checks', '--json', 'status,conclusion,url',
                          '--limit', '10'], cwd=ROOT, capture_output=True, text=True)
    runs = json.loads(out.stdout or '[]') if out.returncode == 0 else None
    if runs is None:
        fail("could not ask GitHub for CI's verdict: " + out.stderr.strip())
    if not runs:
        fail(f'CI has no run for {sha[:7]} yet')
    run = next((r for r in runs if r['status'] == 'completed' and r['conclusion'] == 'success'), runs[0])
    if run['status'] != 'completed':
        fail(f'CI is still checking {sha[:7]}: {run["url"]}')
    if run['conclusion'] != 'success':
        fail(f'CI failed {sha[:7]} ({run["conclusion"]}): {run["url"]}')
    print(f'CI passed {sha[:7]}')
    return sha


def built_version():
    text = open(os.path.join(ROOT, 'include', 'version.h'), encoding='utf-8').read()
    return re.search(r'#define FIRMWARE_VERSION "([^"]*)"', text).group(1)


def built(env):
    """This checkout's firmware, built and signed here."""
    print(f'-- building {env}', flush=True)
    if subprocess.run(['pio', 'run', '-e', env], cwd=ROOT, capture_output=True).returncode:
        fail(f'the build failed: pio run -e {env} says why')
    with tempfile.TemporaryDirectory() as scratch:
        signed = os.path.join(scratch, 'firmware-signed.bin')
        image = os.path.join(ROOT, '.pio', 'build', env, 'firmware.bin')
        if subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'sign_firmware.py'), image, signed],
                          capture_output=True).returncode:
            fail('signing failed: is the key in ~/.sensors2onvif/firmware-signing-key.pem?')
        return built_version(), open(signed, 'rb').read()


def released(tag, env):
    """A published release's firmware for the board, as CI built and signed it, checked against its SHA256SUMS."""
    gh = shutil.which('gh')
    if not gh:
        fail('the GitHub CLI (gh) is needed to download a release')
    name = f'sensors2onvif-{tag}-{env}.bin'
    with tempfile.TemporaryDirectory() as scratch:
        got = subprocess.run([gh, 'release', 'download', tag, '--pattern', name, '--pattern', 'SHA256SUMS', '--dir', scratch],
                             cwd=ROOT, capture_output=True, text=True)
        if got.returncode:
            fail(f'could not download {name} from the release {tag}: {got.stderr.strip()}')
        data = open(os.path.join(scratch, name), 'rb').read()
        sums = open(os.path.join(scratch, 'SHA256SUMS'), encoding='utf-8').read()
    if f'{hashlib.sha256(data).hexdigest()}  {name}' not in sums:
        fail(f"{name} does not match the release's SHA256SUMS")
    print(f"-- downloaded {name}, matching the release's SHA256SUMS", flush=True)
    return tag, data


def health_line(hub):
    s = hub.status()
    o = hub.json('/api/overview')
    nvr = o.get('nvr') or {}
    return (f"{'armed ' + s['mode'] if s.get('armed') else 'DISARMED'}; NVR "
            f"{'listening' if nvr.get('listening') else 'NOT listening'}; {len(s.get('active', []))} alerts active; "
            f"problems: {', '.join(p if isinstance(p, str) else json.dumps(p) for p in o.get('problems') or []) or 'none'}")


def set_output(name, value):
    """A step output, when run by GitHub Actions."""
    path = os.environ.get('GITHUB_OUTPUT')
    if path:
        with open(path, 'a', encoding='utf-8') as f:
            f.write(f'{name}={value}\n')


def behind(runs):
    """Whether the hub, running the version runs, is behind this checkout's commit: not on it, nor on a commit after it.
    A version that names no commit known here, or a build with changes never committed, is taken as behind, so the hub
    is brought to a known commit."""
    if runs.endswith('-modified'):
        return True
    head = git('rev-parse', 'HEAD')
    m = re.search(r'-g([0-9a-f]{7,40})$', runs)
    ref = m.group(1) if m else runs
    sha = git('rev-parse', '--verify', '--quiet', ref + '^{commit}') if ref else ''
    if not sha:
        return True
    return subprocess.run(['git', 'merge-base', '--is-ancestor', head, sha], cwd=ROOT).returncode != 0


def main():
    parser = argparse.ArgumentParser(description='Update a hub over the network and watch that it keeps the firmware.')
    parser.add_argument('host', help="the hub's address, such as 192.168.1.50")
    parser.add_argument('--env', default='esp32_16mb', help="the board's PlatformIO environment (default esp32_16mb)")
    parser.add_argument('--watch', type=float, default=5, help='minutes it must run without restarting (default 5)')
    parser.add_argument('--untested', action='store_true', help="send a build CI has not passed, or not committed")
    parser.add_argument('--release', metavar='TAG', help='send a published release, such as v0.6.0, instead of a build')
    parser.add_argument('--port', type=int, default=80, help="the hub's web port (default 80)")
    parser.add_argument('--wait-alert', type=float, default=0, metavar='MIN',
                        help='minutes to wait for an alert on the hub to end before giving up (default 0: give up at once)')
    parser.add_argument('--if-behind', action='store_true',
                        help='do nothing if the hub runs this commit already, or one after it, as a scheduled run catching up')
    args = parser.parse_args()

    hub = Hub(args.host, password(), args.port)
    if not args.release:  # a release was built by CI from a tag that passed it
        check_commit(args.untested)
    try:
        before = hub.device()
        s = hub.status()
    except OSError as e:
        fail(f'the hub at {args.host} did not answer: {e}. {diagnose(args.host, args.port)}')
    # An update pauses the video the NVR records, so it never starts during an alert; someone walking past during a
    # deploy is waited out, not a failure.
    waited_until = time.time() + args.wait_alert * 60
    while s.get('active'):
        if time.time() >= waited_until:
            fail('an alert is active; an update would pause the video the NVR records. Try again once it is over'
                 + (f' (waited {args.wait_alert:g} minutes)' if args.wait_alert else ''))
        print('an alert is active: waiting for it to end before updating')
        time.sleep(15)
        try:
            s = hub.status()
        except OSError as e:
            fail(f'the hub stopped answering while an alert was waited out: {e}. {diagnose(args.host, args.port)}')
    runs = before.get('Firmware version', '')
    if args.if_behind and not args.release and not behind(runs):
        print(f'the hub runs {runs}, this commit or one after it: nothing to do')
        set_output('updated', 'false')
        return
    if s.get('delayed_waiting'):
        print(f"note: {s['delayed_waiting']} alert(s) wait for the NVR; the hub keeps them and replays them after the update")
    print(f"the hub runs {before.get('Firmware version')}; {health_line(hub)}")

    version, data = released(args.release, args.env) if args.release else built(args.env)
    print(f'-- sending {version}, {len(data) // 1024} KB', flush=True)
    status, reply = hub.request('PUT', '/api/firmware', data, timeout=180)
    if status != 200:
        fail(f'the hub refused it: {status} {reply[:200].decode(errors="replace")}')

    print('-- waiting for it to restart into the new firmware', flush=True)
    deadline, now_runs = time.time() + 120, None
    while time.time() < deadline:
        time.sleep(3)
        try:
            now_runs = hub.device().get('Firmware version')
            break
        except (OSError, ValueError):
            pass
    if now_runs is None:
        fail('FAILED: the hub did not come back within 2 minutes; it goes back to the previous firmware by itself if '
             f'the new one cannot start. {diagnose(hub.host, hub.port)}')
    if now_runs != version:
        fail(f'FAILED: the hub came back running {now_runs}, not {version}: it refused the new firmware or went back')

    print(f'-- {version} runs; watching it for {args.watch:g} minutes', flush=True)
    # Timed by the hub's own uptime and by tries, not by this PC's clock, which runs on while the PC sleeps: a PC that
    # slept through the watch must not call a firmware that proved itself meanwhile a failure.
    limit = max(args.watch * 60, 600) + 300
    last_uptime, silent = -1, 0
    while True:
        time.sleep(10)
        try:
            d = hub.device()
            uptime = hub.status()['uptime_s']
            silent = 0
        except (OSError, ValueError, KeyError):
            silent += 1
            if silent >= 18:  # a moment's silence over Wi-Fi is no verdict; 18 tries, three minutes, is
                fail('FAILED: the hub stopped answering for 3 minutes; if the new firmware cannot start, it goes back '
                     f'to the previous one by itself. {diagnose(hub.host, hub.port)}')
            continue
        if d.get('Firmware version') != version:
            fail(f'FAILED: the hub went back to {d.get("Firmware version")}: the new firmware failed its trial. '
                 f'Last restart: {d.get("Last restart", "not known")}')
        if uptime < last_uptime:
            fail(f'FAILED: the hub restarted while being watched. Last restart: {d.get("Last restart", "not known")}')
        last_uptime = uptime
        proved = d.get('Firmware check') == 'Good'
        if proved and uptime >= args.watch * 60:
            break
        if not proved and uptime > limit:
            fail(f'FAILED: after {uptime // 60} minutes running, the firmware check still says "{d.get("Firmware check")}"')
    print(f"kept: {version}, its check Good, {uptime} s without a restart; free memory {d.get('Free memory')}, "
          f"lowest {d.get('Lowest free memory')}")
    print(health_line(hub))


if __name__ == '__main__':
    main()
