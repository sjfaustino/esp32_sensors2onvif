"""The web pages in a real browser, against the PC build (pio run -e host): the controls that decide whether an intruder
is recorded. Arming and disarming on the Overview page, the test alert on the Sensors page and a sensor's own page, and a hub
without a password asking for one,
each checked on the page and on the hub, and a pretend NVR that must get the test alerts. The API itself is tested by
e2e_test.py; this checks that the pages use it rightly, and never show the hub armed when it is not.

Needs Playwright and its Chromium:
    pip install playwright==1.52.0
    python -m playwright install chromium
"""
import base64, os, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # the parts beside this file
from e2e_common import *  # noqa: E402,F401,F403
import e2e_common as common  # noqa: E402
from playwright.sync_api import sync_playwright  # noqa: E402

URL = f'http://{HOST}:{WEB}/'
SENSOR = f'{A}/1'


class Dialogs:
    """The browser's own alert, confirm and prompt boxes, which the pages no longer use: each is noted, as a failure, and
    accepted so the test goes on."""

    def __init__(self, page):
        self.seen = []
        page.on('dialog', self.answer)

    def answer(self, d):
        self.seen.append((d.type, d.message))
        d.accept()


def answer(page, accept=True):
    """Answers the question the page asks in its own dialog, confirming or cancelling, and returns its words, title
    first; '' when no question came."""
    try:
        page.wait_for_selector('dialog#ask[open]', timeout=5000)
    except Exception:
        return ''
    words = page.text_content('dialog#ask')
    page.click('#askOk' if accept else '#askCancel')
    page.wait_for_selector('dialog#ask', state='detached', timeout=5000)
    return words


def notice(page, text, timeout=5):
    """Waits until the notice at the foot of the page holds text, and says whether it did."""
    return wait_js(page, 't => { const n = document.getElementById("toast"); return !n.hidden && n.textContent.includes(t); }', text, timeout)


def page_wait(page, condition, timeout=5):
    """Waits through the page, so that its dialogs and other events arrive meanwhile, until condition is true."""
    for _ in range(int(timeout * 20)):
        if condition():
            return True
        page.wait_for_timeout(50)
    return condition()


def wait_js(page, fn, arg=None, timeout=30):
    """Waits until fn, run in the page, is true, and says whether it was. Not wait_for_function, which builds its test
    with eval: the pages' Content Security Policy refuses that, and the tests would see their own wait as the page's."""
    def holds():
        try:
            return bool(page.evaluate(fn, arg))
        except Exception:
            return False
    return page_wait(page, holds, timeout)


def hub_arm():
    return get_json('/api/arm')


def wait_text(page, element, text, timeout=5):
    """Waits until the element's text holds text, and says whether it did."""
    return wait_js(page, '([id, t]) => document.getElementById(id).textContent.includes(t)', [element, text], timeout)


def panel(page):
    return page.text_content('#armPanel') + ' | ' + page.get_attribute('#armPanel', 'class')


def test_arming(page, dialogs):
    page.goto(URL + '#overview')
    check('the Overview page shows the hub armed away, as it starts', wait_text(page, 'armTitle', 'Armed away'), panel(page))
    check('and the nodes at a glance, linked to the Nodes and pairing page',
          page_wait(page, lambda: page.locator('#ovNow a[href="#espnow"]').count() == 1), page.text_content('#ovNow'))
    check('in the colours for armed away, with the same at the top of the page',
          'away' in page.get_attribute('#armPanel', 'class') and wait_text(page, 'modeChip', 'Armed away'), panel(page))
    check('arming away again is not offered', page.is_disabled('#armAway'))

    page.click('#armHome')
    check('Arm home tells the page', wait_text(page, 'armTitle', 'Armed home') and 'home' in page.get_attribute('#armPanel', 'class'), panel(page))
    check('and arms the hub home', hub_arm()['mode'] == 'home', hub_arm())
    check('and says so at the foot of the page, with a way back', notice(page, 'Armed home') and page.is_visible('#toast button'),
          page.text_content('#toast'))
    page.click('#toast button')
    check('Undo arms the hub away again, as it was', wait_text(page, 'armTitle', 'Armed away') and hub_arm()['mode'] == 'away', hub_arm())
    page.click('#armHome')
    wait_text(page, 'armTitle', 'Armed home')
    page.click('#armAway')
    check('Arm away arms the hub away again', wait_text(page, 'armTitle', 'Armed away') and hub_arm()['mode'] == 'away', hub_arm())

    # A disarm stops recording, so the page asks first, in the page; cancelled, nothing changes.
    page.select_option('#armFor', '0')
    page.click('#disarmBtn')
    words = answer(page, accept=False)
    check('Disarm asks first, in the page, saying nothing will be recorded', 'Disarm the hub until armed again?' in words and 'nothing is recorded' in words, words)
    page.wait_for_timeout(500)
    check('a cancelled disarm leaves the hub armed', hub_arm()['mode'] == 'away' and 'Armed away' in page.text_content('#armTitle'), hub_arm())

    page.click('#disarmBtn')
    answer(page)
    check('Disarm until armed again tells the page', wait_text(page, 'armState', 'Until armed again') and wait_text(page, 'armTitle', 'Disarmed'), panel(page))
    a = hub_arm()
    check('and disarms the hub with no end', a['mode'] == 'disarmed' and not a['timed'], a)
    check('the page warns that nothing is recorded', page.is_visible('#armWarn'))
    check('the top of the page says disarmed', wait_text(page, 'modeChip', 'Disarmed'), page.text_content('#modeChip'))
    page.goto(URL + '#overview')  # the line at the top is read again on each page
    check('the line at the top says the hub is disarmed', wait_text(page, 'status', 'disarmed'), page.text_content('#status'))

    page.click('#armAway')
    check('arming hides the warning', wait_text(page, 'armTitle', 'Armed away') and not page.is_visible('#armWarn'))
    page.select_option('#armFor', '30')
    page.click('#disarmBtn')
    answer(page)
    check('Disarm for 30 minutes says when it arms again', wait_text(page, 'armState', 'Arms again in 30 min'), panel(page))
    a = hub_arm()
    check('and the hub arms again in 30 minutes', a['mode'] == 'disarmed' and a['timed'] and 1700 <= (a['left_s'] or 0) <= 1800, a)


def test_a_refused_change_shows_the_truth(page, dialogs):
    # The hub refuses: the page must say so and go on showing what the hub really is, never what was asked for.
    def refuse(route):
        if route.request.method == 'POST':
            route.fulfill(status=507, content_type='application/json', body='{"ok":false,"error":"could not save the arm mode"}')
        else:
            route.continue_()

    api('POST', '/api/arm', 'mode=disarmed&for=0')
    page.goto(URL + '#overview')
    wait_text(page, 'armTitle', 'Disarmed')
    page.route('**/api/arm', refuse)
    before = hub_arm()['mode']
    page.click('#armHome')
    check('a refused arm is shown with the hub\'s reason', notice(page, 'could not save') and 'err' in page.get_attribute('#toast', 'class'),
          page.text_content('#toast'))
    page.wait_for_timeout(500)
    check('and the page still shows the hub as it is', before == 'disarmed' and hub_arm()['mode'] == 'disarmed'
          and 'Disarmed' in page.text_content('#armTitle') and page.is_visible('#armWarn'), panel(page))
    page.unroute('**/api/arm')


def test_a_refused_alarm_switch_goes_back(page, dialogs):
    # The switch that makes node problems raise the alarm: refused, it must show what the hub has, and say why.
    def refuse(route):
        if route.request.method == 'POST':
            route.fulfill(status=507, content_type='application/json', body='{"ok":false,"error":"could not save the setting"}')
        else:
            route.continue_()

    api('POST', '/api/alerts', 'alarm=0')
    page.goto(URL + '#espnow')
    page.wait_for_selector('#espAlarm', state='visible')
    page.route('**/api/alerts', refuse)
    page.click('#espAlarm')
    check('a refused alarm switch says why', notice(page, 'could not save') and 'err' in page.get_attribute('#toast', 'class'), page.text_content('#toast'))
    check('and goes back to what the hub has', not page.is_checked('#espAlarm') and get_json('/api/alerts')['alarm'] is False)
    page.unroute('**/api/alerts')
    page.click('#espAlarm')
    check('accepted, it says so', notice(page, 'now raise the alarm') and page.is_checked('#espAlarm') and get_json('/api/alerts')['alarm'] is True)
    api('POST', '/api/alerts', 'alarm=0')


def test_a_sealed_backup_from_the_page(page):
    # The passphrase at the top of Backup and restore seals the backup, with a key this page works out by PBKDF2; the
    # hub never spends the time. Downloading asks for the passphrase twice.
    page.goto(URL + '#maintenance')
    page.wait_for_selector('#bkPass', state='visible')
    derive = 'async ([p, s, n]) => Array.from(await window.backupKey(p, new TextEncoder().encode(s), n), (v) => v.toString(16).padStart(2, "0")).join("")'
    got = page.evaluate(derive, ['password', 'salt', 4096])
    check("the page's PBKDF2-HMAC-SHA256 gives the known answer", got == 'c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a', got)
    long_pass = 'x' * 70  # longer than a block, so hashed first
    started = time.time()
    got = page.evaluate(derive, [long_pass, 'salty salt', 600000])
    took = time.time() - started
    want = hashlib.pbkdf2_hmac('sha256', long_pass.encode(), b'salty salt', 600000).hex()
    check(f'and the same as Python at the full 600000 rounds, in {took:.1f} s', got == want, (got, want))
    page.fill('#bkPass', 'correct horse battery')
    page.fill('#bkPass2', 'correct horse batterz')
    page.click('#bkSave')
    check('two passphrases that differ are refused on the page', wait_text(page, 'rsMsg', 'differ'), page.text_content('#rsMsg'))
    page.fill('#bkPass2', 'correct horse battery')
    with page.expect_download(timeout=60000) as got:
        page.click('#bkSave')
    path = got.value.path()
    data = open(path, 'rb').read()
    check('the backup downloads sealed', data.startswith(b'sensorcam-backup sealed 2 pbkdf2-sha256 600000 '), data[:60])
    page.set_input_files('#rsFile', path)
    page.fill('#bkPass', 'wrong passphrase')
    page.click('#rsSend')
    answer(page)
    check('restoring it with a wrong passphrase says so', wait_text(page, 'rsMsg', 'passphrase is wrong', timeout=60), page.text_content('#rsMsg'))
    page.fill('#bkPass', 'correct horse battery')
    page.click('#rsSend')
    answer(page)
    check('with the right one, it restores', wait_text(page, 'rsMsg', 'Restored', timeout=60), page.text_content('#rsMsg'))


def open_alert_settings(page):
    """Opens the sensor's Alert settings, where its test alert button is; the page closes them when it redraws."""
    page.wait_for_selector('summary:has-text("Alert settings")')
    if not page.is_visible('button:has-text("Send test alert")'):
        page.click('summary:has-text("Alert settings")')


def end_alert(nvr):
    control('end-alerts')
    wait_until(lambda: nvr.states()[-1:] == ['false'], timeout=5)


def test_alerts(page, dialogs, nvr):
    # Disarmed: a test alert takes the whole path whatever the alarm is set to.
    api('POST', '/api/arm', 'mode=disarmed&for=0')
    check('the test alerts run while the hub is disarmed', hub_arm()['mode'] == 'disarmed')
    page.goto(URL + '#sensors')
    open_alert_settings(page)

    sent = len(nvr.events)
    page.click('button:has-text("Send test alert")')
    words = answer(page, accept=False)
    check('the Sensors page asks before a test alert', 'test alert' in words, words)
    page.wait_for_timeout(500)
    check('a cancelled test alert sends nothing', 'true' not in nvr.states()[sent:], nvr.states()[sent:])

    open_alert_settings(page)
    page.click('button:has-text("Send test alert")')
    answer(page)
    check('the Sensors page says the test alert was sent', notice(page, 'Sent a test alert'), page.text_content('#toast'))
    check('and the NVR gets it', wait_until(lambda: 'true' in nvr.states()[sent:], timeout=5), nvr.states()[sent:])
    newest = event_list()[0]
    check('logged as a test from that sensor', newest['sensor'] == SENSOR and newest['event'] == 'test alert', newest)
    end_alert(nvr)

    sent = len(nvr.events)
    page.goto(URL + '#sensor:' + SENSOR)
    page.wait_for_selector('#snTest')
    page.click('#snTest')
    check("the sensor's own page says the test alert was sent", wait_text(page, 'snMsg', 'Test alert sent'), page.text_content('#snMsg'))
    check('and the NVR gets that one too', wait_until(lambda: 'true' in nvr.states()[sent:], timeout=5), nvr.states()[sent:])
    end_alert(nvr)


def test_clearing_alerts_waiting_for_the_nvr(page, dialogs):
    """The Overview shows alerts kept for an NVR that is away, and clears them, asking first, as tests would otherwise
    be recorded later."""
    api('POST', '/api/nvr', 'ip=192.0.2.8')  # nothing subscribes from there, so the NVR is not listening
    try:
        page.goto(URL + '#overview')
        page.wait_for_selector('#ovInfo')
        check('nothing waiting, no row for it', 'Waiting for the NVR' not in page.text_content('#ovInfo'), page.text_content('#ovInfo'))
        get(f'/sensor?{sid(1)}&age=500')  # a past event, which waits while the NVR is away
        check('the Overview shows the alert waiting', page_wait(page, lambda: 'Waiting for the NVR' in page.text_content('#ovInfo'), timeout=8),
              page.text_content('#ovInfo'))
        page.click('#ovInfo button:has-text("Clear")')
        words = answer(page, accept=False)
        check('it asks before clearing', 'were tests' in words, words)
        check('a cancelled clear keeps it', status()['delayed_waiting'] == 1, status())
        page.click('#ovInfo button:has-text("Clear")')
        answer(page)
        check('the page says it cleared it', notice(page, 'Cleared 1 waiting alert'), page.text_content('#toast'))
        check('and nothing waits', status()['delayed_waiting'] == 0, status())
        check('the row goes', page_wait(page, lambda: 'Waiting for the NVR' not in page.text_content('#ovInfo')), page.text_content('#ovInfo'))
    finally:
        api('POST', '/api/nvr', 'ip=')


def test_the_first_steps(page):
    # The hub here has no notifications set up, so the Overview shows the next step, with what to do and a way there.
    page.goto(URL + '#overview')
    page.evaluate('localStorage.clear()')
    page.reload()
    page.wait_for_selector('#wizard', state='visible')
    check('the Overview shows the next first step', 'Getting started' in page.text_content('#wizTitle') and page.text_content('#wizHelp'),
          page.text_content('#wizard'))
    step = page.text_content('#wizStep')
    page.click('#wizGo')
    page.wait_for_timeout(300)
    check('its button leads to the page for it', page.evaluate('location.hash') not in ('', '#overview') or 'Test' in step, (step, page.url))
    page.goto(URL + '#overview')
    page.wait_for_selector('#wizard', state='visible')
    page.click('#wizLater')
    check('it can be hidden for now', not page.is_visible('#wizard'))
    page.reload()
    page.wait_for_selector('#ovReadyBox', state='visible')
    check('and stays hidden, with the list at the foot of the page', not page.is_visible('#wizard'))
    page.click('#wizBack')
    page.wait_for_selector('#wizard', state='visible')
    check('and comes back when asked', page.is_visible('#wizard'))
    # The test is done on the Overview itself: its Fix in the list opens it, as its link alone would go nowhere there.
    item = page.locator('#ovReady li', has_text='on the NVR').first
    if item.locator('a').count():
        item.locator('a').click()
        opened = page.wait_for_selector('dialog[open]', timeout=5000)
        check("the test's Fix in the list opens the test", opened is not None and
              ('Test everything' in opened.text_content() or 'No sensor yet' in opened.text_content()), opened and opened.text_content()[:80])
        page.keyboard.press('Escape')


def test_notifications_page(page):
    page.goto(URL + '#notify')
    page.wait_for_selector('#hookFormat', state='visible')
    page.select_option('#hookFormat', 'ntfy')
    check('ntfy asks for a topic and an access token', 'topic' in page.text_content('#hookHelp') and page.is_visible('#hookToken'),
          page.text_content('#hookHelp'))
    page.select_option('#hookFormat', 'json')
    check('JSON needs no token', not page.is_visible('#hookToken'))
    page.select_option('#hookFormat', 'gotify')
    page.fill('#hookUrl', 'http://127.0.0.1:9/message')
    page.fill('#hookToken', '')
    page.click('#saveHook')
    check('Gotify without its token is refused, with the reason', wait_text(page, 'hookMsg', 'token'), page.text_content('#hookMsg'))
    page.select_option('#hookFormat', 'ntfy')
    page.fill('#hookUrl', 'http://127.0.0.1:9/alarm')
    page.fill('#hookToken', 'tk_page1')
    page.select_option('#hookWeekDay', '0')
    page.fill('#hookWeekTime', '18:30')
    page.click('#saveHook')
    check('ntfy with a token and a weekly summary is saved', wait_text(page, 'hookMsg', 'Saved'), page.text_content('#hookMsg'))
    saved = get_json('/api/webhook')
    check('as the page said', saved['format'] == 'ntfy' and saved['token'] is True and saved['weekday'] == 0 and saved['weekminute'] == 18 * 60 + 30,
          saved)
    page_wait(page, lambda: 'leave blank' in (page.get_attribute('#hookToken', 'placeholder') or ''))
    check('the page says a token is saved without showing it', page.input_value('#hookToken') == ''
          and 'leave blank' in page.get_attribute('#hookToken', 'placeholder'))
    api('POST', '/api/webhook', 'url=&alerts=1&problems=1&forget=1')


def test_telegram_on_the_page(page):
    """The Telegram card: the token saved and never shown, then Find my chat lists the chat that wrote to the bot, and
    the one chosen is saved with it."""
    from e2e_sensors import PretendTelegram, TOKEN
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    try:
        page.goto(URL + '#notify')
        page.wait_for_selector('#tgToken', state='visible')
        page.fill('#tgToken', 'not-a-token')
        page.click('#saveHook')
        check('a token that is not one is refused, with the reason', wait_text(page, 'hookMsg', 'BotFather'), page.text_content('#hookMsg'))
        page.fill('#tgToken', TOKEN)
        page.click('#saveHook')
        check('a bot token is saved', wait_text(page, 'hookMsg', 'Saved'), page.text_content('#hookMsg'))
        page_wait(page, lambda: 'leave blank' in (page.get_attribute('#tgToken', 'placeholder') or ''))
        check('and not shown again', page.input_value('#tgToken') == '' and TOKEN not in page.content())
        page.click('#tgFind')
        check('Find my chat lists the chat that wrote to the bot, chosen', wait_text(page, 'tgMsg', 'Choose your chat', 15)
              and page.input_value('#tgChat') == '111' and 'Ana (111)' in page.text_content('#tgChat'), page.text_content('#tgMsg'))
        page.click('#saveHook')
        page_wait(page, lambda: get_json('/api/webhook')['telegram']['chat'] == '111')
        saved = get_json('/api/webhook')['telegram']
        check('the chat is saved, and the token with it', saved['chat'] == '111' and saved['token'] is True, saved)
        page.click('#testHook')
        check('a test reaches the chat', bool(wait_until(lambda: tg.sent(), timeout=10)) and tg.sent()[0]['chat_id'] == '111', tg.asked)
        check("and the status says Telegram's last message was sent",
              page_wait(page, lambda: 'sent' in page.text_content('#hookInfo'), timeout=10), page.text_content('#hookInfo'))
    finally:
        control('telegram-port 0')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        tg.close()


def test_cameras_on_the_page(page):
    """The NVR page brings the cameras in from the NVR, then a camera's Test finds its picture and shows it."""
    from e2e_nvr import PretendCamera, PretendNetIpNvr
    cam = PretendCamera('127.0.0.2')
    nvr = PretendNetIpNvr([{'Enable': True, 'Decoder': [{'IPAddress': '127.0.0.2', 'Port': cam.port, 'Protocol': 'ONVIF',
                                                          'UserName': 'admin', 'PassWord': 'campass'}]}])
    api('POST', '/api/nvr', f'ip={LOCAL}')
    try:
        page.goto(URL + '#nvr')
        page.wait_for_selector('#camImport', state='visible')
        page.fill('#camNvrUser', 'admin')
        page.fill('#camNvrPw', 'nvrpass')
        page.click('#camImport')
        check('the cameras come in from the NVR, and the page says how many', wait_text(page, 'camMsg', 'Found 1 cameras', 15),
              page.text_content('#camMsg'))
        check('each listed by the name the NVR gives it', 'Gate (1)' in page.text_content('#camList'), page.text_content('#camList'))
        page.click('#camList button:has-text("Test")')
        check("Test finds the camera's picture", wait_text(page, 'camMsg', 'Picture found', 30), page.text_content('#camMsg'))
        check('and shows it', page_wait(page, lambda: page.is_visible('#camPic')))
    finally:
        api('POST', '/api/nvr', 'ip=')
        nvr.close()
        cam.close()


def test_settings_pages(page):
    """A settings page holds its changes until they are saved or discarded, and asks before they are left behind; a file
    is chosen in a drop zone; the events have coloured labels."""
    page.goto(URL + '#ha')
    page.wait_for_selector('#mqUser', state='visible')
    page.wait_for_timeout(300)
    check('a page with nothing changed has no unsaved bar', not page.is_visible('#unsaved'))
    page.fill('#mqUser', 'someone')
    check('a change shows the unsaved bar', page_wait(page, lambda: page.is_visible('#unsaved')))
    page.evaluate("location.hash = 'overview'")
    words = answer(page, False)
    check('leaving asks first, and Stay keeps the page and the change',
          'not saved' in words and page.is_visible('#view-ha') and page.input_value('#mqUser') == 'someone', words)
    page.click('#unsavedDiscard')
    check('Discard puts back what the hub has', page_wait(page, lambda: page.input_value('#mqUser') == '' and not page.is_visible('#unsaved')),
          page.input_value('#mqUser'))
    page.fill('#mqUser', 'someone')
    page.evaluate("location.hash = 'overview'")
    answer(page, True)
    check('Leave goes on, and forgets the change', page_wait(page, lambda: page.is_visible('#view-overview') and not page.is_visible('#unsaved')))

    page.goto(URL + '#maintenance')
    page.wait_for_selector('#rbTime', state='visible')
    page.wait_for_timeout(300)
    page.fill('#rbTime', '03:15')
    page.click('#unsavedSave')
    check("the bar's Save saves that part", page_wait(page, lambda: get_json('/api/schedule')['minute'] == 3 * 60 + 15), get_json('/api/schedule'))
    check('and the bar goes', page_wait(page, lambda: not page.is_visible('#unsaved')))
    page.set_input_files('#fwFile', files=[{'name': 'firmware.bin', 'mimeType': 'application/octet-stream', 'buffer': b'\xe9' + b'\x01' * 30000}])
    check('a chosen file shows with its size', 'firmware.bin, 29 KB' in page.text_content('#view-maintenance .drop'),
          page.text_content('#view-maintenance .drop'))
    page.click('#fwSend')
    answer(page, True)
    check('the page says why the hub refused unsigned firmware', wait_text(page, 'fwMsg', 'not signed', 20), page.text_content('#fwMsg'))
    check('and hides the progress again', not page.is_visible('#fwProg'))

    # A node that has not said which hardware it runs cannot take settings from the hub, and the page says why.
    page.goto(URL + '#sensors')
    page.wait_for_selector('#tree summary:has-text("Hardware")')
    page.click('#tree summary:has-text("Hardware")')
    check("a node's Hardware says when its firmware is too old to take settings",
          'from before hardware settings' in page.text_content('#tree details:has(summary:has-text("Hardware"))')
          and page.is_disabled('#tree button:has-text("Save hardware")'))
    status = page.text_content('#tree .nodeStatus')
    # Its signal and battery only when it sends them: a sensor that calls a web address has neither.
    check("a node's card says how it is doing: when it was last heard, or that it never was",
          status.startswith(('Heard ', 'Silent, last heard ')) or status == 'Not heard yet', status)

    # A node's own page, from its name on the Sensors page.
    page.click('#tree .nodeName a')
    node = SENSOR.split('/')[0]
    # Its facts once drawn: a slow run can find the table still empty, or still another node's.
    check("a node's name on the Sensors page opens its own page", page.evaluate('location.hash') == '#node:' + node
          and page_wait(page, lambda: node in page.text_content('#ndFacts'), 15), page.evaluate('location.hash'))
    check('which shows each of its sensors', page_wait(page, lambda: page.locator('#ndSensors section').count() >= 1))
    # The first-hour checks' walk test button, on this page and in Getting started, says whether the walk test began.
    page.evaluate('n => walkTest(n)', node)
    check('Start a walk test on it says the walk test began', notice(page, 'The walk test is on', 10), page.text_content('#toast'))
    page.evaluate('walkTest("00-00-00-00-00-00")')
    check('or why the hub refused it', wait_js(page, '() => document.getElementById("toast").className.includes("err")', timeout=10),
          page.text_content('#toast'))
    # Placed, the page shows the signal in large type, or that it waits for the node; stopped, it is gone.
    page.click('#ndPlace')
    check('Place it starts placing the node', wait_text(page, 'ndPlace', 'Stop placing it', 10) and page.is_visible('#ndPlaced'),
          page.text_content('#ndPlace'))
    check('and the page says what it waits for, and how long is left', ' s left.' in page.text_content('#ndPlaced'), page.text_content('#ndPlaced'))
    page.click('#ndPlace')
    check('Stop placing it stops it', wait_text(page, 'ndPlace', 'Place it', 10) and not page.is_visible('#ndPlaced'))
    page.click('#ndFind')
    check('Find this node asks it to blink at its next report', wait_text(page, 'ndFound', 'blinks at its next report', 10),
          page.text_content('#ndFound'))
    page.click('#ndFind')
    check('and the ask can be taken back', wait_text(page, 'ndFind', 'Find this node', 10) and page.text_content('#ndFound') == '',
          page.text_content('#ndFound'))
    page.click('#ndForget')
    page.wait_for_selector('#ask')
    check('Forget this node asks first, saying its alerts stop', 'stop reaching the NVR' in page.text_content('#ask'), page.text_content('#ask'))
    page.click('#askCancel')
    check('and cancelled, the node stays', any(n['mac'] == node for n in get_json('/api/tree')['nodes']) and page.evaluate('location.hash') == '#node:' + node)

    # "Add a node" on the Nodes and pairing page, with the first steps for a new node.
    page.goto(URL + '#espnow')
    page.wait_for_selector('#guideSteps li')
    check('"Add a node" shows its steps', 'Let it pair' in page.text_content('#guideSteps'), page.text_content('#guideSteps'))
    check("and links to the nodes' install page to flash one",
          page.get_attribute('#guideSteps a.btn', 'href') == 'https://sjfaustino.github.io/esp32_sensors2onvif_node/')

    get(f'/sensor?{sid(1)}')  # an alert of its own to see there, whatever ran before
    control('end-alerts')
    page.goto(URL + '#events')
    page.wait_for_selector('#evTable .chip')
    check('alerts are labelled in red', page.locator('#evTable .chip.bad').count() > 0)
    check('times are words, with the date on hover', page.get_attribute('#evTable tr:nth-child(2) td:first-child', 'title') not in (None, ''))


def test_a_nodes_first_hour(page, nvr):
    """A node's page ticks its first hour's checks as the hub sees each done: heard at a good signal, a test alert the NVR
    got, and a walk past it; once all three are, the hub keeps that they were, until asked to check again."""
    node = SENSOR.split('/')[0]
    path = f'/api/file?path={node}/checked.txt'
    check('no first hour checked yet', api('GET', path)[0] == 404)
    # Started over from now, as Check it again does, so the alerts other tests sent on this sensor do not count.
    events = event_list()
    newest = next((e['received'] for e in events if e.get('received')), '')
    count = sum(e.get('received') == newest for e in events)
    check('a fresh first hour to check', api('PUT', path, f'again={newest} {count}\n')[0] == 200)
    control('radio-known')  # a report at a strong signal
    page.goto(URL + '#node:' + node)
    page.wait_for_selector('#ndCheck li')
    check('the node page lists its three checks', page.locator('#ndCheck li').count() == 3, page.text_content('#ndCheck'))
    check('heard at a good signal is ticked', page_wait(page, lambda: page.locator('#ndCheck li.done:has-text("good signal")').count() == 1),
          page.text_content('#ndCheck'))
    if 'reached the NVR' not in ' '.join(page.locator('#ndCheck li.done').all_text_contents()):
        sent = len(nvr.events)
        page.click('#ndCheck button:has-text("Send a test alert")')
        check('its test alert reaches the NVR', wait_until(lambda: 'true' in nvr.states()[sent:], timeout=5), nvr.states()[sent:])
        end_alert(nvr)
        check('and once it is over, the page ticks it', page_wait(page, lambda: page.locator('#ndCheck li.done:has-text("reached the NVR")').count() == 1
              or page.is_visible('#ndCheckNote .chip.ok'), 15), page.text_content('#view-node'))
    control('radio-alert')  # someone walks past
    control('end-alerts')
    check('with a walk past it too, the node is checked', page_wait(page, lambda: page.is_visible('#ndCheckNote .chip.ok'), 40),
          page.text_content('#view-node'))
    check('and the hub keeps that it was', api('GET', path)[1].startswith(b'checked=20'), api('GET', path))
    page.click('#ndCheckNote button:has-text("Check it again")')
    check('checking again starts over, from then on', page_wait(page, lambda: page.locator('#ndCheck li').count() == 3)
          and page.locator('#ndCheck li.done').count() == 1 and api('GET', path)[1].startswith(b'again=20'), api('GET', path))
    page.reload()
    page.wait_for_selector('#ndCheck li')
    check('and still, opened again', page_wait(page, lambda: page.locator('#ndCheck li.done').count() == 1), page.text_content('#ndCheck'))
    api('DELETE', path)


def test_the_timeline(page):
    """The Timeline draws an incident's path on the floor plan: each sensor numbered in the order it fired, an arrow from
    each to the next, Play going through it a step at a time, a sensor not on the plan named under it, and an alert on
    the Events page leading there."""
    second, third, fourth, still = f'{A}/2', f'{A}/3', f'{B}/1', f'{B}/2'
    made = [p for p in (second, third, fourth, still) if api('POST', f'/api/mkdir?path={p}')[0] == 200]
    page.goto(URL + '#overview')
    page.wait_for_selector('#armPanel')
    jpeg = base64.b64decode(page.evaluate("""() => { const c = document.createElement('canvas'); c.width = 400; c.height = 300;
        const g = c.getContext('2d'); g.fillStyle = '#ddd'; g.fillRect(0, 0, 400, 300); return c.toDataURL('image/jpeg', 0.8).split(',')[1]; }"""))
    check('a plan to test with', api('PUT', '/api/file?path=plan.jpg', jpeg)[0] == 200)
    try:
        # the third is not on the plan; the last never fires
        api('PUT', '/api/file?path=plan.json', json.dumps({second: [200, 200], fourth: [800, 700], still: [500, 900]}))
        for n in (2, 3, 4, 2):  # fired in this order, each in a second of its own
            get(f'/sensor?{sid(n)}')
            clear(n)
            time.sleep(1.1)
        page.goto(URL + '#timeline')
        page.wait_for_selector('#tlList tr:nth-child(5)')
        rows = page.eval_on_selector_all('#tlList tr', 'rows => rows.slice(1).map(r => r.cells[2].innerText)')
        last = len(rows)  # the newest incident may begin with what earlier tests fired: these are its last four
        check('the steps are listed in the order they fired', rows[-4:] == [second, third, fourth, second], rows)
        spots = dict(page.eval_on_selector_all('#tlPlan .spot', 'ss => ss.map(s => [s.getAttribute("href").slice(8), s.innerText])'))
        check("each sensor's spot has its steps' numbers", spots.get(second, '').endswith(f'{last - 3} {last}')
              and spots.get(fourth, '').endswith(str(last - 1)), spots)
        check('an arrow from each sensor on the plan to the next', page.locator('#tlPlan .planPath line:not(.halo)').count() == 2,
              page.locator('#tlPlan .planPath line:not(.halo)').count())
        check('a sensor not on the plan is named under it', third in page.text_content('#tlOff'), page.text_content('#tlOff'))
        quiet = page.locator(f'#tlPlan .spot[href="#sensor:{still}"]')
        check('one that did not fire is a small dot, its name only in its title', 'idle' in quiet.get_attribute('class')
              and quiet.inner_text() == '' and quiet.get_attribute('title') == still, (quiet.get_attribute('class'), quiet.inner_text()))
        page.click('#tlPlay')
        check('Play starts from the first step', page_wait(page, lambda: page.text_content('#tlAt').startswith('1 / ')), page.text_content('#tlAt'))
        check('and goes through to the last', page_wait(page, lambda: page.text_content('#tlAt').startswith(f'{last} / {last}'), timeout=last * 2 + 5),
              page.text_content('#tlAt'))
        check('the step shown is marked in the list', page.locator('#tlList tr.now').count() == 1)
        with page.expect_download() as saving:
            page.click('#tlReport')
        saved = saving.value
        report = open(saved.path(), encoding='utf-8').read()
        check('Save report saves a page of its own, named by when it began', saved.suggested_filename.startswith('incident-')
              and saved.suggested_filename.endswith('.html') and report.startswith('<!doctype html>'), saved.suggested_filename)
        check('with the plan inside it, and its arrows', 'src="data:image/jpeg;base64,' in report and report.count('<line') >= 4)
        check('each step, the sensors by node and input', report.count('<tr>') == last + 1 and second in report and third in report,
              report.count('<tr>'))
        check('nothing in it needs the hub: no scripts and no links back', '<script' not in report and 'href=' not in report
              and '/api/' not in report)
        page.goto(URL + '#events')
        page.wait_for_selector('#evTable a[href^="#timeline:"]')
        page.click('#evTable a[href^="#timeline:"]')
        check('an alert on the Events page leads to its path', page_wait(page, lambda: page.locator('#tlList tr.now').count() == 1)
              and page.evaluate('location.hash').startswith('#timeline:'), page.evaluate('location.hash'))
    finally:
        api('DELETE', '/api/file?path=plan.jpg')
        api('DELETE', '/api/file?path=plan.json')
        for p in made:
            api('DELETE', f'/api/file?path={p}')


def test_crowded_spots_stay_readable(page):
    """Two sensors placed almost on one another: the one drawn second shows its short form and moves until it covers
    nothing, its whole name kept in its title."""
    other = f'{A}/2'
    made = api('POST', f'/api/mkdir?path={other}')[0] == 200
    page.goto(URL + '#overview')
    page.wait_for_selector('#armPanel')
    jpeg = base64.b64decode(page.evaluate("""() => { const c = document.createElement('canvas'); c.width = 400; c.height = 300;
        const g = c.getContext('2d'); g.fillStyle = '#ddd'; g.fillRect(0, 0, 400, 300); return c.toDataURL('image/jpeg', 0.8).split(',')[1]; }"""))
    try:
        api('PUT', '/api/file?path=plan.jpg', jpeg)
        api('PUT', '/api/file?path=plan.json', json.dumps({SENSOR: [500, 500], other: [505, 505]}))
        api('POST', f'/api/sensor-settings?path={other}', 'name=Back%20garden%20gate')
        page.goto(URL + '#plan')
        page.wait_for_selector('#planBox .spot >> nth=1')
        page.wait_for_timeout(500)
        boxes = page.eval_on_selector_all('#planBox .spot', '''ss => ss.map(s => { const r = s.getBoundingClientRect();
            return [s.innerText, s.title, r.left, r.top, r.right, r.bottom]; })''')
        a, b = boxes
        apart = a[4] <= b[2] or b[4] <= a[2] or a[5] <= b[3] or b[5] <= a[3]
        check('crowded spots do not cover each other', apart, boxes)
        check('the second shows its short form, its whole name in its title',
              any(x[0] == 'BGG' and x[1] == 'Back garden gate' for x in boxes), boxes)
    finally:
        api('DELETE', '/api/file?path=plan.jpg')
        api('DELETE', '/api/file?path=plan.json')
        if made:
            api('DELETE', f'/api/file?path={other}')


def test_the_look_and_the_nodes_card(page):
    """The Look chosen in the menu is kept on this browser and laid on the page before it is drawn; the Overview lists each
    paired node a line each, with its signal, what it is and how it is."""
    rows = [{'node': '02-00-00-00-7A-11', 'input': 1, 'name': 'Gate', 'paired': True, 'rssi': -60, 'weak': False, 'sensor': 'RCWL-0516',
             'inLongRange': False, 'state': 'clear', 'battery': 80, 'low': False, 'refused': 0},
            {'node': '02-00-00-00-7A-12', 'input': 1, 'name': '', 'paired': True, 'rssi': -84, 'weak': True, 'sensor': 'HC-SR501',
             'inLongRange': True, 'state': 'clear', 'battery': None, 'low': False, 'refused': 0},
            {'node': '02-00-00-00-7A-13', 'input': 1, 'name': 'Shed', 'paired': False, 'rssi': -70, 'weak': False, 'sensor': '',
             'inLongRange': False, 'state': 'never', 'battery': None, 'low': False, 'refused': 0}]

    def espnow(route):
        e = get_json('/api/espnow')
        e['nodes'] = rows
        route.fulfill(status=200, content_type='application/json', body=json.dumps(e))
    page.route('**/api/espnow', espnow)
    try:
        page.goto(URL + '#overview')
        page.wait_for_selector('#ovNodes .ovNode')
        lines = page.eval_on_selector_all('#ovNodes .ovNode', 'ns => ns.map(n => n.innerText.replace(/\s+/g, " ").trim())')
        check('each paired node a line, by its first sensor\'s name, else its address; not one still pairing', len(lines) == 2
              and lines[0].startswith('Gate RCWL-0516 · -60 dBm · 80 %') and lines[0].endswith('Well')
              and lines[1].startswith('02-00-00-00-7A-12 HC-SR501 · -84 dBm · Long Range') and lines[1].endswith('Weak signal'), lines)
        check('with its signal in bars, and each a link to its page', page.locator('#ovNodes .ovNode:first-child .signal i.on').count() == 4
              and page.get_attribute('#ovNodes .ovNode:first-child', 'href') == '#node:02-00-00-00-7A-11')
        check('the page follows the device until a look is chosen', page.evaluate('document.documentElement.dataset.look') is None)
        page.select_option('#lookPick', 'glass')
        check('a look chosen is laid on the page at once', page.evaluate('document.documentElement.dataset.look') == 'glass')
        page.reload()
        page.wait_for_selector('#ovNodes .ovNode')
        check('and kept on this browser', page.evaluate('document.documentElement.dataset.look') == 'glass' and page.input_value('#lookPick') == 'glass')
        page.select_option('#lookPick', '')
        check('Automatic follows the device again', page.evaluate('document.documentElement.dataset.look') is None
              and page.evaluate('localStorage.getItem("look")') is None)
    finally:
        page.unroute('**/api/espnow')
        page.evaluate('localStorage.removeItem("look")')


def test_a_hidden_field_can_be_shown(page):
    """Each password field has an eye at its end: what was typed is hidden until it is pressed, and hidden again after."""
    page.goto(URL)
    page.wait_for_selector('#lookPick')
    missing = page.evaluate('[...document.querySelectorAll("input")].filter(i => i.type == "password" && !i.closest(".pwBox")).length')
    check('every hidden field on the pages has its eye', missing == 0 and page.locator('.pwEye').count() >= 6, (missing, page.locator('.pwEye').count()))
    for where, field in ((URL + 'setup', '#pass'), (URL + '#http', '#webPw')):  # the setup page first: typing on the other marks it changed
        page.goto(where)
        page.wait_for_selector(field)
        page.fill(field, 'typed-secret')
        eye = page.locator(field + ' + .pwEye')
        check(f'{field} is hidden until asked, with an eye to show it', page.get_attribute(field, 'type') == 'password' and eye.count() == 1
              and eye.get_attribute('aria-label') == 'Show what was typed', (page.get_attribute(field, 'type'), eye.count()))
        eye.click()
        check(f'{field}: pressed, it shows what was typed', page.get_attribute(field, 'type') == 'text' and page.input_value(field) == 'typed-secret'
              and eye.get_attribute('aria-label') == 'Hide what was typed')
        eye.click()
        check(f'{field}: pressed again, it is hidden again', page.get_attribute(field, 'type') == 'password')
    page.fill('#webPw', '')


def test_many_sensor_problems_stay_readable(page):
    """Eight silent sensors and one on a low battery: a line for each kind of problem, the sensors by name with their
    node and input in the title, the first five only until "and 3 more" shows the rest."""
    silent = [{'sensor': f'02-00-00-00-7A-0{n}/1', 'name': f'Place {n}', 'problem': 'silent'} for n in range(1, 9)]
    low = [{'sensor': '02-00-00-00-7A-09/1', 'name': '', 'problem': 'low battery'}]

    def overview(route):
        o = get_json('/api/overview')
        o['problems'] = silent[:4] + low + silent[4:]
        route.fulfill(status=200, content_type='application/json', body=json.dumps(o))
    page.route('**/api/overview', overview)
    try:
        page.goto(URL + '#overview')
        page.wait_for_selector('#ovNow .problemList')
        lines = page.eval_on_selector_all('#ovNow .problemList > div', 'ds => ds.map(d => d.innerText)')
        check('a line for each kind of problem', len(lines) == 2 and lines[0].startswith('Silent (')
              and lines[1].startswith('Low battery ('), lines)
        check('the sensors by name, the first five only', 'Place 5' in lines[0] and 'Place 6' not in lines[0]
              and lines[0].endswith('and 3 more') and '02-00' not in lines[0], lines[0])
        check('one without a name by its node and input', '02-00-00-00-7A-09/1' in lines[1], lines[1])
        title = page.get_attribute('#ovNow a[href="#sensor:02-00-00-00-7A-01/1"]', 'title')
        check('its node and input in the title', title == '02-00-00-00-7A-01/1', title)
        page.click('#ovNow .problemList a:text("and 3 more")')
        first = lambda: page.inner_text('#ovNow .problemList > div')
        check('"and 3 more" shows them all', page_wait(page, lambda: 'Place 8' in first() and 'more' not in first()), first())
        page.reload()
        page.wait_for_selector('#ovNow .problemList')
        check('a fresh page starts short again', 'and 3 more' in first(), first())
    finally:
        page.unroute('**/api/overview')


def test_the_floor_plan_by_signal(page):
    """The floor plan can colour each sensor by how well the hub hears its node, with a key to the colours."""
    check('a plan to test with', api('PUT', '/api/file?path=plan.jpg', b'\xff\xd8\xff\xe0' + bytes(200))[0] == 200)
    try:
        check('with the sensor on it', api('PUT', '/api/file?path=plan.json', json.dumps({SENSOR: [500, 500]}))[0] == 200)
        control('radio-known')  # its node heard at -61 dBm
        page.goto(URL + '#plan')
        page.wait_for_selector('#planBox .spot')
        check('the spots show what each sensor is doing at first', 'dBm' not in page.text_content('#planBox .spot'))
        page.select_option('#planShow', 'signal')
        check('by signal, its spot is strong and says how strong',
              page_wait(page, lambda: 'strong' in page.get_attribute('#planBox .spot', 'class') and '-61 dBm' in page.text_content('#planBox .spot')),
              (page.get_attribute('#planBox .spot', 'class'), page.text_content('#planBox .spot')))
        check('with a key to the colours', 'Weak: move the node or the hub' in page.text_content('#planKey'), page.text_content('#planKey'))
    finally:
        api('DELETE', '/api/file?path=plan.jpg')
        api('DELETE', '/api/file?path=plan.json')


def test_the_encoders_worker_may_do_what_it_does(page):
    """Under the page's own policy, a worker made from a blob fetches its WebAssembly from another blob, as the encoder's
    does. The tests' encoder is a stand-in, and a refusal inside a worker reaches neither the page nor its console, so
    this is checked on its own: refused, the live view and every picture fail with "Failed to fetch"."""
    page.goto(URL + '#overview')
    got = page.evaluate("""async () => {
      const data = URL.createObjectURL(new Blob([new Uint8Array([0, 97, 115, 109])], { type: "application/wasm" }));
      const code = "self.onmessage = async (e) => { try { const r = await fetch(e.data); postMessage((await r.arrayBuffer()).byteLength); }"
        + " catch (x) { postMessage(String(x)); } };";
      const w = new Worker(URL.createObjectURL(new Blob([code], { type: "text/javascript" })));
      const answer = await new Promise((ok) => { w.onmessage = (e) => ok(e.data); w.postMessage(data); });
      w.terminate();
      return answer;
    }""")
    check("the encoder's worker may fetch its blob, as the live view needs", got == 4, got)


def test_status_lights(page):
    """Device info sets the status LEDs' pins, from a list that starts with None, and lights each alone as a test."""
    page.goto(URL + '#device')
    page.wait_for_selector('#ledGreen option[value="4"]', state='attached', timeout=10000)
    check('the LEDs start as None, the first choice', page.input_value('#ledGreen') == '-1' and page.input_value('#ledRed') == '-1')
    try:
        page.select_option('#ledGreen', '4')
        page.select_option('#ledRed', '5')
        page.click('#saveLeds')
        check('their pins are saved', page_wait(page, lambda: get_json('/api/leds')['red'] == 5), page.text_content('#ledMsg'))
        page.click('#testGreen')
        check('and the test says what it lights', page_wait(page, lambda: 'green LED' in page.text_content('#ledMsg')), page.text_content('#ledMsg'))
        page.select_option('#ledRgb', '48')
        page.click('#saveLeds')
        check('an RGB LED is saved too', page_wait(page, lambda: get_json('/api/leds')['rgb'] == 48), page.text_content('#ledMsg'))
        page.click('#testRgb')
        check('and its test says its colours', page_wait(page, lambda: 'RGB LED' in page.text_content('#ledMsg')), page.text_content('#ledMsg'))
    finally:
        api('POST', '/api/leds', 'green=-1&red=-1&rgb=-1&lowOn=0')

def test_the_bar_says_why_the_nvr_cannot_hear_the_hub(page):
    """The NVR's address off the Wi-Fi network joined, and a fixed address saved for another network, each told in the
    line at the top; the fixed address not while on the backup, which is the cause and told already."""
    try:
        api('POST', '/api/nvr', 'ip=192.168.8.230')
        control('joined UZO 192.168.1.236 255.255.255.0 Fabrica')
        page.goto(URL + '#overview')
        check('the line at the top names the NVR address and the network joined',
              wait_text(page, 'status', 'its address 192.168.8.230 is not on this Wi-Fi network, UZO', timeout=10), page.text_content('#status'))
        check('and the fixed address saved for another network', wait_text(page, 'status', 'its fixed address is for Fabrica'),
              page.text_content('#status'))
        control('network-backup')
        check('on the backup, which is said, the fixed address is not said again',
              page_wait(page, lambda: 'backup Wi-Fi' in page.text_content('#status') and 'fixed address' not in page.text_content('#status'), timeout=10),
              page.text_content('#status'))
    finally:
        control('network-main')
        control('joined')
        api('POST', '/api/nvr', 'ip=')


def test_the_history_is_shown_by_time(page):
    """The hub's events from before its clock was set are written once it is, after those logged meanwhile: the page
    shows the history newest first by time, whatever order it was written in, and leaves one without a time where it is."""
    base = next(e for e in get_json('/api/events') if e['sensor'] == 'hub')  # a real one, with every field the page reads
    written = [  # as the history holds them, the last written first
        dict(base, received='2026-12-01T12:00:05Z', detail='early-written-last'),
        dict(base, received='2026-12-01T12:00:30Z', detail='logged-meanwhile'),
        dict(base, received=None, detail='no-time'),
        dict(base, received='2026-12-01T11:00:00Z', detail='before-the-start'),
    ]
    page.route('**/api/events', lambda route: route.fulfill(status=200, content_type='application/json', body=json.dumps(written)))
    try:
        page.goto(URL + '#events')
        page.wait_for_selector('#evTable tr:nth-child(4)')
        text = page.text_content('#evTable')
        order = sorted(['early-written-last', 'logged-meanwhile', 'no-time', 'before-the-start'], key=text.find)
        check('newest first by time, the one without a time where it was', order == ['logged-meanwhile', 'early-written-last', 'no-time', 'before-the-start'], order)
    finally:
        page.unroute('**/api/events')


def test_the_hubs_label(page):
    """Device info prints a label for the hub, with its page's address, its setup network, its pairing fingerprint and
    its serial number, and the printed page holds the label alone."""
    page.goto(URL + '#device')
    page.wait_for_selector('#labelPrint', state='visible')
    check("Device info draws the week of the hub's health, three charts with the hour under way",
          page_wait(page, lambda: page.locator('#devHistory figure.healthChart').count() == 3
                    and page.locator('#devHistory figure.healthChart').first.locator('rect').count() >= 1),
          page.inner_html('#devHistory')[:300])
    # A function, as one, so not called by itself. It notes what the sheet would hold, laid out for print, as the
    # browser's print does, and then says the printing is over.
    page.evaluate('''() => {
      window.printed = 0;
      window.print = () => {
        window.printed++;
        const label = document.getElementById("hubLabel");
        window.sheet = {
          height: label.getBoundingClientRect().height,
          others: [...document.body.children].filter((e) => e != label && getComputedStyle(e).display != "none").map((e) => e.id || e.tagName),
          text: document.body.innerText,
        };
        dispatchEvent(new Event("afterprint"));
      };
    }''')
    page.emulate_media(media='print')
    try:
        page.click('#labelPrint')
        check('the label is printed', page_wait(page, lambda: page.evaluate('window.printed') == 1), page.text_content('#toast'))
    finally:
        page.emulate_media(media='screen')
    sheet = page.evaluate('window.sheet')
    # Not hidden but laid out, as before, which ran the label onto a second sheet: nothing else takes room at all.
    check('alone, on one sheet: nothing else on the page takes room', not sheet['others'] and 0 < sheet['height'] < 900
          and 'Device info' not in sheet['text'] and 'Fingerprint' in sheet['text'],
          {'others': sheet['others'], 'height': sheet['height'], 'text': sheet['text'][:120]})
    check('and back in its place afterwards', page.evaluate("document.getElementById('hubLabel').closest('section') !== null"))
    label = page.text_content('#hubLabel')
    info = get_json('/api/info')
    check('with where the page is, the setup network and the serial number',
          f"http://{info['ip']}" in label and info['setupName'] in label and info['serial'] in label, label)
    check('and the fingerprint nodes are paired against', get_json('/api/pairing')['hub'] in label, label)
    check('with a QR code of the page\'s address', page.locator('#lbQr svg.qr path').count() == 1)
    # The QR codes, checked module by module against segno for each of their eight masks, and for the mask chosen.
    import segno
    import segno.encoder as enc
    standard = enc.write_padding_bits  # segno pads a whole zero byte where the data already ends on a byte; the standard
    enc.write_padding_bits = lambda buff, version, length: buff.extend([0] * ((8 - length % 8) % 8))  # pads only to it
    try:
        for text in [f"http://{info['ip']}:18080/", 'http://192.168.1.10/', 'http://esp-alarmhub.local/', 'x' * 100, 'ç€']:
            mine = page.evaluate('([t]) => [qrCode.matrix(t), [0, 1, 2, 3, 4, 5, 6, 7].map((k) => qrCode.matrix(t, k))]', [text])
            ref = segno.make(text, error='m', mode='byte', micro=False, boost_error=False)
            same = all(mine[1][k] == [[bool(v) for v in row] for row in segno.make(text, error='m', mode='byte', mask=k, micro=False,
                                                                                    boost_error=False).matrix] for k in range(8))
            check(f'the QR code of {text[:24]!r} is the one segno makes, on every mask and the one chosen',
                  same and mine[0] == [[bool(v) for v in row] for row in ref.matrix], text)
    finally:
        enc.write_padding_bits = standard


def test_a_newer_release_is_offered(page):
    """The Maintenance page says when a newer release is out, as GitHub lists it, and links the file for this hub's
    board; a release no newer, or the internet out of reach, says nothing."""
    files = 'https://github.com/sjfaustino/esp32_sensors2onvif/releases/download/v0.9.0/'
    release = {'tag_name': 'v0.9.0', 'html_url': 'https://github.com/sjfaustino/esp32_sensors2onvif/releases/tag/v0.9.0',
               'assets': [{'name': f'sensors2onvif-v0.9.0-{b}.bin', 'browser_download_url': f'{files}{b}.bin'}
                          for b in ('esp32s3',)]}
    asked = []

    def answer(route):
        asked.append(route.request.url)
        route.fulfill(status=200, content_type='application/json', body=json.dumps(release), headers={'Access-Control-Allow-Origin': '*'})
    page.route('https://api.github.com/**', answer)
    page.goto(URL + '#maintenance')
    page.wait_for_selector('#fwNew', state='visible', timeout=10000)
    text = page.text_content('#fwNew')
    check('a newer release is offered, saying what the hub runs, as its release and build', 'v0.9.0' in text
          and 'this hub runs v0.6.0 build 3.' in text and 'gabcdef0' not in text, text)
    link = page.get_attribute('#fwNew a[href$=".bin"]', 'href')
    check("with the file for this hub's board", link == files + 'esp32s3.bin', link)
    page.reload()
    page.wait_for_selector('#fwNew', state='visible', timeout=10000)
    check('and GitHub is asked once a day, not on each visit', len(asked) == 1, asked)
    page.evaluate("localStorage.removeItem('release')")
    release['html_url'] = 'javascript:alert(1)'  # a link that is not GitHub's is left out
    release['assets'][0]['browser_download_url'] = 'javascript:alert(2)'
    page.reload()
    page.wait_for_selector('#fwNew', state='visible', timeout=10000)
    links = page.eval_on_selector_all('#fwNew a', 'as => as.map(a => a.getAttribute("href"))')
    check('a link that is not to GitHub is left out', not any('javascript' in (h or '') for h in links), links)
    page.evaluate("localStorage.removeItem('release')")
    release['tag_name'] = 'v0.6.0'
    page.reload()
    page.wait_for_timeout(1500)
    check('a release no newer than the hub is not offered', not page.is_visible('#fwNew'))
    page.evaluate("localStorage.removeItem('release')")

def test_quiet_when_hidden(browser):
    """A page left open in a tab that is not shown asks the hub nothing, and asks again once it is shown; and the
    Overview asks for no more than its summary between changes."""
    page = browser.new_context(http_credentials={'username': 'admin', 'password': PASSWORD}).new_page()
    try:
        asked = []
        page.on('request', lambda r: asked.append(r.url))
        page.goto(URL + '#overview')
        page.wait_for_selector('#armPanel')
        page.wait_for_timeout(1500)
        asked.clear()
        page.wait_for_timeout(7000)
        check('between changes the Overview asks only for its summary', asked and all('/api/overview' in u for u in asked), asked)
        page.evaluate("Object.defineProperty(document, 'hidden', {get: () => true, configurable: true});"
                      "document.dispatchEvent(new Event('visibilitychange'))")
        asked.clear()
        page.wait_for_timeout(7000)
        check('a hidden tab asks the hub nothing', not asked, asked)
        page.evaluate("Object.defineProperty(document, 'hidden', {get: () => false, configurable: true});"
                      "document.dispatchEvent(new Event('visibilitychange'))")
        page.wait_for_timeout(500)
        check('shown again, it asks at once', any('/api/overview' in u for u in asked), asked)
    finally:
        page.context.close()


AXE_URL ='https://cdnjs.cloudflare.com/ajax/libs/axe-core/4.10.2/axe.min.js'
AXE_SHA256 = 'b511cd9dec01c76f4b2ad1723b66b6db37d4c2eb4ed199076e1829d9ee7b75e3'


def axe_source():
    """axe-core, the accessibility checker, downloaded once into .pio and checked against its known hash."""
    import urllib.request
    path = os.path.join(ROOT, '.pio', 'axe-core-4.10.2.min.js')
    if not os.path.exists(path):
        data = urllib.request.urlopen(AXE_URL, timeout=60).read()
        if hashlib.sha256(data).hexdigest() != AXE_SHA256:
            raise RuntimeError('axe-core did not match its hash')
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as f:
            f.write(data)
    with open(path, encoding='utf-8') as f:
        return f.read()


def test_accessibility(browser, dark=False):
    """Every page, light and dark, without what axe-core counts as a serious or critical fault: missing labels and
    names, too little contrast, broken landmarks, controls that cannot be reached."""
    source = axe_source()
    page = browser.new_context(http_credentials={'username': 'admin', 'password': PASSWORD}, bypass_csp=True,  # axe goes in inline
                               color_scheme='dark' if dark else 'light').new_page()
    try:
        page.goto(URL + '#overview')
        page.wait_for_selector('#view-overview', state='visible')
        page.add_script_tag(content=source)
        views = page.eval_on_selector_all('.item', 'items => items.map(i => i.dataset.view)')
        for view in views:
            page.evaluate(f"location.hash = '{view}'")
            page.wait_for_timeout(900)  # the page fills its tables from the hub
            faults = page.evaluate("""async () => {
                const r = await axe.run(document, { iframes: false, resultTypes: ['violations'] });
                return r.violations.filter(v => v.impact == 'serious' || v.impact == 'critical')
                    .map(v => v.id + ': ' + v.nodes.slice(0, 3).map(n => n.target.join(' ')).join(', '));
            }""")
            check(f"{view}{' (dark)' if dark else ''}: no serious accessibility faults", not faults, faults)
    finally:
        page.context.close()


def test_a_sensor_camera(page):
    page.goto(URL + '#sensors')
    open_alert_settings(page)
    box = page.locator('input[placeholder^="such as Camera"]').first
    box.fill('Camera 2')
    page.locator('button:has-text("Save alert settings")').first.click()
    entry = poll(lambda: get_json('/api/tree'), lambda t: any(n.get('camera') == 'Camera 2' for s in t['nodes'] for n in s['sensors']))
    check('a camera saved on the Sensors page is kept', any(n.get('camera') == 'Camera 2' for s in entry['nodes'] for n in s['sensors']))
    api('POST', f'/api/sensor-settings?path={SENSOR}', '')


def test_sensor_pictures(page):
    # Each picture by what it is shown for, not by its file name, and a question in the page before anything is deleted.
    page.goto(URL + '#sensors')
    page.wait_for_selector('.slots')
    grid = page.text_content('.slots')
    check('the pictures are named by what they show', all(w in grid for w in ('Seen', 'Coming closer', 'Going away', 'Left to right',
                                                                             'Right to left', 'Shown for a past event')), grid)
    check('the file names are hidden', not page.is_visible('.slots .fname'))
    page.check('#showNames')
    check('until asked for', page.is_visible('.slots .fname') and 'approaching-delayed.h264' in page.text_content('.slots'))
    page.uncheck('#showNames')
    check('a sensor with no pictures shows the built-in ones', 'Built-in' in grid and 'Same as Seen' not in grid, grid)
    page.click('.slots .slot button')
    words = answer(page, accept=False)
    check("a picture's Change button offers what can be done to it", 'Live alert: seen' in words and 'Upload a .h264 file' in words, words)
    page.click('.sensor button.del')
    try:
        page.wait_for_selector('dialog#ask[open]', timeout=5000)
        red = page.get_attribute('#askOk', 'class')
    except Exception:
        red = ''
    words = answer(page, accept=False)
    check('deleting a sensor asks first, with a red button', 'Delete the sensor' in words and 'danger' in red, (words, red))
    page.wait_for_timeout(300)
    check('and a cancelled delete keeps it', any(n['input'] == 1 for s in get_json('/api/tree')['nodes'] for n in s['sensors'] if s['mac'] == A))
    # The node's button there is named and asks as on the node's own page.
    page.click('button.del:has-text("Forget this node")')
    page.wait_for_selector('dialog#ask[open]', timeout=5000)
    words = answer(page, accept=False)
    check("the Sensors page's Forget this node asks as the node's page does", 'Forget ' in words and 'Forget it' in words, words)
    page.wait_for_timeout(300)
    check('and a cancelled forget keeps the node', any(s['mac'] == A for s in get_json('/api/tree')['nodes']))


def test_every_page_opens(browser):
    # Each page in the menu, opened in turn, with no script error and something shown: each has its own script, and a
    # page none of the other tests opens would otherwise fail unseen.
    page = browser.new_context(http_credentials={'username': 'admin', 'password': PASSWORD}).new_page()
    errors = []
    page.on('pageerror', lambda e: errors.append(str(e)))
    page.goto(URL + '#overview')
    views = page.eval_on_selector_all('.item', 'items => items.map(i => i.dataset.view)')
    empty = []
    for view in views:
        page.goto(URL + '#' + view)
        page.wait_for_timeout(700)  # each loads what it shows from the hub
        shown = page.eval_on_selector(f'#view-{view}', 'v => !v.hidden && v.innerText.trim().length')
        if not shown:
            empty.append(view)
    check(f'all {len(views)} pages open, each showing something', len(views) >= 18 and not empty, (views, empty))
    check('with no script error on any', not errors, errors)
    page.close()


def test_telegram_commands_choice(page):
    """Telegram's commands are chosen on its card; disarming by them only once commands are on."""
    page.goto(URL + '#notify')
    page.wait_for_selector('#tgCmd')
    check('commands are off at first, and the disarm choice hidden', not page.is_checked('#tgCmd') and not page.is_visible('#tgDis'))
    page.check('#tgCmd')
    check('choosing commands offers disarming by them', page.is_visible('#tgDis') and not page.is_checked('#tgDis'))
    page.uncheck('#tgCmd')
    check('and hides it again', not page.is_visible('#tgDis'))


def test_the_outside_check_card(page):
    """Notifications' Outside check: its address saved and never shown again, how often kept, and the last call said."""
    page.goto(URL + '#notify')
    page.wait_for_selector('#chkUrl')
    try:
        page.fill('#chkUrl', 'http://127.0.0.1:9/ping/abc')  # nothing listens there
        page.select_option('#chkEvery', '10')
        page.click('#saveCheck')
        check('the outside check is saved from its card', wait_text(page, 'chkMsg', 'Saved'), page.text_content('#chkMsg'))
        check('its address is not shown again, only that one is saved', page_wait(page, lambda: page.input_value('#chkUrl') == ''
              and 'saved' in page.get_attribute('#chkUrl', 'placeholder')), page.get_attribute('#chkUrl', 'placeholder'))
        check('how often is kept', page.input_value('#chkEvery') == '10')
        check('and the card says how its last call went', wait_text(page, 'chkInfo', 'could not reach the service', 15),
              page.text_content('#chkInfo'))
    finally:
        api('POST', '/api/checkin', 'forget=1&every=5')


def test_the_weather_card(page):
    """The Nodes page's Weather card: the hub's place saved, spaces taken out, a place that is not one refused, and the
    last reading said; the PC build has no weather to read, so it says it could not reach the service."""
    page.goto(URL + '#espnow')
    page.wait_for_selector('#wxPlace')
    try:
        page.fill('#wxPlace', '91, 0')
        page.click('#savePlace')
        check('a place that is not one is refused', wait_text(page, 'wxMsg', 'latitude'), page.text_content('#wxMsg'))
        page.fill('#wxPlace', '37.0194, -7.9304')
        page.click('#savePlace')
        check('the place is saved from its card', wait_text(page, 'wxMsg', 'Saved'), page.text_content('#wxMsg'))
        check('as the two numbers', page_wait(page, lambda: page.input_value('#wxPlace') == '37.0194,-7.9304'), page.input_value('#wxPlace'))
        check('and the card says how reading the weather went', wait_text(page, 'wxInfo', 'could not reach the service', 15),
              page.text_content('#wxInfo'))
    finally:
        api('POST', '/api/weather', 'place=&forget=1')


def test_the_wifi_page_asks_as_the_setup_page_does(page):
    """The Wi-Fi page asks what the setup page asks, in the pages' own look: the networks the hub sees, which to join,
    and as the main network or the backup."""
    page.goto(URL + '#wifi')
    check('the Wi-Fi page lists the networks the hub sees', page_wait(page, lambda: page.locator('#wfList option').count() > 0),
          page.text_content('#view-wifi'))
    check('in a card, not a frame', page.locator('#view-wifi section.card h2').count() == 1 and page.locator('#view-wifi iframe').count() == 0)
    check('and says which networks are saved', page.text_content('#wfState') not in ('', 'Looking for networks...'), page.text_content('#wfState'))
    page.fill('#wfName', 'want-backup')  # the PC build takes this one, as a backup only
    page.click('#wfSave')
    check('the main network or the backup is chosen there, and a refusal said',
          page_wait(page, lambda: 'could not save' in page.text_content('#wfMsg')), page.text_content('#wfMsg'))
    page.select_option('#wfRole', 'backup')
    page.click('#wfSave')
    check('a backup network is saved from it', page_wait(page, lambda: 'Saved as the backup network' in page.text_content('#wfMsg')),
          page.text_content('#wfMsg'))


def test_dark_and_narrow(browser):
    page = browser.new_context(http_credentials={'username': 'admin', 'password': PASSWORD}, color_scheme='dark',
                               viewport={'width': 390, 'height': 800}).new_page()
    page.goto(URL + '#espnow')
    page.wait_for_selector('#view-espnow table', state='visible')
    page.wait_for_timeout(500)
    background = page.evaluate('getComputedStyle(document.body).backgroundColor')
    check('a device set to dark gets the dark pages', background == 'rgb(22, 25, 29)', background)
    wide = page.evaluate('document.documentElement.scrollWidth')
    check('on a phone the page is no wider than the screen, its tables scrolling inside it', wide <= 390, wide)
    page.close()


def test_the_pages_in_portuguese(browser):
    """A browser that prefers Portuguese gets every page in it, with no English left in what the pages show, and the
    switch in the menu changes the language for that device."""
    context = browser.new_context(locale='pt-PT', http_credentials={'username': 'admin', 'password': PASSWORD})
    page = context.new_page()
    errors = []
    page.on('pageerror', lambda e: errors.append(str(e)))
    english = re.compile(r'\b(the|and|is|are|of|to|with|this|its|from|your|has|been)\b')
    try:
        page.goto(URL + '#overview')
        page.wait_for_selector('#armPanel')
        check('a browser preferring Portuguese gets the pages in Portuguese',
              page.evaluate('document.documentElement.lang') == 'pt-PT' and 'Resumo' in page.text_content('#menu'),
              page.evaluate('document.documentElement.lang'))
        node = SENSOR.split('/')[0]
        left = []
        for view in ['overview', 'events', 'timeline', 'walk', 'plan', 'sensors', 'espnow', 'notify', 'ha', 'network', 'onvif', 'http',
                     'rtsp', 'nvr', 'maintenance', 'time', 'device', 'node:' + node, 'sensor:' + SENSOR]:
            page.evaluate(f"location.hash = '{view}'")
            page.wait_for_timeout(1200)
            text = page.evaluate("""() => [document.querySelector('header'), document.getElementById('status'),
                ...[...document.querySelectorAll('.view')].filter((v) => !v.hidden)].map((e) => e.innerText).join('\\n')""")
            # Two English words in a line, outside a row only the PC build has, is a phrase left in English.
            left += [f'{view}: {line}' for line in text.split('\n')
                     if len(set(english.findall(line))) >= 2 and not line.startswith('Picture storage')]
        check('with no English left on any page', not left, left[:10])
        check('and no script errors', not errors, errors)
        page.select_option('#langPick', 'en')  # the page loads again, in English
        page.wait_for_load_state()
        check('the switch in the menu puts them back in English, for this device',
              page_wait(page, lambda: 'Overview' in page.text_content('#menu')), page.text_content('#menu')[:80])
    finally:
        context.close()


# A 1x1 GIF: the file a test chooses, whose frames the pretend encoder below makes up.
TINY_GIF = base64.b64decode('R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7')
# The encoder stood in for, as it is a 30 MB download and the tests do not depend on the internet: it notes how many
# frames it was asked for, and gives three, of three colours; each "encoded" one is a tiny picture of SPS, PPS and IDR.
PRETEND_ENCODER = """() => {
  window.asked = [];
  window.sourceFrames = async (file, most) => {
    asked.push(most);
    const c = new OffscreenCanvas(64, 36), g = c.getContext("2d"), out = [];
    for (const colour of ["#c00", "#0a0", "#c80"].slice(0, most)) {
      g.fillStyle = colour;
      g.fillRect(0, 0, 64, 36);
      out.push(new Uint8Array(await (await c.convertToBlob({ type: "image/png" })).arrayBuffer()));
    }
    return out;
  };
  window.encodeCanvas = async () => ({ pic: new Uint8Array([0, 0, 0, 1, 0x67, 1, 0, 0, 0, 1, 0x68, 2, 0, 0, 0, 1, 0x65, 0x88]), step: 0 });
  window.decoded = async () => "data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7";
}"""


def moving_image_note(page):
    """Chooses a GIF for the hub's clear picture, encodes it with the pretend encoder, and gives the dialog's two notes:
    the one on choosing, and the one after encoding."""
    page.goto(URL + '#sensors')
    check('the page gets there', wait_js(page, '() => typeof imageDialog == "function"'))
    page.evaluate(PRETEND_ENCODER)
    page.evaluate("imageDialog('clear.h264')")
    page.set_input_files('dialog input[type=file]', files=[{'name': 'moving.gif', 'mimeType': 'image/gif', 'buffer': TINY_GIF}])
    check('the page gets there', wait_js(page, "() => /then encode/.test(document.querySelector('dialog').innerText)"))
    chosen = page.locator('dialog').inner_text()
    page.click('dialog button:has-text("Encode and preview")')
    check('the page gets there', wait_js(page, "() => /full quality/.test(document.querySelector('dialog').innerText)"))
    encoded = page.locator('dialog').inner_text()
    page.click('dialog button:has-text("Close")')
    return chosen, encoded


def test_a_moving_image_on_each_kind_of_hub(browser, storage):
    """A hub with PSRAM is asked for its 20 frames and keeps them all; one that holds a single frame says, once the frames
    are taken out, that it keeps the first, and never offers "up to 1 frames"."""
    tab = Tab(browser)
    try:
        chosen, encoded = moving_image_note(tab.page)
        check('a hub of moving pictures says how many frames it keeps', 'up to 20 frames' in chosen, chosen)
        check('and asks the encoder for that many', tab.page.evaluate('asked') == [20], tab.page.evaluate('asked'))
        check('and keeps every frame', '3 frames, shown 2 a second' in encoded and 'still pictures only' not in encoded, encoded)
    finally:
        tab.close()
    common.HUB.kill()
    common.HUB.wait()
    try:
        start_hub(storage, PASSWORD, env={'S2O_STILL_PICTURES': '1'})
        common.HUB.stdout.readline()
        tab = Tab(browser)
        try:
            chosen, encoded = moving_image_note(tab.page)
            check('a hub of still pictures offers no count of frames', 'frames' not in chosen, chosen)
            check('it asks for two, to tell a moving image from a still one', tab.page.evaluate('asked') == [2], tab.page.evaluate('asked'))
            check('and says it keeps the first frame', 'This hub holds still pictures only, so it keeps the first frame.' in encoded
                  and '3 frames' not in encoded, encoded)
        finally:
            tab.close()
    finally:
        common.HUB.kill()
        common.HUB.wait()
        start_hub(storage, PASSWORD)
        common.HUB.stdout.readline()


def test_a_hub_that_stops_answering_is_not_shown_as_all_good(page):
    """A page left open, as on a tablet by the door, must not go on saying all is well once the hub stops answering:
    the bar says how long it has not answered, on the Overview and on any other page."""
    for view in ('overview', 'device'):
        page.unroute('**/api/overview')
        page.goto(URL + '#' + view)
        check(f'on {view}, the bar first shows how things stand',
              page_wait(page, lambda: not page.locator('#status').is_hidden() and 'not answered' not in page.text_content('#status')))
        page.route('**/api/overview', lambda route: route.abort())
        page.evaluate('() => { const real = Date.now; Date.now = () => real() + 20000; }')  # as if 20 s have gone by
        page.evaluate("document.dispatchEvent(new Event('visibilitychange'))")  # asked again at once, as when the tab shows
        check(f'on {view}, once the hub has not answered for a while, the bar says so',
              page_wait(page, lambda: 'has not answered since' in page.text_content('#status')
                        and 'bad' in page.get_attribute('#status', 'class')), page.text_content('#status'))
    page.unroute('**/api/overview')


def test_a_test_alert_asks_whether_the_nvr_recorded_it(page):
    """The hub sees the NVR listen, not record: Test everything ends by asking whether the recording is there, and keeps
    a yes, which the Overview's steps then count. The NVR page shows what to set on the NVR, with this hub's values."""
    page.goto(URL + '#overview')
    page.click('#testAll')
    page.wait_for_selector('dialog.guide button:has-text("Start")')
    page.click('dialog.guide button:has-text("Start")')
    page.wait_for_selector('dialog.guide button:has-text("Yes, it recorded")', timeout=40000)  # after the delivery check
    check('the test ends by asking whether the NVR recorded it',
          'is there a recording at' in page.text_content('dialog.guide'), page.text_content('dialog.guide')[-300:])
    page.click('dialog.guide button:has-text("Yes, it recorded")')
    check('a yes is kept, and the step says so', page_wait(page, lambda: 'found at' in page.text_content('dialog.guide')))
    ready = get_json('/api/overview')['ready']
    check('and the hub keeps when', ready.get('recordedAgo_s') is not None and ready['recordedAgo_s'] < 60, ready)
    page.click('dialog.guide button:has-text("Close")')
    page.goto(URL + '#nvr')
    port = str(get_json('/api/info')['onvifPort'])
    check("the NVR page lists what to set on the NVR, with the hub's port",
          page_wait(page, lambda: port in (page.text_content('#nvrSetup') or '') and 'motion' in page.text_content('#nvrSetup')),
          page.text_content('#nvrSetup'))


def test_the_production_list_keeps_what_only_a_person_can_check(page):
    """The NVR's video-loss alarm, which the hub cannot see: ticked on the Overview, kept on the hub, and never counted
    as a step left, so it does not nag while the hub is still being set up."""
    page.goto(URL + '#overview')
    page.wait_for_selector('#ovProd li')
    steps = page.text_content('#status')
    check('the NVR video-loss alarm is listed for production, not ticked', '✗' in page.text_content('#ovProd'), page.text_content('#ovProd'))
    page.click('#ovProd button:has-text("It is set")')
    check('ticking it is kept on the hub', page_wait(page, lambda: get_json('/api/overview')['ready']['videoLoss'] is True))
    check('and shows ticked', page_wait(page, lambda: '✓' in page.text_content('#ovProd')))
    import re
    left = lambda text: (re.search(r'(\d+) setup steps? left', text or '') or [None, '0'])[1]
    check('it never counts as a step left', left(page.text_content('#status')) == left(steps), (steps, page.text_content('#status')))
    page.click('#ovProd button:has-text("Not set any more")')
    check('and can be taken back', page_wait(page, lambda: get_json('/api/overview')['ready']['videoLoss'] is False))


def test_the_bar_says_when_the_hub_is_on_its_backup_network(page):
    """The NVR is usually on the main network: while the hub is on its backup, the bar on every page says so."""
    real = get_json('/api/overview')
    real['network'] = {'backup': True, 'name': 'Fabrica', 'for_s': 600}
    page.route('**/api/overview', lambda route: route.fulfill(status=200, content_type='application/json', body=json.dumps(real)))
    try:
        page.goto(URL + '#device')
        check('the bar says the hub is on its backup network, and which',
              page_wait(page, lambda: 'backup Wi-Fi network, Fabrica' in (page.text_content('#status') or '')
                        and 'attention' in page.get_attribute('#status', 'class')), page.text_content('#status'))
    finally:
        page.unroute('**/api/overview')


def test_a_moving_picture_plays_when_shown(page):
    """Show it on a moving picture plays its frames, 2 a second, as the hub does, not just the first. The stored picture
    is the hub's own shape: one SPS, then each frame's PPS and IDR; each frame goes to the decoder as a picture of its own."""
    stored = bytes([0, 0, 0, 1, 0x67, 1])
    for i in range(3):
        stored += bytes([0, 0, 0, 1, 0x68, 2 + i, 0, 0, 0, 1, 0x65, 0x88, 1 + i])  # not ending in 0, which would be padding
    page.route('**/api/file?path=moving-test.h264', lambda route: route.fulfill(status=200, body=stored))
    page.goto(URL + '#sensors')
    check('the page gets there', wait_js(page, '() => typeof showPicture == "function"'))
    page.evaluate("""() => {
      window.sent = [];
      window.decoded = async (d) => {
        sent.push(Array.from(d));
        return "data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7#" + sent.length;
      };
    }""")
    page.evaluate("showPicture('moving-test.h264', 'Moving')")
    check('the page gets there', wait_js(page, "() => document.querySelector('dialog img.pictureShown:not([hidden])')"))
    sent = page.evaluate('sent')
    check('each frame is decoded on its own, with the SPS', len(sent) == 3 and all(s[:6] == [0, 0, 0, 1, 0x67, 1] and s[-1] == 1 + i for i, s in enumerate(sent)), sent)
    shown = set()
    for _ in range(30):
        shown.add(page.evaluate("document.querySelector('dialog img.pictureShown').src.split('#')[1]"))
        if len(shown) == 3:
            break
        page.wait_for_timeout(100)
    check('and they play in turn', shown == {'1', '2', '3'}, shown)
    page.click('dialog button:has-text("Close")')
    # A picture's thumbnail opens it just as Show it does.
    page.evaluate("document.body.append(opens(el('span', { className: 'thumb' }), 'moving-test.h264', 'Moving'))")
    page.click('button.thumbOpen[aria-label="Show Moving"]')
    check('a thumbnail opens its picture', page_wait(page, lambda: page.evaluate(
        "!!document.querySelector('dialog img.pictureShown:not([hidden])')")))
    page.click('dialog button:has-text("Close")')


def own_hub(test):
    """The test, on a hub of its own with fresh storage and no password, as a hub flashed from a release starts; the
    hub the other tests use is started again afterwards, as it was."""
    def run(browser, storage):
        common.HUB.kill()
        common.HUB.wait()
        try:
            with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as own:
                start_hub(own, '')  # said as empty: with none said, the PC build takes the one compiled in
                try:
                    test(browser)
                finally:
                    common.HUB.kill()
                    common.HUB.wait()
        finally:
            start_hub(storage, PASSWORD)
            common.HUB.stdout.readline()
    return run


@own_hub
def test_a_hub_without_a_password_asks_for_one(browser):
    # A hub can start with no password, from secrets.h or an older firmware that let it be turned off. Every page then
    # asks for one, and the page will not take two that differ or one that is too short.
    check('a hub without a password starts', common.HUB.stdout.readline().strip() == 'ready')
    page = browser.new_page()
    dialogs = Dialogs(page)
    page.goto(URL + '#overview')
    page.wait_for_selector('#needPw', state='visible')
    check('every page asks for a password', page.is_visible('#openWarn'))
    page.fill('#needPw', 'a-good-password')
    page.fill('#needPw2', 'another-password')
    page.click('#saveNeedPw')
    check('two passwords that differ are refused on the page', wait_text(page, 'needPwMsg', 'differ'), page.text_content('#needPwMsg'))
    page.fill('#needPw', 'short')
    page.fill('#needPw2', 'short')
    page.click('#saveNeedPw')
    check('a short one is refused, with the reason', wait_text(page, 'needPwMsg', '8 to 63 characters'), page.text_content('#needPwMsg'))
    page.goto(URL + '#http')
    check('and the HTTP page has no way to turn the password off', page.query_selector('#protect') is None)
    page.goto(URL + '#overview')
    page.wait_for_selector('#needPw', state='visible')
    page.fill('#needPw', 'a-good-password')
    page.fill('#needPw2', 'a-good-password')
    page.click('#saveNeedPw')
    check('a good one is saved', wait_text(page, 'needPwMsg', 'Saved'), page.text_content('#needPwMsg'))
    check('and guards the hub at once, without a restart', api('GET', '/api/tree', auth=False)[0] == 401)
    check('no dialogs on the way', not dialogs.seen, dialogs.seen)
    page.close()


@own_hub
def test_a_blank_hub_is_set_up(browser):
    # A hub flashed from a release has no Wi-Fi and no password, and its setup network is open. Its setup page asks for
    # the hub password with the network, so the hub is never left without one, and the API refuses to go on without it.
    check('a blank hub starts', common.HUB.stdout.readline().strip() == 'ready')
    control('setup-on')
    try:
        page = browser.new_page()
        dialogs = Dialogs(page)
        page.goto(URL + 'setup')
        page.wait_for_selector('#hubpw', state='visible')
        check('the setup page of a blank hub asks for a hub password', page.is_visible('#hubpw2'))
        page.select_option('#list', 'test-net')
        page.fill('#pass', 'p%ss w+rd&ok')
        page.fill('#hubpw', 'short')
        page.fill('#hubpw2', 'short')
        page.click('#save')
        check('a short hub password is refused on the page', wait_text(page, 'msg', '8 to 63 characters'), page.text_content('#msg'))
        page.fill('#hubpw', 'first-password')
        page.fill('#hubpw2', 'first-passwordd')
        page.click('#save')
        check('two hub passwords that differ are refused', wait_text(page, 'msg', 'differ'), page.text_content('#msg'))
        code = api('POST', '/api/wifi', 'ssid=test-net&password=p%25ss%20w%2Brd%26ok', auth=False)[0]
        check('the hub will not take a network without a hub password', code == 400, code)
        page.fill('#hubpw2', 'first-password')
        page.click('#save')
        check('the network and the hub password are saved together', wait_text(page, 'msg', 'with the hub password as its password'),
              page.text_content('#msg'))
        code = api('GET', '/api/tree', auth=False)[0]
        check('the new password guards the hub at once, before any restart', code == 401, code)
        r = fetch('GET', '/api/tree', headers={'Authorization': login_header('GET', '/api/tree', 'first-password')})
        check('and opens it', r.status == 200, r.status)
        check('no dialogs on the way', not dialogs.seen, dialogs.seen)
        page.close()
    finally:
        control('setup-off')


class Tab:
    """A fresh browser page for one test, logged in, noting its script errors and any browser dialog box."""

    def __init__(self, browser):
        self.context = browser.new_context(http_credentials={'username': 'admin', 'password': PASSWORD})
        self.page = self.context.new_page()
        self.errors = []
        self.page.on('pageerror', lambda e: self.errors.append(str(e)))
        self.dialogs = Dialogs(self.page)

    def close(self):
        check('no script errors on the pages', not self.errors, self.errors)
        check("and none of the browser's own dialog boxes: the pages ask in the page", not self.dialogs.seen, self.dialogs.seen)
        self.context.close()



POLICY_BROKEN = []  # what the browser refused the pages, by their Content Security Policy


def in_english(browser):
    """Every page the tests open in English, whatever the language of the PC they run on, as Chromium otherwise takes
    it from there and the pages follow it; a test that wants another language says so. And none asks GitHub for the
    newest release, as the Maintenance page does: the tests do not depend on the internet, and the one that checks it
    answers in GitHub's place."""
    def opening(opened):
        def run(*a, **k):
            made = opened(*a, **{'locale': 'en-GB', **k})
            made.route('https://api.github.com/**', lambda r: r.abort())
            made.on('console', lambda m: 'Content Security Policy' in m.text and POLICY_BROKEN.append(m.text))
            return made
        return run
    for name in ('new_context', 'new_page'):
        setattr(browser, name, opening(getattr(browser, name)))

def page_cases(nvr, storage):
    """Each test by name, given a fresh page, or the browser for those that open their own."""
    def on_page(test, *more):
        def run(browser):
            tab = Tab(browser)
            try:
                test(tab.page, *[tab.dialogs if m == 'dialogs' else m for m in more])
            finally:
                tab.close()
        return run
    return [
        ('arming', on_page(test_arming, 'dialogs')),
        ('a_refused_change_shows_the_truth', on_page(test_a_refused_change_shows_the_truth, 'dialogs')),
        ('alerts', on_page(test_alerts, 'dialogs', nvr)),
        ('a_refused_alarm_switch_goes_back', on_page(test_a_refused_alarm_switch_goes_back, 'dialogs')),
        ('clearing_alerts_waiting_for_the_nvr', on_page(test_clearing_alerts_waiting_for_the_nvr, 'dialogs')),
        ('the_first_steps', on_page(test_the_first_steps)),
        ('notifications_page', on_page(test_notifications_page)),
        ('telegram_on_the_page', on_page(test_telegram_on_the_page)),
        ('cameras_on_the_page', on_page(test_cameras_on_the_page)),
        ('settings_pages', on_page(test_settings_pages)),
        ('a_sealed_backup_from_the_page', on_page(test_a_sealed_backup_from_the_page)),
        ('a_sensor_camera', on_page(test_a_sensor_camera)),
        ('sensor_pictures', on_page(test_sensor_pictures)),
        ('a_moving_picture_plays_when_shown', on_page(test_a_moving_picture_plays_when_shown)),
        ('the_bar_says_when_the_hub_is_on_its_backup_network', on_page(test_the_bar_says_when_the_hub_is_on_its_backup_network)),
        ('a_test_alert_asks_whether_the_nvr_recorded_it', on_page(test_a_test_alert_asks_whether_the_nvr_recorded_it)),
        ('the_production_list_keeps_what_only_a_person_can_check', on_page(test_the_production_list_keeps_what_only_a_person_can_check)),
        ('a_hub_that_stops_answering_is_not_shown_as_all_good', on_page(test_a_hub_that_stops_answering_is_not_shown_as_all_good)),
        ('the_wifi_page_asks_as_the_setup_page_does', on_page(test_the_wifi_page_asks_as_the_setup_page_does)),
        ('the_outside_check_card', on_page(test_the_outside_check_card)),
        ('the_weather_card', on_page(test_the_weather_card)),
        ('telegram_commands_choice', on_page(test_telegram_commands_choice)),
        ('a_nodes_first_hour', on_page(test_a_nodes_first_hour, nvr)),
        ('the_look_and_the_nodes_card', on_page(test_the_look_and_the_nodes_card)),
        ('a_hidden_field_can_be_shown', on_page(test_a_hidden_field_can_be_shown)),
        ('many_sensor_problems_stay_readable', on_page(test_many_sensor_problems_stay_readable)),
        ('the_floor_plan_by_signal', on_page(test_the_floor_plan_by_signal)),
        ('the_timeline', on_page(test_the_timeline)),
        ('crowded_spots_stay_readable', on_page(test_crowded_spots_stay_readable)),
        ('the_encoders_worker_may_do_what_it_does', on_page(test_the_encoders_worker_may_do_what_it_does)),
        ('status_lights', on_page(test_status_lights)),
        ('the_bar_says_why_the_nvr_cannot_hear_the_hub', on_page(test_the_bar_says_why_the_nvr_cannot_hear_the_hub)),
        ('the_history_is_shown_by_time', on_page(test_the_history_is_shown_by_time)),
        ('the_hubs_label', on_page(test_the_hubs_label)),
        ('a_newer_release_is_offered', on_page(test_a_newer_release_is_offered)),
        ('every_page_opens', test_every_page_opens),
        ('dark_and_narrow', test_dark_and_narrow),
        ('the_pages_in_portuguese', test_the_pages_in_portuguese),
        ('quiet_when_hidden', test_quiet_when_hidden),
        ('accessibility', test_accessibility),
        ('accessibility_dark', lambda browser: test_accessibility(browser, dark=True)),
        ('a_hub_without_a_password_asks_for_one', lambda browser: test_a_hub_without_a_password_asks_for_one(browser, storage)),
        ('a_blank_hub_is_set_up', lambda browser: test_a_blank_hub_is_set_up(browser, storage)),
        ('a_moving_image_on_each_kind_of_hub', lambda browser: test_a_moving_image_on_each_kind_of_hub(browser, storage)),
    ]


def main():
    if DEVICE:
        sys.exit('the page test changes the arm mode, so it runs against the PC build only')
    import argparse
    parser = argparse.ArgumentParser(description='The web pages in a real browser, against the PC build.')
    parser.add_argument('words', nargs='*', help='run only the tests named, or with any of these in their names')
    parser.add_argument('--list', action='store_true', help='list the tests and stop')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as storage:
        cases = page_cases(None, storage)
        names = [n for n, _ in cases]
        if args.list:
            print('\n'.join(names))
            return
        chosen = [n for n in names if not args.words or any(w == n or (w not in names and w in n) for w in args.words)]
        if not chosen:
            sys.exit('no test has any of these in its name: ' + ' '.join(args.words))
        start_hub(storage, PASSWORD)
        failed = []
        try:
            check('server starts', common.HUB.stdout.readline().strip() == 'ready')
            check('a sensor to test with', api('POST', f'/api/mkdir?path={SENSOR}')[0] == 200)
            nvr = FakeNvrListener()
            inner = f'<ConsumerReference><Address>http://{LOCAL}:{nvr.port}/onvif_notify_server/</Address></ConsumerReference>'
            check('a pretend NVR subscribes', soap('Subscribe', '/onvif/device_service', inner)[0] == 200)
            wait_until(lambda: nvr.states()[:1] == ['false'])
            cases = dict(page_cases(nvr, storage))
            with sync_playwright() as p:
                browser = p.chromium.launch()
                in_english(browser)
                for n in chosen:
                    print(f'\n-- {n}', flush=True)
                    before = len(failures)
                    control('end-alerts')  # each starts from a quiet hub, armed away
                    if hub_arm()['mode'] != 'away':
                        api('POST', '/api/arm', 'mode=away')
                    try:
                        cases[n](browser)
                    except Exception as e:  # a control that never appeared: a failure, and the rest still run
                        check(f'{n}: the page could be used', False, str(e).splitlines()[0])
                    if len(failures) > before:
                        failed.append(n)
                browser.close()
            check('nothing the pages do breaks their Content Security Policy', not POLICY_BROKEN, POLICY_BROKEN[:5])
        finally:
            common.HUB.kill()
            common.HUB.wait()
    if failed:
        print(f'\n{len(failures)} failure(s), in: ' + ' '.join(failed))
        print('to run just those again: py tools/e2e_pages.py ' + ' '.join(failed))
    else:
        print('\nall passed' if not failures else f'\n{len(failures)} failure(s)')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
