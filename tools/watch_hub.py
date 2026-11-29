"""Watches a hub from another machine, and sends a notification when it goes silent: the one thing a hub cannot say.

    python tools/watch_hub.py 192.168.1.236                     # send where the hub's own Notifications send
    python tools/watch_hub.py 192.168.1.236 --notify https://ntfy.example/hub --format ntfy
    python tools/watch_hub.py 192.168.1.236 --test             # send one test notification, and stop

A hub that is unplugged, broken, stolen or off its network says nothing, and its daily check only helps someone who
notices it did not come. This asks the hub's /status every --every seconds and, after --after tries in a row go
unanswered (5 minutes by default), sends a notification saying why, as far as this machine can tell (tools/hub_reach.py),
then again every --remind minutes while it stays silent, and once when it is back, with how long it was gone and why it
last restarted. Silence is counted in tries, not by the clock, so a PC that slept does not report the hub silent on
waking. While this PC looks off its own network the notification still goes, saying so: a router may ignore ping,
and a notice that is wrong costs less than one never sent.

Where to send: by default where the hub's own Notifications send, read from the hub while it answers and kept in
--state, so a watcher started while the hub is down still knows. The hub does not give out an ntfy or Gotify token;
give it with --token or HUB_NOTIFY_TOKEN. --notify sends somewhere else instead, in --format json, text, ntfy or gotify,
as the hub's settings name them. Best on a machine that stays on and is not on the hub's power: the NVR's video-loss
alarm on the hub's channel is still the first line, and this the second. The hub's password is read as
tools/update_hub.py reads it, from HUB_PASSWORD or include/secrets.h, and never printed.

To run it at each logon of a Windows PC, with no window, also on battery, and started again should it stop (in
PowerShell; stop it with Stop-ScheduledTask "Watch hub"):

    $a = New-ScheduledTaskAction pyw '"C:\\path\\to\\tools\\watch_hub.py" 192.168.1.236 --log "%USERPROFILE%\\.sensors2onvif-watch\\watch_hub.log"'
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit 0 `
         -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1)
    Register-ScheduledTask "Watch hub" -Action $a -Trigger (New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME) -Settings $s
"""
import argparse
import base64
import http.client
import json
import os
import sys
import time
import urllib.parse

from hub_reach import diagnose
from update_hub import Hub, password

# Apart from ~/.sensors2onvif, which holds the firmware signing key and nothing else.
DEFAULT_STATE = os.path.join(os.path.expanduser('~'), '.sensors2onvif-watch', 'watch_hub.json')
TAGS = {3: 'bell', 4: 'warning', 5: 'rotating_light'}


def log(text):
    print(time.strftime('%Y-%m-%d %H:%M:%S ') + text, flush=True)


def minutes(seconds):
    m = max(1, round(seconds / 60))
    return f'{m} min' if m < 120 else f'{m // 60} h {m % 60} min'


class Notifier:
    """Sends a message as the hub's CamWebhookSender does, in one of its four formats."""

    def __init__(self, url, fmt, token):
        self.url, self.format, self.token = url, fmt, token

    def send(self, title, priority, message, event):
        if not self.url:
            log('not sent, as there is nowhere to send: ' + message)
            return False
        u = urllib.parse.urlsplit(self.url)
        headers = {}
        if self.format == 'ntfy':
            # A header carries plain text only; ntfy reads an RFC 2047 word for anything else.
            headers['Title'] = title if title.isascii() else '=?UTF-8?B?' + base64.b64encode(title.encode()).decode() + '?='
            headers['Priority'] = str(priority)
            headers['Tags'] = TAGS.get(priority, 'bell')
            if self.token:
                headers['Authorization'] = 'Bearer ' + self.token
            body, kind = message.encode(), 'text/plain; charset=utf-8'
        elif self.format == 'gotify':
            if self.token:
                headers['X-Gotify-Key'] = self.token
            body = json.dumps({'title': title, 'message': message, 'priority': priority * 2}).encode()
            kind = 'application/json'
        elif self.format == 'text':
            body, kind = message.encode(), 'text/plain; charset=utf-8'
        else:
            body = json.dumps({'event': event, 'sensor': 'hub', 'message': message,
                               'time': time.strftime('%Y-%m-%dT%H:%M:%S%z')}).encode()
            kind = 'application/json'
        headers['Content-Type'] = kind
        headers['Content-Length'] = str(len(body))
        conn_type = http.client.HTTPSConnection if u.scheme == 'https' else http.client.HTTPConnection
        try:
            c = conn_type(u.hostname, u.port, timeout=15)
            c.request('POST', (u.path or '/') + ('?' + u.query if u.query else ''), body, headers)
            status = c.getresponse().status
            c.close()
        except OSError as e:
            log(f'could not send to {u.hostname}: {e}')
            return False
        if status >= 300:
            log(f'{u.hostname} refused the notification: {status}')
            return False
        log(f'sent: {title}')
        return True


def load_state(path):
    try:
        return json.load(open(path, encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def save_state(path, state):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(state, f)
    os.replace(tmp, path)


def main():
    p = argparse.ArgumentParser(description='Send a notification when a hub goes silent.')
    p.add_argument('host', help="the hub's address, such as 192.168.1.236")
    p.add_argument('--port', type=int, default=80, help="the hub's web port (default 80)")
    p.add_argument('--every', type=float, default=60, help='seconds between tries (default 60)')
    p.add_argument('--after', type=int, default=5, help='unanswered tries in a row before telling (default 5)')
    p.add_argument('--remind', type=float, default=60, help='minutes between reminders while silent (default 60)')
    p.add_argument('--notify', help="where to send, instead of where the hub's Notifications send")
    p.add_argument('--format', default='json', choices=['json', 'text', 'ntfy', 'gotify'], help='with --notify')
    p.add_argument('--token', default=os.environ.get('HUB_NOTIFY_TOKEN', ''), help='an ntfy or Gotify token')
    p.add_argument('--name', help="the hub's name in messages (default: its address)")
    p.add_argument('--state', default=DEFAULT_STATE, help='where the copied settings are kept')
    p.add_argument('--test', action='store_true', help='send one test notification, and stop')
    p.add_argument('--log', help='add what it does to this file, as when run by pyw, which has no console')
    args = p.parse_args()
    if args.log:
        os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)
        sys.stdout = sys.stderr = open(args.log, 'a', encoding='utf-8', buffering=1)

    hub = Hub(args.host, password(), args.port)
    name = args.name or f'hub {args.host}'
    state = load_state(args.state)

    def notifier():
        if args.notify:
            return Notifier(args.notify, args.format, args.token)
        return Notifier(state.get('url', ''), state.get('format', 'json'), args.token)

    def refresh_settings():
        if args.notify:
            return
        try:
            status, data = hub.request('GET', '/api/webhook')
            w = json.loads(data) if status == 200 else None
        except (OSError, ValueError):
            return
        if not isinstance(w, dict):
            return
        if w.get('url') != state.get('url') or w.get('format') != state.get('format'):
            state.update(url=w.get('url', ''), format=w.get('format', 'json'))
            save_state(args.state, state)
            log(f"sending where the hub's Notifications send ({state['format']})" if state['url'] else
                "the hub's Notifications have no address: nothing can be sent until one is saved there, or --notify")
        if state.get('format') in ('ntfy', 'gotify') and w.get('token') and not args.token:
            log(f"warning: the hub sends to {state['format']} with a token, which it does not give out; "
                'give it with --token or HUB_NOTIFY_TOKEN, or the notifications may be refused')

    if args.test:
        refresh_settings()
        sys.exit(0 if notifier().send(f'{name}: test', 3, f'Test from the watcher of {name}.', 'test') else 1)

    log(f'watching {name}: a try every {args.every:g} s, telling after {args.after} unanswered')
    refresh_settings()
    failures, silent_since, told_at, last_try, last_refresh = 0, None, None, time.monotonic(), time.monotonic()
    last_uptime = None
    while True:
        time.sleep(args.every)
        now = time.monotonic()
        if now - last_try > args.every * 3 + 30:  # this PC slept: what went before says nothing of the hub now
            log(f'this PC was away for {minutes(now - last_try)}; counting again')
            failures = 0
        last_try = now
        try:
            uptime = hub.status()['uptime_s']
        except SystemExit:  # update_hub's Hub stops on a refused password: the hub answers, so it is not silent
            log('the hub refused the password; it answers, but check HUB_PASSWORD')
            uptime = None
        except (OSError, ValueError, KeyError):
            failures += 1
            if failures == 1:
                silent_since = time.time()
            if failures < args.after:
                continue
            due = told_at is None or now - told_at >= args.remind * 60
            if not due:
                continue
            # Sent even when this PC looks off its network: a notice that is wrong costs less than one never sent, and
            # one that cannot leave fails here and is tried again at the next try.
            why = diagnose(args.host, args.port)
            gone = time.time() - silent_since
            sent = notifier().send(f'{name}: hub silent', 5,
                                   f'{name} has not answered for {minutes(gone)}. No alert from it reaches the NVR '
                                   f'meanwhile. {why}', 'hub silent')
            if sent:
                told_at = now
            continue
        if told_at is not None:
            gone = time.time() - silent_since
            try:
                restart = dict(hub.device()['rows']).get('Last restart', 'not known')
            except (OSError, ValueError, KeyError, SystemExit):
                restart = 'not known'
            # Restarted when its uptime went back: it is at least what it was before the silence, had it run on.
            restarted = uptime is not None and (uptime < last_uptime if last_uptime is not None else uptime < gone)
            started = f'it restarted {minutes(uptime)} ago; last restart: {restart}' if restarted else \
                'it did not restart' if uptime is not None else 'whether it restarted is not known'
            notifier().send(f'{name}: hub back', 4, f'{name} answers again, after {minutes(gone)} silent; {started}.',
                            'hub back')
        elif failures:
            log(f'the hub answered again after {failures} unanswered')
        failures, told_at = 0, None
        if uptime is not None:
            last_uptime = uptime
        if now - last_refresh > 3600:
            refresh_settings()
            last_refresh = now


if __name__ == '__main__':
    main()
