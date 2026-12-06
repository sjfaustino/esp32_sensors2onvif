"""Sensor reports and what follows from them: signatures, health, settings, the event history, notifications and memory."""
from e2e_common import *  # noqa: F401,F403  (the helpers every part shares)
import e2e_common as common


class HookCatcher:
    """A pretend webhook receiver on this PC: each message's type and body (received), and its path and headers (heads)."""

    def __init__(self, refuse=0, code=500):
        self.received, self.heads = [], []
        self.refuse = refuse  # how many messages to answer with an error, as a server that is restarting
        self.code = code      # that error: 500 as while it restarts, 400 for a message it will never take
        self.refused = []
        catcher = self

        class Hook(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                body = self.rfile.read(int(self.headers['Content-Length']))
                if catcher.refuse > 0:
                    catcher.refuse -= 1
                    catcher.refused.append(body)
                    self.send_response(catcher.code)
                    self.send_header('Content-Length', '0')
                    self.end_headers()
                    return
                catcher.heads.append((self.path, dict(self.headers)))
                catcher.received.append((self.headers.get('Content-Type'), body))
                self.send_response(200)
                self.send_header('Content-Length', '0')
                self.end_headers()

            def log_message(self, *args):
                pass

        self.server = http.server.HTTPServer(('127.0.0.1', 0), Hook)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.base = f'http://127.0.0.1:{self.server.server_port}'
        self.url = urllib.parse.quote(self.base + '/hub', safe='')

    def wait_for(self, count):
        """True once count messages have come."""
        return bool(wait_until(lambda: len(self.received) >= count, timeout=5, step=0.1))

    def close(self):
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1')
        self.server.shutdown()


def radio():
    return get_json('/api/espnow')


def node_entry(d):
    """Sensor 1's row on the Nodes and pairing page: the PC build's radio commands report as it."""
    return [n for n in d['nodes'] if n['node'] == SENSORS[1][0] and n['input'] == SENSORS[1][1]][0]


@case(free=True)
def all_clear_picture(s):
    """The picture is green when all is clear; a replacement "all clear" takes effect at once, and deleting it restores
    the built-in one."""
    colour = grab_colour()
    check('picture is green when clear', colour == 'green', colour)
    check('clear.h264 can be uploaded', api('PUT', '/api/file?path=clear.h264', s.files['active.h264'])[0] == 200)
    colour = grab_colour()
    check('uploaded clear picture is streamed', colour == 'red', colour)
    if PASSWORD:
        half = socket.create_connection((HOST, WEB), timeout=5)
        half.sendall(b'PUT /api/file?path=clear.h264 HTTP/1.1\r\nHost: x\r\nContent-Length: 30000\r\n\r\nabc')
        time.sleep(1.2)  # time for the hub to wrongly accept it
        check('an upload with no login leaves the picture alone', get_json('/api/live')['file'] == 'clear.h264')
        half.close()
    check('clear.h264 can be deleted', api('DELETE', '/api/file?path=clear.h264')[0] == 200)
    colour = grab_colour()
    check('built-in clear picture returns', colour == 'green', colour)


@case(pc=True)
def signed_messages(s):
    """Reports signed with the key the hub knows, and what it does with a lower number or a restarted count."""
    info = radio()
    check('the Nodes and pairing page shows the key', info['key'] == 'test-espnow-key-0123456789', info)
    control('last-sent')
    control('radio-forged')
    check('a message signed with another key is refused', node_entry(radio())['refusal'] == 'wrong signature', node_entry(radio()))
    check('a refused message gets no confirmation', control('last-sent') == '')
    control('radio-known')
    before = node_entry(radio())
    control('radio-old')
    after = node_entry(radio())
    check('a signed message with a lower number is still accepted, so no alert is lost', after['refused'] == before['refused'] and after['counter'] == before['counter'] - 9, (before, after))
    events = len(get_json('/api/events'))
    control('radio-restart-alert')
    after = node_entry(radio())
    history = get_json('/api/events')
    check('a sensor that restarts its count at 1 is heard', after['counter'] == 1 and after['refused'] == before['refused'], after)
    check("a restarted sensor's alert reaches the NVR", name(1) in status()['active'] and history[0]['active'] is True and len(history) > events, history[:1])
    control('radio-restart-alert')
    check('the same report again a moment later is a resend and ignored', len(get_json('/api/events')) == len(history))
    clear(1)


@case(pc=True)
def weak_signal(s):
    """A weak signal is flagged and logged, and cleared by good ones."""
    control('radio-weak')
    check('a weak signal is flagged', node_entry(radio())['weak'] is True, node_entry(radio()))
    check('a weak signal is in the event history', get_json('/api/events')[0]['kind'] == 4)
    for _ in range(6):
        control('radio-known')
    check('a good signal clears the flag', node_entry(radio())['weak'] is False, node_entry(radio()))
    clear(1)


@case(pc=True)
def battery_alerts(s):
    """A low battery is flagged and logged once, and can raise the alarm."""
    label = SENSOR_1_NAME.encode()
    control('radio-low')
    check('low battery is flagged', node_entry(radio())['low'] is True, node_entry(radio()))
    history = get_json('/api/events')
    check('low battery is in the event history', history and history[0]['kind'] == 2 and history[0]['name'] == label.decode(), history[:1])
    before_again = len(get_json('/api/events'))
    control('radio-low')
    check('low battery alerts only once', len(get_json('/api/events')) == before_again)
    control('radio-known')
    check('a good battery clears the flag', node_entry(radio())['low'] is False, node_entry(radio()))
    check('the alarm setting is saved', api('POST', '/api/alerts', 'alarm=1')[0] == 200 and get_json('/api/alerts')['alarm'] is True)
    control('radio-low')
    wait_until(lambda: node_entry(radio())['state'] == 'active')
    check('a low battery can raise the alarm', node_entry(radio())['state'] == 'active', node_entry(radio()))
    clear(1)
    control('radio-known')
    api('POST', '/api/alerts', 'alarm=0')


@case(pc=True)
def per_sensor_settings(s):
    """A sensor's own hold and quiet hours, kept in its sensor.txt with its name."""
    path = name(1)

    def tree_entry():
        return [n for s in get_json('/api/tree')['nodes'] if s['mac'] == SENSORS[1][0] for n in s['sensors'] if n['input'] == SENSORS[1][1]][0]

    check('a sensor can have its own hold', api('POST', f'/api/sensor-settings?path={path}', 'hold=2')[0] == 200)
    check('the Sensors page data shows the hold', tree_entry()['hold'] == 2 and tree_entry()['quiet'] is None, tree_entry())
    get(f'/sensor?{sid(1)}')
    time.sleep(0.5)  # timing the 2-second hold: still on at 0.5 s, off by 3 s
    active_soon = path in status()['active']
    time.sleep(2.5)
    check("the alert ends after the sensor's own hold", active_soon and path not in status()['active'])
    check('a bad hold is refused', api('POST', f'/api/sensor-settings?path={path}', 'hold=0')[0] == 400)
    check('quiet hours need two different times', api('POST', f'/api/sensor-settings?path={path}', 'from=60&to=60')[0] == 400)
    check('settings for a sensor that does not exist are refused', api('POST', '/api/sensor-settings?path=02-00-00-00-00-77/1', 'hold=5')[0] == 404)
    # Input 257 is not input 1 cut down to fit: an alert never lands on another sensor.
    for bad in ('257', '0', '1x', '+1', ' 1'):
        st, reply = get(f'/sensor?mac={SENSORS[1][0]}&input={bad.replace(" ", "%20")}')
        check(f'a sensor report with input {bad!r} is refused', st == 400 and 'input must be' in reply, (st, reply))
    c = http.client.HTTPConnection(HOST, WEB, timeout=5)
    c.putrequest('POST', '/api/walk-test')
    c.putheader('Content-Length', '12x')
    c.endheaders()
    r = c.getresponse()
    r.read()
    c.close()
    check('a Content-Length that is not a number is refused', r.status == 400, r.status)
    minute = int(time.time() // 60 % 1440)
    api('POST', f'/api/sensor-settings?path={path}', f'from={(minute - 2) % 1440}&to={(minute + 3) % 1440}')
    check('the Sensors page data shows the quiet hours', tree_entry()['quiet'] == [(minute - 2) % 1440, (minute + 3) % 1440], tree_entry())
    get(f'/sensor?{sid(1)}')
    wait_until(lambda: event_list()[0]['kind'] == 3)  # logged, so the hub has decided
    check('an alert in quiet hours does not reach the NVR', path not in status()['active'])
    check('an alert in quiet hours is still logged', get_json('/api/events')[0]['kind'] == 3)
    code, text = api('GET', f'/api/file?path={path}/sensor.txt')
    check("the settings are kept in the sensor's file, after its name", code == 200 and text.startswith(b'name=Front "gate"\nquiet='), text)
    check('clearing the settings keeps its name', api('POST', f'/api/sensor-settings?path={path}', '')[0] == 200
          and api('GET', f'/api/file?path={path}/sensor.txt') == (200, b'name=Front "gate"\n'))
    get(f'/sensor?{sid(1)}')
    wait_until(lambda: path in status()['active'])
    check('without quiet hours alerts reach the NVR again', path in status()['active'])
    clear(1)


@case(pc=True)
def full_event_history(s):
    """The whole history as CSV, and one sensor's last days."""
    path = name(1)
    minute = int(time.time() // 60 % 1440)  # an alert in quiet hours, to look for in it
    api('POST', f'/api/sensor-settings?path={path}', f'from={(minute - 2) % 1440}&to={(minute + 3) % 1440}')
    get(f'/sensor?{sid(1)}')
    wait_until(lambda: event_list()[0]['kind'] == 3)
    api('POST', f'/api/sensor-settings?path={path}', '')
    code, csv = api('GET', '/api/events.csv')
    lines = csv.decode().splitlines()
    check('the full history downloads as CSV', code == 200 and lines[0].startswith('received_utc,') and any(f',{path},' in l and ',alert in quiet hours,' in l for l in lines), lines[:3])
    check('the history is sent in chunks, so a download cut short shows as failed', common.last_transfer == 'chunked', common.last_transfer)
    check('a name with quotes stays one CSV field', any('"Front ""gate"""' in l for l in lines), [l for l in lines if path in l][:2])
    check('the full history needs the web password', api('GET', '/api/events.csv', auth=False)[0] == 401)
    # One sensor's last days, as each sensor's page asks for.
    one_code, one = api('GET', f'/api/events.csv?sensor={path}&days=8')
    one_lines = one.decode().splitlines()
    check("one sensor's last days hold only its events", one_code == 200 and len(one_lines) > 1 and all(f',{path},' in l for l in one_lines[1:]),
          one_lines[:3])
    check('days out of range are refused', api('GET', '/api/events.csv?days=0')[0] == 400)
    check('the Long Range radio test is only on a board with a radio', api('GET', '/api/radio-test')[0] == 404)


@case(pc=True)
def webhook(s):
    """Alerts and node problems sent to a webhook, as JSON or plain text."""
    path = name(1)
    hook = HookCatcher()
    try:
        check('a webhook address with a name is refused', api('POST', '/api/webhook', 'url=' + urllib.parse.quote('http://example.com/x', safe='') + '&alerts=1')[0] == 400)
        check('an https webhook is refused', api('POST', '/api/webhook', 'url=' + urllib.parse.quote('https://192.168.1.2/x', safe='') + '&alerts=1')[0] == 400)
        check('the webhook is saved', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')[0] == 200)
        api('POST', '/api/webhook/test', 'x=1')
        check('a test message arrives', hook.wait_for(1) and json.loads(hook.received[0][1])['event'] == 'test', hook.received)
        get(f'/sensor?{sid(1)}')
        alert = json.loads(hook.received[1][1]) if hook.wait_for(2) else {}
        check('an alert is sent to the webhook', alert.get('event') == 'alert' and alert.get('sensor') == path and alert.get('name') == 'Front "gate"', hook.received[1:])
        clear(1)
        hook_state = poll(lambda: get_json('/api/webhook'), lambda h: h['waiting'] == 0 and h['last'])
        check('the page shows how the last message went', hook_state['last'] == 'HTTP 200' and hook_state['waiting'] == 0, hook_state)
        api('POST', '/api/webhook', f'url={hook.url}&format=text&alerts=1&problems=0')
        get(f'/sensor?{sid(1)}')
        check('plain text is sent when chosen', hook.wait_for(3) and hook.received[2][0].startswith('text/plain') and hook.received[2][1].decode().startswith('🚨 Alert: '), hook.received[2:])
        clear(1)
        control('radio-low')
        time.sleep(0.5)  # time for a message to be wrongly sent
        check('node problems are not sent when turned off', len(hook.received) == 3, hook.received[3:])
        control('radio-known')
        # The messages in Portuguese, when chosen: the words change, and the event's name, which automations match, does not.
        check('a language other than en or pt is refused', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&language=fr')[0] == 400)
        check('Portuguese is saved', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&language=pt')[0] == 200
              and get_json('/api/webhook')['language'] == 'pt', get_json('/api/webhook'))
        before = len(hook.received)
        get(f'/sensor?{sid(1)}')
        said = json.loads(hook.received[before][1]) if hook.wait_for(before + 1) else {}
        check('an alert is then worded in Portuguese', said.get('message', '').startswith('🚨 Alerta: ') and said.get('event') == 'alert', said)
        clear(1)
        check('and the language is kept when not given', api('POST', '/api/webhook', f'url={hook.url}&alerts=1')[0] == 200
              and get_json('/api/webhook')['language'] == 'pt')
    finally:
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&language=en')
        hook.close()


TOKEN = '123456789:AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw'


class PretendTelegram:
    """Telegram's Bot API, as the PC build reaches it over plain HTTP: each request's method and JSON (asked), answered
    as Telegram would, or with what answers holds next; hang keeps the next answer back until released."""

    def __init__(self):
        self.asked, self.answers = [], []
        self.inbox = []  # updates for the hub that listens: what the chat wrote and pressed, by update_id
        self.hang = threading.Event()
        self.hang.set()
        me = self

        def updates(body):
            """getUpdates while listening: from offset on, held a moment for one to come; offset -1, only the latest."""
            offset = body['offset']
            if offset == -1:
                return me.inbox[-1:]
            for _ in range(10):
                found = [u for u in list(me.inbox) if u['update_id'] >= offset]
                if found or not body.get('timeout'):
                    return found
                time.sleep(0.1)
            return []

        class Api(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                raw = self.rfile.read(int(self.headers['Content-Length']))
                kind = self.headers.get('Content-Type', '')
                if kind.startswith('multipart/form-data; boundary='):  # sendPhoto: each part by its name
                    sep = b'--' + kind.split('=', 1)[1].encode()
                    body = {}
                    for part in raw.split(sep)[1:-1]:
                        head, _, value = part.partition(b'\r\n\r\n')
                        name = re.search(rb'name="([^"]+)"', head).group(1).decode()
                        body[name] = value[:-2] if name == 'photo' else value[:-2].decode()
                else:
                    body = json.loads(raw or b'{}')
                me.hang.wait(30)
                me.asked.append((self.path, body))
                if me.answers:
                    code, reply = me.answers.pop(0)
                elif self.path.endswith('/getUpdates') and 'offset' in body:
                    code, reply = 200, {'ok': True, 'result': updates(body)}
                elif self.path.endswith('/getUpdates'):
                    code, reply = 200, {'ok': True, 'result': [
                        {'update_id': 1, 'message': {'chat': {'id': 111, 'type': 'private', 'first_name': 'Ana'}, 'text': '/start'}}]}
                else:
                    code, reply = 200, {'ok': True, 'result': {'message_id': len(me.asked)}}
                data = json.dumps(reply).encode()
                self.send_response(code)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Api)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.port = self.server.server_port

    def write(self, text, chat=111, ago=0):
        """The chat writes to the bot, ago seconds back."""
        self.inbox.append({'update_id': len(self.inbox) + 100, 'message': {
            'message_id': len(self.inbox) + 1, 'date': int(time.time()) - ago, 'chat': {'id': chat, 'type': 'private', 'first_name': 'Ana'}, 'text': text}})

    def press(self, data, message_id=1, chat=111):
        """A button under one of the bot's messages is pressed."""
        self.inbox.append({'update_id': len(self.inbox) + 100, 'callback_query': {'id': f'cb{len(self.inbox)}', 'data': data, 'message': {
            'message_id': message_id, 'date': int(time.time()), 'chat': {'id': chat, 'type': 'private'}}}})

    def calls(self, method):
        """The bodies of each request of that method."""
        return [b for p, b in self.asked if p.endswith('/' + method)]

    def sent(self):
        """The messages sent, as sendMessage's bodies."""
        return [b for p, b in self.asked if p.endswith('/sendMessage')]

    def photos(self):
        """The photos sent: sendPhoto's parts, chat_id, caption and photo (the JPEG's bytes)."""
        return [b for p, b in self.asked if p.endswith('/sendPhoto')]

    def wait_for(self, count, timeout=10):
        return bool(wait_until(lambda: len(self.sent()) >= count, timeout=timeout, step=0.1))

    def close(self):
        self.hang.set()
        self.server.shutdown()


@case(pc=True)
def telegram(s):
    """A Telegram bot gets the same messages as the webhook, from a queue of its own: found by the chat that wrote to it,
    quiet for news, sent again when Telegram asks to wait, and never in the way of an alert reaching the NVR."""
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    tele = lambda: get_json('/api/webhook')['telegram']
    try:
        check('a token that is not a bot token is refused', api('POST', '/api/webhook', 'alerts=1&tgtoken=not-a-token')[0] == 400)
        check('a chat that is not a number is refused', api('POST', '/api/webhook', 'alerts=1&tgchat=%40me')[0] == 400)
        check('finding a chat needs a saved token', api('POST', '/api/telegram/find', 'x=1')[0] == 400)
        check('a bot token is saved', api('POST', '/api/webhook', f'alerts=1&problems=1&tgtoken={urllib.parse.quote(TOKEN)}')[0] == 200)
        page = api('GET', '/api/webhook')[1]
        check('and never shown again, only that there is one', tele()['token'] is True and TOKEN.encode() not in page and b'AAHdq' not in page, page)
        check('the test message needs a chat as well', api('POST', '/api/webhook/test', 'x=1')[0] == 400)

        # Find my chat: the chats that wrote to the bot, asked of Telegram with the bot's token.
        check('Find my chat asks Telegram', api('POST', '/api/telegram/find', 'x=1')[0] == 200)
        found = poll(tele, lambda t: t['find'] != 'looking')
        check('and lists the chat that wrote to the bot', found['find'] == 'found' and found['chats'] == [{'id': '111', 'name': 'Ana'}], found)
        check('asking with the bot token in the path', tg.asked and tg.asked[-1][0] == f'/bot{TOKEN}/getUpdates', tg.asked[-1:])
        check('the chat is saved, the token kept', api('POST', '/api/webhook', 'alerts=1&problems=1&tgchat=111')[0] == 200
              and tele()['chat'] == '111' and tele()['token'] is True, tele())

        api('POST', '/api/webhook/test', 'x=1')
        first = tg.sent()[0] if tg.wait_for(1) else {}
        check('a test message reaches the chat, with a sound', first.get('chat_id') == '111' and 'Test from hub.local' in first.get('text', '')
              and first.get('disable_notification') is False, first)
        check('the page shows it was sent', poll(tele, lambda t: t['last'] == 'sent')['last'] == 'sent')
        get(f'/sensor?{sid(1)}')
        alert = tg.sent()[1] if tg.wait_for(2) else {}
        check('an alert reaches the chat, with a sound', alert.get('text', '') == '🚨 Alert: Front "gate"' and alert.get('disable_notification') is False, alert)
        clear(1)
        api('POST', '/api/arm', 'mode=home')
        news = tg.sent()[-1] if tg.wait_for(3) else {}
        check('arming is news, sent without a sound', news.get('text', '').startswith('🏠 Armed home\n') and news.get('disable_notification') is True, news)
        api('POST', '/api/arm', 'mode=away')
        tg.wait_for(4)

        # Telegram asks to wait: the message goes again once the wait is over, and not before.
        tg.answers = [(429, {'ok': False, 'error_code': 429, 'description': 'Too Many Requests: retry after 2', 'parameters': {'retry_after': 2}})]
        asked = len(tg.asked)
        started = time.time()
        api('POST', '/api/webhook/test', 'x=1')
        again = wait_until(lambda: len(tg.asked) >= asked + 2, timeout=15)
        check('a message Telegram asked to wait for is sent once the wait is over, and not before', again
              and time.time() - started >= 2 and poll(tele, lambda t: t['last'] == 'sent')['waiting'] == 0, (len(tg.asked) - asked, time.time() - started))
        tg.answers = [(401, {'ok': False, 'error_code': 401, 'description': 'Unauthorized'})]
        api('POST', '/api/webhook/test', 'x=1')
        refused = poll(tele, lambda t: t['last'] == "Telegram refused the bot's token")
        check('a refused token is said on the page, and the message is not held', refused['last'] == "Telegram refused the bot's token"
              and refused['waiting'] == 0, refused)

        # While Telegram hangs, an alert still reaches the NVR at once.
        tg.hang.clear()
        api('POST', '/api/webhook/test', 'x=1')
        wait_until(lambda: get_json('/api/webhook')['telegram']['waiting'] >= 1, timeout=2)
        before = len(s.nvr.states())
        get(f'/sensor?{sid(1)}')
        wait_until(lambda: len(s.nvr.states()) > before, timeout=1)
        check('an alert reaches the NVR while Telegram does not answer', s.nvr.states()[before:before + 1] == ['true'], s.nvr.states()[before:])
        tg.hang.set()
        clear(1)
        check('and the messages waiting for Telegram then go', poll(tele, lambda t: t['waiting'] == 0, timeout=15)['waiting'] == 0)

        control('telegram-port 0')  # Telegram out of reach: the message waits, and the page says why
        api('POST', '/api/webhook/test', 'x=1')
        down = poll(tele, lambda t: t['last'] == 'could not reach Telegram')
        check('Telegram out of reach is said, and the message waits to go again', down['last'] == 'could not reach Telegram' and down['waiting'] == 1, down)
    finally:
        control('telegram-port 0')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        tg.close()


class PretendCheckService:
    """A check-in service, as healthchecks.io: each GET's path (asked), answered with code; hang keeps the answers back
    until released."""

    def __init__(self):
        self.asked, self.code = [], 200
        self.hang = threading.Event()
        self.hang.set()
        me = self

        class Service(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                me.hang.wait(30)
                me.asked.append(self.path)
                try:
                    self.send_response(me.code)
                    self.send_header('Content-Length', '2')
                    self.end_headers()
                    self.wfile.write(b'OK')
                except OSError:
                    pass  # the hub gave up waiting, as it should with a service that does not answer

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Service)
        self.port = self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.hang.set()
        self.server.shutdown()
        self.server.server_close()


@case(pc=True)
def telegram_commands(s):
    """The saved chat commands the hub through the bot, once commands are on: its status, arming, a camera's picture and
    each sensor; disarming only when allowed, and after a question with buttons. Another chat is ignored, as is what was
    sent before the hub listened; and an alert never waits for the listening."""
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    tele = lambda: get_json('/api/webhook')['telegram']
    last = lambda: tg.sent()[-1].get('text', '') if tg.sent() else ''
    hook = f'alerts=1&problems=1&tgtoken={urllib.parse.quote(TOKEN)}&tgchat=111'
    try:
        tg.write('/disarm', ago=5)  # sent before the hub listened: passed over
        check('commands are off until chosen', api('POST', '/api/webhook', hook)[0] == 200 and tele()['commands'] is False)
        time.sleep(1.5)
        check('and nothing listens meanwhile', not [b for b in tg.calls('getUpdates') if 'offset' in b])
        check('commands are turned on', api('POST', '/api/webhook', hook + '&tgcmd=1')[0] == 200 and tele()['commands'] is True
              and tele()['disarm'] is False)
        check('the bot\'s / menu is set, with /snap', wait_until(lambda: tg.calls('setMyCommands'), timeout=10)
              and [c['command'] for c in tg.calls('setMyCommands')[-1]['commands']] == ['status', 'away', 'home', 'disarm', 'snap', 'sensors', 'unmute', 'help'],
              tg.calls('setMyCommands')[-1:])
        check('and the hub listens', poll(tele, lambda t: t['listen'] == 'listening', timeout=10)['listen'] == 'listening', tele())
        time.sleep(1)
        check('what was sent before it listened is not acted on', get_json('/api/arm')['mode'] == 'away' and not tg.sent(), tg.sent())

        tg.write('/status')
        check('/status answers how the hub is', wait_until(lambda: 'Armed away' in last(), timeout=10) and 'Nodes:' in last(), last())
        tg.write('/status', chat=999)
        before = len(tg.sent())
        time.sleep(2)
        check('another chat is told nothing', len(tg.sent()) == before, tg.sent()[before:])
        tg.write('/disarm')
        check('disarming is refused while not allowed', wait_until(lambda: 'Disarming from Telegram is off' in last(), timeout=10)
              and get_json('/api/arm')['mode'] == 'away', last())
        tg.write('/sensors')
        check('/sensors lists each sensor and its state', wait_until(lambda: 'The sensors:' in last(), timeout=10)
              and '• Front "gate": ' in last() and '• 02-00-00-00-00-01/2: ' in last(), last())

        check('disarming is allowed', api('POST', '/api/webhook', hook + '&tgcmd=1&tgdis=1')[0] == 200 and tele()['disarm'] is True)
        poll(tele, lambda t: t['listen'] == 'listening', timeout=10)
        tg.write('/disarm')
        check('/disarm asks first, with buttons for how long', wait_until(lambda: 'Disarm the hub?' in last(), timeout=10)
              and get_json('/api/arm')['mode'] == 'away'
              and [b['callback_data'] for row in tg.sent()[-1]['reply_markup']['inline_keyboard'] for b in row] == ['d0', 'd60', 'd480', 'dx'],
              tg.sent()[-1:])
        tg.press('d60', message_id=7)
        check('a button disarms for that long', wait_until(lambda: get_json('/api/arm')['mode'] == 'disarmed', timeout=10)
              and get_json('/api/arm')['timed'], get_json('/api/arm'))
        check('the press is answered and its question changed, so it cannot be pressed again',
              wait_until(lambda: tg.calls('answerCallbackQuery') and tg.calls('editMessageText'), timeout=10)
              and tg.calls('editMessageText')[-1]['message_id'] == 7 and 'Disarmed for 1 h.' in tg.calls('editMessageText')[-1]['text'],
              tg.calls('editMessageText')[-1:])
        events = get_json('/api/events')[:5]
        check('and the history says it came from Telegram', any('Telegram' in json.dumps(e) for e in events), events)
        tg.write('/away')
        check('/away arms away', wait_until(lambda: get_json('/api/arm')['mode'] == 'away', timeout=10) and wait_until(lambda: 'Armed away.' in last()))
        tg.write('/snap')
        check('/snap with no camera brought in says so', wait_until(lambda: 'No camera has a picture yet' in last(), timeout=10), last())

        # The messages never wait for the listening: an alert goes while a request listens.
        before = len(tg.sent())
        get(f'/sensor?{sid(1)}')
        check('an alert reaches the chat while the hub listens', wait_until(lambda: any('Alert' in b.get('text', '') for b in tg.sent()[before:]), timeout=10))
        clear(1)
        control('end-alerts')
        check('Find my chat lists the chats heard while listening', api('POST', '/api/telegram/find', 'x=1')[0] == 200
              and poll(tele, lambda t: t['find'] != 'looking')['chats'][:1] == [{'id': '999', 'name': 'Ana'}], tele())
        check('commands are turned off', api('POST', '/api/webhook', hook)[0] == 200 and tele()['commands'] is False and tele()['disarm'] is False)
        time.sleep(1.5)
        tg.write('/disarm')
        tg.press('d0')
        time.sleep(2)
        check('and then nothing is acted on', get_json('/api/arm')['mode'] == 'away')
    finally:
        control('end-alerts')
        control('telegram-port 0')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        if get_json('/api/arm')['mode'] != 'away':
            api('POST', '/api/arm', 'mode=away')
        tg.close()


@case(pc=True)
def telegram_alert_buttons(s):
    """With commands on, each alert in Telegram has buttons: disarm, which asks first; mute that sensor's messages for an
    hour, while the NVR still records its alerts; and it was me, noted in the history. Each changes the alert to say so."""
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    tele = lambda: get_json('/api/webhook')['telegram']
    hook = f'alerts=1&problems=1&tgtoken={urllib.parse.quote(TOKEN)}&tgchat=111'
    alerts = lambda: [b for b in tg.sent() if 'Alert' in b.get('text', '')]
    history = lambda: json.dumps(get_json('/api/events')[:6])
    key = name(1)
    try:
        api('POST', '/api/webhook', hook + '&tgcmd=1&tgdis=1')
        check('the hub listens for the buttons', poll(tele, lambda t: t['listen'] == 'listening', timeout=10)['listen'] == 'listening')
        get(f'/sensor?{sid(1)}')
        check('an alert comes with its buttons', wait_until(lambda: alerts(), timeout=10) and 'reply_markup' in alerts()[-1]
              and [b['callback_data'] for row in alerts()[-1]['reply_markup']['inline_keyboard'] for b in row] == ['dq', f'm:{key}', f'y:{key}'],
              alerts()[-1:])
        clear(1)
        control('end-alerts')

        tg.press(f'm:{key}', message_id=21)
        edited = lambda: [b for b in tg.calls('editMessageText') if b.get('message_id') == 21]
        check('Mute changes the alert to say so, with Unmute', wait_until(edited, timeout=10) and 'muted for 1 h' in edited()[-1]['text']
              and edited()[-1]['reply_markup']['inline_keyboard'][0][0]['callback_data'] == f'u:{key}', edited()[-1:])
        muted = get_json('/api/overview')['muted']
        check('the Overview lists it muted', [m['sensor'] for m in muted] == [key] and 3500 < muted[0]['left_s'] <= 3600, muted)
        row = next(r for r in get_json('/api/espnow')['nodes'] if r['node'] + '/' + str(r['input']) == key)
        check('and its sensor page', row['muted_s'] is not None and row['muted_s'] > 3500, row.get('muted_s'))
        check('the history says so', 'messages muted' in history(), history())
        before, nvr = len(alerts()), len(s.nvr.states())
        get(f'/sensor?{sid(1)}')
        check("a muted sensor's alert still reaches the NVR", wait_until(lambda: 'true' in s.nvr.states()[nvr:], timeout=5), s.nvr.states()[nvr:])
        time.sleep(2)
        check('but no message is sent for it', len(alerts()) == before, alerts()[before:])
        clear(1)
        control('end-alerts')

        check('Unmute on the page puts its messages back', api('POST', '/api/unmute', f'sensor={key}')[0] == 200
              and get_json('/api/overview')['muted'] == [] and 'messages unmuted' in history(), history())
        check('a sensor that is not there is refused', api('POST', '/api/unmute', 'sensor=02-00-00-00-00-09/1')[0] == 404)
        tg.press(f'y:{key}', message_id=22)
        check('It was me is noted in the history', wait_until(lambda: 'it was you' in history(), timeout=10), history())
        check('and said on the alert', wait_until(lambda: [b for b in tg.calls('editMessageText') if b.get('message_id') == 22
                                                         and 'it was you' in b['text']], timeout=10))
        before = len(tg.sent())
        tg.press('dq', message_id=23)
        check('Disarm asks first', wait_until(lambda: any('Disarm the hub?' in b.get('text', '') for b in tg.sent()[before:]), timeout=10)
              and get_json('/api/arm')['mode'] == 'away')

        api('POST', '/api/webhook', hook)  # commands off: no buttons, as no press would be heard
        before = len(alerts())
        get(f'/sensor?{sid(1)}')
        check('with commands off, an alert has no buttons', wait_until(lambda: len(alerts()) > before, timeout=10)
              and 'reply_markup' not in alerts()[-1], alerts()[-1:])
    finally:
        clear(1)
        control('end-alerts')
        api('POST', '/api/unmute', f'sensor={key}')
        control('telegram-port 0')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        if get_json('/api/arm')['mode'] != 'away':
            api('POST', '/api/arm', 'mode=away')
        tg.close()


@case(pc=True)
def the_outside_check(s):
    """The hub calls a check-in service's address every few minutes, so the service can say when the calls stop; while
    the hub is not protecting it calls the address for a failure instead, at once when that changes. The address is never
    shown, a slow service is given up on, and saving the other notification settings keeps it."""
    svc = PretendCheckService()
    url = f'http://127.0.0.1:{svc.port}/ping/abc'
    check_ = lambda: get_json('/api/webhook')['check']
    try:
        check('an address that is not http or https is refused', api('POST', '/api/checkin', 'url=ftp%3A%2F%2Fx%2Fy')[0] == 400)
        check('Send a check now needs an address', api('POST', '/api/checkin/test', 'x=1')[0] == 400)
        check('the address is saved', api('POST', '/api/checkin', f'url={urllib.parse.quote(url, safe="")}&every=5')[0] == 200)
        page = api('GET', '/api/webhook')[1]
        check('and never shown again, only that there is one', check_()['set'] is True and b'/ping/abc' not in page and check_()['every'] == 5)
        # No NVR set here, so the hub is not protecting: the first call, at once, says something is wrong.
        check('the first call goes at once, saying something is wrong while the hub is not protecting',
              wait_until(lambda: svc.asked, timeout=10) and svc.asked[0] == '/ping/abc/fail', svc.asked)
        k = poll(check_, lambda k: k['last'] == 'received')
        check('the page says the service received it, and what it was told', k['last'] == 'received' and k['problem'] is True and k['agoS'] is not None, k)
        o = get_json('/api/overview')
        check('the Overview shows it getting through', o['check']['set'] and o['check']['ok'], o['check'])
        check('and it counts as ready', o['ready']['outside'] is True, o['ready'])

        api('POST', '/api/nvr', 'ip=127.0.0.1')
        soap('CreatePullPointSubscription', '/onvif/events')  # this PC listens, as an NVR that pulls events would
        check('the NVR listens', wait_until(lambda: get_json('/api/overview')['nvr']['listening'], timeout=10))
        before = len(svc.asked)
        check('once protecting, the service is told so within half a minute, not at the next interval',
              wait_until(lambda: '/ping/abc' in svc.asked[before:], timeout=40), svc.asked[before:])

        before = len(svc.asked)
        check('Send a check now calls at once', api('POST', '/api/checkin/test', 'x=1')[0] == 200
              and wait_until(lambda: len(svc.asked) > before, timeout=10) and svc.asked[-1] == '/ping/abc', svc.asked[before:])
        svc.code = 500
        api('POST', '/api/checkin/test', 'x=1')
        check('a refusal is said', poll(check_, lambda k: k['last'] != 'received', timeout=10)['last'] == 'the service answered 500', check_())
        svc.code = 200
        svc.hang.clear()  # a service that does not answer
        api('POST', '/api/checkin/test', 'x=1')
        started = time.time()
        k = poll(check_, lambda k: k['last'] == 'could not reach the service', timeout=15)
        check('a service that does not answer is given up on within seconds', k['last'] == 'could not reach the service'
              and time.time() - started < 10, (k, time.time() - started))
        svc.hang.set()

        check('saving the other notification settings keeps the check', api('POST', '/api/webhook', 'alerts=1&problems=1')[0] == 200
              and check_()['set'] is True and check_()['every'] == 5, check_())
        check('how often must be 1 to 60 minutes', api('POST', '/api/checkin', 'every=61')[0] == 400)
        check('it can be forgotten', api('POST', '/api/checkin', 'forget=1')[0] == 200 and check_()['set'] is False
              and get_json('/api/overview')['ready']['outside'] is False)
        before = len(svc.asked)
        time.sleep(2)
        check('and then nothing more is called', len(svc.asked) == before, svc.asked[before:])
    finally:
        svc.hang.set()
        api('POST', '/api/checkin', 'forget=1')
        api('POST', '/api/nvr', 'ip=')
        svc.close()


@case(pc=True)
def a_notification_refused_for_what_it_is_is_not_held(s):
    """A message its server refuses for what it is, with an HTTP 400, would be refused again: it is dropped at once, so
    it cannot hold back the alerts behind it for half an hour."""
    hook = HookCatcher(refuse=1, code=400)
    try:
        api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')
        dropped = get_json('/api/webhook')['dropped']
        api('POST', '/api/webhook/test', 'x=1')
        get(f'/sensor?{sid(1)}')
        check('the refused one was dropped, and the alert after it came at once', hook.wait_for(1)
              and json.loads(hook.received[0][1])['event'] == 'alert', [b for _, b in hook.received])
        check('and counted as dropped', get_json('/api/webhook')['dropped'] == dropped + 1, get_json('/api/webhook'))
        clear(1)
    finally:
        hook.close()


@case(pc=True)
def a_notification_waits_while_the_hub_is_off_its_network(s):
    """Off its network the hub tries nothing, so no try is spent where it cannot get through: the alert waits, and goes
    once the hub is back."""
    hook = HookCatcher()
    try:
        api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')
        control('offline')
        get(f'/sensor?{sid(1)}')
        time.sleep(3)
        check('nothing is sent while the hub is off its network', not hook.received and not hook.refused, hook.received)
        check('the alert waits', get_json('/api/webhook')['waiting'] >= 1, get_json('/api/webhook'))
        control('online')
        check('and is sent once it is back', hook.wait_for(1) and json.loads(hook.received[0][1])['event'] == 'alert', hook.received)
        clear(1)
    finally:
        control('online')
        hook.close()


@case(pc=True)
def a_notification_its_server_refuses_is_sent_again(s):
    """A notification its server answers with an error, as while Home Assistant restarts, is kept and sent again, and
    the one after it waits its turn."""
    hook = HookCatcher(refuse=1)
    try:
        check('the webhook is saved', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')[0] == 200)
        api('POST', '/api/webhook/test', 'x=1')
        get(f'/sensor?{sid(1)}')
        check('the first try was refused', bool(wait_until(lambda: hook.refused, timeout=5)), hook.refused)
        arrived = wait_until(lambda: len(hook.received) >= 2, timeout=20)  # the next try comes 10 s later
        events = [json.loads(b)['event'] for _, b in hook.received]
        check('it is sent again, and arrives before the one after it', bool(arrived) and events[:2] == ['test', 'alert'], events)
        check('the refused one was the test message', json.loads(hook.refused[0])['event'] == 'test', hook.refused)
        clear(1)
    finally:
        hook.close()


@case(pc=True)
def webhook_formats(s):
    """The camera to look at, ntfy and Gotify, and the weekly summary."""
    path = name(1)
    hook = HookCatcher()
    try:
        # A plain-text message that starts as JSON does is still sent as text: the format goes with each message.
        api('POST', f'/api/sensor-settings?path={path}', 'name=%7BGate%7D')
        api('POST', '/api/webhook', f'url={hook.url}&format=text&alerts=1&problems=0')
        count = len(hook.received)
        get(f'/sensor?{sid(1)}')
        check('plain text from a sensor named like JSON is still sent as text', hook.wait_for(count + 1) and hook.received[count][0].startswith('text/plain')
              and hook.received[count][1].decode() == '🚨 Alert: {Gate}', hook.received[count:])
        clear(1)
        api('POST', f'/api/sensor-settings?path={path}', 'name=' + urllib.parse.quote(SENSOR_1_NAME))

        # The camera that covers a sensor, named wherever its alerts are.
        camera = urllib.parse.quote('Camera 3, gate', safe='')
        check('a camera on two lines is refused', api('POST', f'/api/sensor-settings?path={path}', 'camera=Camera%0A3')[0] == 400)
        check('a camera name over 32 characters is refused', api('POST', f'/api/sensor-settings?path={path}', 'camera=' + 'x' * 33)[0] == 400)
        check('a sensor can name the camera that covers it', api('POST', f'/api/sensor-settings?path={path}', f'camera={camera}')[0] == 200)
        entry = [n for s in get_json('/api/tree')['nodes'] if s['mac'] == SENSORS[1][0] for n in s['sensors'] if n['input'] == SENSORS[1][1]][0]
        check('the Sensors page data shows the camera', entry['camera'] == 'Camera 3, gate', entry)
        kept = api('GET', f'/api/file?path={path}/sensor.txt')
        check("it is kept in the sensor's file, with its name", kept == (200, b'name=Front "gate"\ncamera=Camera 3, gate\n'), kept)
        api('POST', '/api/webhook', f'url={hook.url}&format=json&alerts=1&problems=0')
        count = len(hook.received)
        get(f'/sensor?{sid(1)}')
        alert = json.loads(hook.received[count][1]) if hook.wait_for(count + 1) else {}
        check('an alert names its camera to the webhook', alert.get('camera') == 'Camera 3, gate' and alert.get('message', '').endswith('\nCamera: Camera 3, gate'),
              alert)
        newest = [e for e in json.loads(get('/events')[1]) if e['sensor'] == path][0]
        check('and on the Events page', newest.get('camera') == 'Camera 3, gate', newest)
        clear(1)
        api('POST', f'/api/sensor-settings?path={path}', '')
        check('a sensor without a camera has none in its events', 'camera' not in json.loads(get('/events')[1])[0])

        # ntfy: plain text to the topic, with a title, a priority and a tag in the headers, and its access token.
        check('ntfy needs a topic in the address', api('POST', '/api/webhook', 'format=ntfy&alerts=1&url=' + urllib.parse.quote(hook.base + '/', safe=''))[0] == 400)
        check('an unknown format is refused', api('POST', '/api/webhook', f'format=telegram&url={hook.url}')[0] == 400)
        check('a token with a space is refused', api('POST', '/api/webhook', f'format=ntfy&url={hook.url}&token=a%20b')[0] == 400)
        check('ntfy is saved with a token', api('POST', '/api/webhook', f'format=ntfy&url={hook.url}&token=tk_secret1&alerts=1&problems=1')[0] == 200)
        saved = get_json('/api/webhook')
        check('the page is told a token is saved, never the token', saved['format'] == 'ntfy' and saved['token'] is True and 'tk_secret1' not in json.dumps(saved), saved)
        count = len(hook.received)
        get(f'/sensor?{sid(1)}')
        if hook.wait_for(count + 1):
            where, h = hook.heads[count]
            body = hook.received[count][1].decode()
            check('an alert goes to the ntfy topic as text', where == '/hub' and hook.received[count][0].startswith('text/plain') and body == '🚨 Alert: Front "gate"', (where, body))
            check('with a title, an urgent priority and a tag', h.get('Title', '') == 'Alert: Front "gate"'  # its icon left to the tag's and h.get('Priority') == '5'
                  and h.get('Tags') == 'rotating_light', h)
            check('and the access token', h.get('Authorization') == 'Bearer tk_secret1', h)
        else:
            check('an alert reaches ntfy', False)
        clear(1)
        check('saving again with the token left blank keeps it', api('POST', '/api/webhook', f'format=ntfy&url={hook.url}&alerts=1')[0] == 200
              and get_json('/api/webhook')['token'] is True)
        check('the token can be forgotten', api('POST', '/api/webhook', f'format=ntfy&url={hook.url}&alerts=1&forget=1')[0] == 200
              and get_json('/api/webhook')['token'] is False)
        count = len(hook.received)
        api('POST', '/api/webhook/test', 'x=1')
        if hook.wait_for(count + 1):
            h = hook.heads[count][1]
            check('a test goes with a middling priority and no token once forgotten', h.get('Priority') == '3' and 'Authorization' not in h, h)

        # Gotify: JSON with a title, the message and a priority, and the application's token in a header.
        check('Gotify needs a token', api('POST', '/api/webhook', 'format=gotify&alerts=1&url=' + urllib.parse.quote(hook.base + '/message', safe=''))[0] == 400)
        gotify = urllib.parse.quote(hook.base + '/message', safe='')
        check('Gotify is saved', api('POST', '/api/webhook', f'format=gotify&url={gotify}&token=AppToken.1&alerts=1&problems=1')[0] == 200)
        count = len(hook.received)
        get(f'/sensor?{sid(1)}')
        if hook.wait_for(count + 1):
            where, h = hook.heads[count]
            message = json.loads(hook.received[count][1])
            check('an alert goes to Gotify as its message', where == '/message' and set(message) == {'title', 'message', 'priority'}
                  and message['priority'] == 10 and message['title'] == '🚨 Alert: Front "gate"', message)
            check("with the application's token", h.get('X-Gotify-Key') == 'AppToken.1', h)
        else:
            check('an alert reaches Gotify', False)
        clear(1)

        # The weekly summary: its day and time, and one sent now.
        check('a weekly day past Saturday is refused', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&weekday=7')[0] == 400)
        check('the weekly summary is saved', api('POST', '/api/webhook', f'url={hook.url}&format=json&alerts=1&problems=1&weekday=1&weekminute=1200')[0] == 200)
        saved = get_json('/api/webhook')
        check('and reads back', saved['weekday'] == 1 and saved['weekminute'] == 1200 and saved['format'] == 'json', saved)
        count = len(hook.received)
        check('one can be sent now', api('POST', '/api/webhook/weekly', 'x=1')[0] == 200)
        weekly = json.loads(hook.received[count][1]) if hook.wait_for(count + 1) else {}
        check('the weekly summary counts the week', weekly.get('event') == 'weekly summary' and weekly.get('alerts', 0) >= 3
              and weekly.get('busiest') and weekly.get('message', '').startswith('📊 Weekly summary, '), weekly)
        if time.gmtime().tm_sec > 54:
            time.sleep(7)  # not at the end of a minute, which would be over before the hub looks
        now = time.gmtime()
        day = (now.tm_wday + 1) % 7  # Python counts from Monday, the hub from Sunday
        count = len(hook.received)
        api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1&weekday={day}&weekminute={now.tm_hour * 60 + now.tm_min}')
        check('the weekly summary arrives at its time', hook.wait_for(count + 1) and json.loads(hook.received[count][1]).get('event') == 'weekly summary', hook.received[count:])
        time.sleep(1)  # time for a second one to be wrongly sent
        check('and only once', len(hook.received) == count + 1, hook.received[count + 1:])
        api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')
    finally:
        api('POST', f'/api/sensor-settings?path={path}', '')
        hook.close()


@case(pc=True)
def trouble_reports(s):
    """The daily check, a sensor firing too often, and nodes going quiet together, with the webhook catching what is sent."""
    hook = HookCatcher()
    try:
        def sent(event):
            found = []
            for _, body in list(hook.received):
                try:
                    message = json.loads(body)
                except ValueError:
                    continue
                if message.get('event') == event:
                    found.append(message)
            return found

        # The daily check, set for this minute: the PC build's local time is UTC.
        if time.gmtime().tm_sec > 54:
            time.sleep(7)  # not at the end of a minute, which would be over before the hub looks
        now = time.gmtime()
        minute = now.tm_hour * 60 + now.tm_min
        check('a daily check time past midnight is refused', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1&daily=1440')[0] == 400)
        check('the daily check time is saved', api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1&daily={minute}')[0] == 200
              and get_json('/api/webhook')['daily'] == minute)
        daily = wait_until(lambda: sent('daily check'), timeout=5)
        check('the daily check arrives at its time', len(daily) == 1 and daily[0]['nodes'] >= 2 and daily[0]['message'].startswith('📋 Daily check, ')
              and 'nvrListening' in daily[0], daily)
        check("it tells the day's least free memory, and what was open then",
              daily and daily[0].get('memoryLow_kb') == 30 and daily[0].get('memoryLowWeb') == 3 and daily[0].get('memoryLowVideo') == 1, daily)
        check('and says so in words when it was low', daily and '⚠️ Free memory fell to 30 KB' in daily[0]['message'], daily)
        time.sleep(1)  # time for a second one to be wrongly sent
        check('and only once', len(sent('daily check')) == 1)
        api('POST', '/api/webhook', f'url={hook.url}&alerts=1&problems=1')
        check('no time turns the daily check off', get_json('/api/webhook')['daily'] == -1)

        # A sensor firing far too often is reported once; every alert still goes through.
        control('busy-alerts 3')
        for _ in range(4):
            get(f'/sensor?{sid(6)}')
            clear(6)
        control('busy-alerts 100000')
        busy = [e for e in event_list() if e['event'] == 'firing often' and e['sensor'] == name(6)]
        check('a sensor firing often is logged once', len(busy) == 1, busy)
        check('and sent as a node problem', wait_until(lambda: sent('firing often'), timeout=5))

        # Nodes that report steadily and then stop together.
        nodes = (SENSORS[1][0], SENSORS[4][0])
        for folder in nodes:
            api('POST', f'/api/node-settings?path={folder}', 'every=600')
        for n in (1, 4):
            get(f'/sensor?{sid(n)}')
            clear(n)
        control('overdue-ms 1500')  # instead of 12 minutes for a node that reports every 10
        jam = poll(lambda: [e for e in event_list() if e['event'] == 'possible jamming'], lambda found: found, timeout=6)
        check('nodes going quiet together are logged as possible jamming', len(jam) == 1 and jam[0]['sensor'] == 'hub' and 'nodes' in jam[0]['detail'], jam)
        check('and sent as a node problem', wait_until(lambda: sent('possible jamming'), timeout=5))
        time.sleep(1)
        check('once', len([e for e in event_list() if e['event'] == 'possible jamming']) == 1)
        control('overdue-ms 0')
        for folder in nodes:
            api('POST', f'/api/node-settings?path={folder}', '')
    finally:
        hook.close()


@case(pc=True)
def what_needs_the_password(s):
    """The webhook settings, the event history and the status."""
    check('the webhook settings need the web password', api('GET', '/api/webhook', auth=False)[0] == 401)
    check('the event history needs the web password', api('GET', '/api/events', auth=False)[0] == 401)
    check('/status needs the web password', http_status('/status') == 401)


@case(pc=True)
def a_reply_too_large_for_memory(s):
    """A reply larger than the memory left fails alone, and the hub keeps running."""
    for _ in range(8):  # a history longer than the 2 KB the hub has left
        get(f'/sensor?{sid(6)}')
        clear(6)
    control('memory-short')
    code = api('GET', '/api/events')[0]
    control('memory-normal')
    check('a reply larger than the memory left fails alone, and the hub keeps running', code == 507 and api('GET', '/api/events')[0] == 200, code)


@case(pc=True)
def storage_that_refuses_every_write(s):
    """Reports are confirmed only once saved; but with storage that refuses every write, as one that failed, the hub
    confirms them after a while all the same: the alert went to the NVR when it came, and a node never confirmed would
    resend until its battery ran out."""
    control('last-sent')
    control('confirm-unsaved-ms 1500')
    control('writes-fail')
    try:
        control('radio-alert')
        time.sleep(0.5)
        check('an alert with storage refusing every write still reaches the NVR', name(1) in status()['active'], status())
        early = control('last-sent')
        check('but is not confirmed at once, as it could not be saved', early == '', early)
        time.sleep(1.5)
        control('radio-alert')  # the node's resend
        sent = wait_until(lambda: control('last-sent'))
        check('after a while it is confirmed unsaved, so the node stops resending', sent.startswith('020000000001 030101'), sent)
    finally:
        control('writes-work')
        control('confirm-unsaved-ms 60000')
        clear(1)


@case(pc=True)
def no_memory_left_at_all(s):
    """A radio alert still starts, is logged and is confirmed, and the hub keeps running."""
    dropped = int(control('memory-failures'))
    control('last-sent')
    control('memory-gone')
    control('radio-alert')
    time.sleep(0.3)  # passes of the hub's loop with no memory at all
    control('memory-normal')
    check('an alert with no memory left reaches the NVR, and the hub keeps running', name(1) in status()['active'], status())
    newest = event_list()[0]
    check('an alert with no memory left is logged', newest['sensor'] == name(1) and newest['active'] is True and newest['kind'] == 0, newest)
    sent = wait_until(lambda: control('last-sent'))
    check('an alert with no memory left is confirmed once saved', sent.startswith('020000000001 030101'), sent)
    check('the hub counts the work it dropped for lack of memory', int(control('memory-failures')) > dropped)
    clear(1)


@case(pc=True)
def events_list_tag(s):
    """The Events page asks every 3 seconds; an unchanged list is answered without being built again."""
    def events_tagged(tag=None):
        headers = {'Authorization': login_header('GET', '/api/events')} if PASSWORD else {}
        if tag:
            headers['If-None-Match'] = tag
        r = fetch('GET', '/api/events', None, headers, timeout=15)
        return r.status, r.getheader('ETag')

    code, tag = events_tagged()
    check('the event list carries a tag', code == 200 and tag, tag)
    check('an unchanged event list is not sent again', events_tagged(tag) == (304, tag), events_tagged(tag))
    get(f'/sensor?{sid(1)}')
    clear(1)
    check('a new event changes the tag', events_tagged(tag)[0] == 200)


@case(pc=True)
def alerts_the_nvr_missed(s):
    """Alerts the NVR did not get, played once it listens again. Nothing subscribes from 192.0.2.8, so with that as the
    NVR's address it is not listening."""
    path = name(1)
    api('POST', '/api/nvr', 'ip=192.0.2.8')
    control('nvr-gone-fast')  # the NVR counts as gone after 3 s here, instead of 3 minutes
    get(f'/sensor?{sid(1)}')
    # Counted as missed once it has not been shown to the NVR for 12 s (CAM_DELIVERY_PROOF_MS).
    missed = poll(event_list, lambda l: l and any(e['kind'] == 5 for e in l[:2]), timeout=20)
    check('an alert the NVR is not listening for is logged as not delivered', missed and any(e['kind'] == 5 and e['sensor'] == path and e['event'] == 'alert not delivered' for e in missed[:2]), missed[:3])
    gone = poll(event_list, lambda l: any(e['kind'] == 6 for e in l[:3]))
    check('the NVR not listening is logged as a hub event', [e['sensor'] for e in gone[:3] if e['kind'] == 6] == ['hub'], gone[:3])
    clear(1)
    soap('CreatePullPointSubscription', '/onvif/events')  # this PC now listens, as an NVR that pulls events would
    api('POST', '/api/nvr', 'ip=127.0.0.1')
    back = poll(event_list, lambda l: l and any(e['kind'] == 7 for e in l[:2]))
    check('the NVR listening again is logged', back and any(e['kind'] == 7 and e['sensor'] == 'hub' for e in back[:2]), back[:2])
    check('the alert the NVR missed plays once it listens again, as a past event', wait_until(lambda: name(1) in status()['active'], timeout=15), status())

    # The NVR goes during the replay, after its push showed the replay to it: the replay got there, so it is neither
    # logged as missed nor played again. (One missed again waits again without a second entry: see the unit tests.)
    missed_before = sum(e['kind'] == 5 for e in event_list())
    time.sleep(1)  # the replay's push reaches this PC
    api('POST', '/api/nvr', 'ip=192.0.2.8')
    control('end-alerts')
    time.sleep(13)  # past its check, which would count it missed had it not been shown
    check('a replay the NVR was shown is not logged as missed', sum(e['kind'] == 5 for e in event_list()) == missed_before, event_list()[:3])
    api('POST', '/api/nvr', 'ip=127.0.0.1')
    time.sleep(3)  # time for it to wrongly play again
    check('nor played again when the NVR is back', name(1) not in status()['active'] and status()['delayed_waiting'] == 0, status())
    flagged = sum(e['kind'] == 5 for e in event_list())
    get(f'/sensor?{sid(1)}')
    time.sleep(13)  # past the check, which counts an alert not shown to the NVR within 12 s as missed
    check('an alert the NVR is listening for is not flagged', sum(e['kind'] == 5 for e in event_list()) == flagged, event_list()[:3])
    clear(1)
    # A past event waits while the NVR is not listening, rather than playing to nobody and being logged as missed.
    missed = sum(e['kind'] == 5 for e in event_list())
    api('POST', '/api/nvr', 'ip=192.0.2.8')
    get(f'/sensor?{sid(2)}&age=500')
    time.sleep(7)  # longer than a play would take
    check('a past event waits while the NVR is not listening', name(2) not in status()['active'] and status()['delayed_waiting'] >= 1
          and sum(e['kind'] == 5 for e in event_list()) == missed, status())
    api('POST', '/api/nvr', 'ip=127.0.0.1')
    check('and plays once it listens again', wait_until(lambda: name(2) in status()['active'], timeout=15), status())
    control('end-alerts')
    control('nvr-gone-normal')
    api('POST', '/api/nvr', 'ip=')


@case(pc=True)
def alerts_waiting_for_the_nvr_can_be_cleared(s):
    """Test alerts the NVR was away for can be cleared, so it does not record them later. Not while an alert is on, whose
    record would go unchecked, and the clearing is logged, so it cannot pass unseen."""
    api('POST', '/api/nvr', 'ip=192.0.2.8')  # nothing subscribes from there, so the NVR is not listening
    try:
        get(f'/sensor?{sid(1)}')
        get(f'/sensor?{sid(2)}&age=500')
        code, body = api('POST', '/api/waiting/clear', '')
        check('waiting alerts are not cleared while an alert is on', code == 409, (code, body))
        control('end-alerts')
        poll(status, lambda st: not st['active'])
        before = status()['delayed_waiting']
        code, body = api('POST', '/api/waiting/clear', '')
        cleared = json.loads(body).get('cleared') if code == 200 else None
        check('then they are cleared, and the hub says how many', code == 200 and cleared is not None and cleared >= before >= 1, (code, body, before))
        check('none waits after', status()['delayed_waiting'] == 0, status())
        logged = poll(event_list, lambda l: l and any(e['kind'] == 22 for e in l[:3]))
        check('the clearing is logged as a hub event', logged and any(e['kind'] == 22 and e['sensor'] == 'hub' for e in logged[:3]), (logged or [])[:3])
        api('POST', '/api/nvr', 'ip=127.0.0.1')
        time.sleep(3)  # time for the hub to wrongly play one that was cleared
        check('nothing cleared plays once the NVR listens', name(2) not in status()['active'], status())
    finally:
        control('end-alerts')
        api('POST', '/api/nvr', 'ip=')


@case(pc=True)
def a_report_waits_for_a_busy_hub(s):
    """A report that arrives while every web connection is busy waits for one, instead of being turned away."""
    idle = [socket.create_connection((HOST, WEB)) for _ in range(6)]
    time.sleep(0.3)  # time for the hub to take them all
    result = {}
    sender = threading.Thread(target=lambda: result.update(code=get(f'/sensor?{sid(1)}')[0]))
    sender.start()
    time.sleep(1)  # the report waits meanwhile
    idle.pop().close()
    sender.join(15)
    for c in idle:
        c.close()
    check('a report sent while every connection is busy waits, and arrives', result.get('code') == 200, result)
    clear(1)


@case(pc=True)
def a_live_alert_interrupts_a_past_event(s):
    """A live alert never shares its NVR record with a past event: the past event stops and plays again later."""
    get(f'/sensor?{sid(2)}&age=500')
    playing = wait_until(lambda: name(2) in status()['active'], timeout=20)
    get(f'/sensor?{sid(1)}')
    now_on = status()
    check('a live alert stops a past event that was playing', playing and now_on['active'] == [name(1)] and now_on['delayed_waiting'] >= 1, now_on)
    control('end-alerts')
    check('and the past event plays again once the live one is over', wait_until(lambda: name(2) in status()['active'], timeout=20), status())
    control('end-alerts')


@case(pc=True)
def a_firmware_upload_pauses_the_hub(s):
    """During an upload the hub drops video and takes nothing new, so the update has the memory it needs."""
    video, code, _ = rtsp_describe()
    video.settimeout(3)
    upload = socket.create_connection((HOST, WEB), timeout=15)
    login = login_header('PUT', '/api/firmware')
    image = signed(b'\xe9' + b'\x01' * 19999)
    upload.sendall(f'PUT /api/firmware HTTP/1.1\r\nHost: {HOST}\r\nAuthorization: {login}\r\nContent-Length: {len(image)}\r\n\r\n'.encode() + image[:2000])
    try:
        video_closed = video.recv(100) == b''
    except OSError:
        video_closed = True
    video.close()
    check('a firmware upload stops the video stream', code == 200 and video_closed, code)
    waiting = {}
    asker = threading.Thread(target=lambda: waiting.update(answer=http_status('/status')))
    asker.start()
    asker.join(1.5)
    check('a request during a firmware upload waits', asker.is_alive(), waiting)
    upload.sendall(image[2000:])
    upload_reply = upload.recv(200)
    upload.close()
    asker.join(15)
    check('it is answered once the upload ends', upload_reply.startswith(b'HTTP/1.1 200') and waiting.get('answer') == 401, (upload_reply[:40], waiting))
    check('the hub still answers after a firmware upload', status()['uptime_s'] >= 0)
    control('firmware-refused')
    try:
        code, reply = api('PUT', '/api/firmware', b'\xe9' + b'\x01' * (1300 * 1024))
    except OSError as e:
        code, reply = type(e).__name__, b''
    control('firmware-allowed')
    check('a refused firmware of full size gets its reason, not a reset', code == 507 and b'could not start the update' in reply, (code, reply[:80]))


@case(pc=True)
def a_sealed_backup(s):
    """The settings backup is sealed with a key the page works out from a passphrase, so the file holds no readable
    secret, and opens only with that key."""
    check('a backup needs a key from the page', api('POST', '/api/backup', 'passphrase=correct%20horse%20battery')[0] == 400)
    check('with enough rounds behind it', sealed_backup(rounds=99999)[0] == 400)
    check('and the web password', sealed_backup(auth=False)[0] == 401)
    code, sealed = sealed_backup()
    check('a sealed backup can be downloaded', code == 200 and sealed.startswith(b'sensorcam-backup sealed 2 pbkdf2-sha256 100000 '), sealed[:60])
    check('with nothing in it readable', b'%68%75%62' not in sealed and b'net.' not in sealed, sealed[:80])
    ready = get_json('/api/overview')['ready']
    check("and the Overview's checklist knows a backup was just made, with every paired node in it",
          ready.get('backupAgo_s') is not None and ready['backupAgo_s'] < 60 and ready['pairedSinceBackup'] is False, ready)
    check('and sealed afresh each time', sealed_backup()[1] != sealed)
    check('it cannot be downloaded unsealed any more', api('GET', '/api/backup')[0] != 200)
    code, reply = api('POST', '/api/restore', sealed, headers=backup_key(sealed, 'wrong passphrase'))
    check('a key from a wrong passphrase is refused, saying so', code == 400 and b'passphrase is wrong' in reply, reply)
    check('nor without a key', api('POST', '/api/restore', sealed)[0] == 400)
    changed = bytearray(sealed)
    changed[-10] = ord('A') if changed[-10] != ord('A') else ord('B')
    check('a sealed backup changed afterwards is refused', api('POST', '/api/restore', bytes(changed), headers=backup_key(sealed))[0] == 400)
    fewer = sealed.replace(b' 100000 ', b' 100001 ', 1)
    check('as is one whose rounds were changed', api('POST', '/api/restore', fewer, headers=backup_key(fewer))[0] == 400)
    check('with its key, it restores', api('POST', '/api/restore', sealed, headers=backup_key(sealed))[0] == 200)
    check('a backup that is not sealed is refused', api('POST', '/api/restore', b'sensorcam-backup 1\nnet.name=hub\n')[0] == 400)
    check('other files are refused as a backup', api('POST', '/api/restore', b'hello')[0] == 400)
    check('restore needs the web password', api('POST', '/api/restore', sealed, auth=False, headers=backup_key(sealed))[0] == 401)


@case(pc=True)
def the_history_can_be_cleared(s):
    """During development the event history can be cleared on the Maintenance page: every event goes, on storage and in
    memory, and the first left says so, as a hub event, so it never goes unseen."""
    get(f'/sensor?{sid(1)}')
    clear(1)
    check('there are events to clear', len(json.loads(get('/events')[1])) > 1)
    check('it is not cleared without being confirmed', api('POST', '/api/history/clear', 'x=1')[0] == 400)
    check('nor without the web password', api('POST', '/api/history/clear', 'confirm=yes', auth=False)[0] == 401)
    check('confirmed, it is cleared', api('POST', '/api/history/clear', 'confirm=yes')[0] == 200)
    events = json.loads(get('/events')[1])
    check('every event is gone but the one saying so, from the hub', len(events) == 1 and events[0]['kind'] == 31
          and events[0]['event'] == 'history cleared' and events[0]['sensor'] == 'hub', events)
    csv = api('GET', '/api/events.csv')[1].decode()
    check('the download has nothing older either', csv.count('\n') <= 2 and 'history cleared' in csv, csv[:300])
    s.restart()
    events = json.loads(get('/events')[1])
    check('and after a restart it stays cleared', [e['kind'] for e in events if e['kind'] != 7] [-1:] == [31] and
          not any(e['kind'] == 0 for e in events), [e['event'] for e in events])

