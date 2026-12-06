"""What the NVR sees: logins, subscriptions, motion events, the live page, past events, and restarts."""
from e2e_common import *  # noqa: F401,F403  (the helpers every part shares)
from e2e_sensors import HookCatcher, node_entry, radio

DEVICE_SERVICE = '/onvif/device_service'


@case()
def nvr_first_connection_order(s):
    """The calls, in the order the real NVR made them when it first connected."""
    media = '/onvif/media'
    for action, path in [('GetSystemDateAndTime', DEVICE_SERVICE), ('GetProfiles', media), ('GetStreamUri', media), ('GetCapabilities', DEVICE_SERVICE),
                         ('GetDeviceInformation', DEVICE_SERVICE), ('SetSynchronizationPoint', media), ('GetAudioSources', media),
                         ('GetVideoEncoderConfiguration', media), ('GetVideoEncoderConfigurationOptions', media)]:
        code, data = soap(action, path)
        check(f'{action} answered', code == 200 and f'{action}Response' in data, data[:200])
    code, data = soap('GetStreamUri')
    check('stream URI follows the Host header', f'rtsp://{HOST}:{RTSP}/stream' in data, data[:300])
    check('unknown call is refused', soap('NoSuchCall')[0] == 400)


def unsubscribe(reply):
    """Ends the push subscription a SubscribeResponse made, if it says where it is."""
    found = re.search(r'/onvif/sub/\d+', reply)
    if found:
        soap('Unsubscribe', found.group(0))


@case()
def nvr_subscribe(s):
    """The NVR sends Subscribe to device_service, twice, with one listener address: one subscriber, told the state at once,
    and told of each event once."""
    nvr = FakeNvrListener()
    inner = f'<ConsumerReference><Address>http://{LOCAL}:{nvr.port}/onvif_notify_server/</Address></ConsumerReference>'
    subscribers = status()['subscribers']
    replies = []
    for _ in range(2):
        code, data = soap('Subscribe', DEVICE_SERVICE, inner)
        replies.append(data)
        check('Subscribe accepted on device_service', code == 200 and 'SubscribeResponse' in data, data[:200])
    try:
        check('two identical Subscribes make one subscriber', status()['subscribers'] == subscribers + 1)
        wait_until(lambda: len(nvr.events) >= 2)
        check('initial state is pushed as false', nvr.states()[:1] == ['false'], nvr.states())
        check('initial push is marked Initialized', 'PropertyOperation="Initialized"' in nvr.events[0][1])
        check('each Subscribe gets its initial state', len(nvr.events) == 2, len(nvr.events))
        before = len(nvr.events)
        get(f'/sensor?{sid(3)}')
        wait_until(lambda: len(nvr.events) > before, timeout=2)
        time.sleep(0.3)  # time for a second notification to be wrongly sent
        check('one notification per event despite two Subscribes', len(nvr.events) == before + 1, len(nvr.events) - before)
    finally:
        unsubscribe(replies[-1])


@case()
def an_alert_makes_a_motion_event(s):
    """A sensor alert reaches the NVR as a motion event, repeated while it lasts and ended when its hold runs out; the
    picture shows it. Sensor 3 has no pictures."""
    nvr = s.nvr
    check('unknown sensor is rejected', get('/sensor?mac=02-00-00-00-00-09')[0] == 404)
    before = len(nvr.events)
    started = time.time()
    code, data = get(f'/sensor?{sid(3)}')
    check('sensor alert accepted', code == 200 and '"ok":true' in data, data)
    wait_until(lambda: len(nvr.states()) > before, timeout=1)
    check('alert reaches the NVR quickly', nvr.states()[before:before + 1] == ['true'], nvr.states())
    pushed = nvr.events[before][1] if len(nvr.events) > before else ''
    check('push has both motion topics', 'VideoSource/MotionAlarm' in pushed and 'CellMotionDetector/Motion' in pushed)
    colour = grab_colour()
    check('built-in alert picture is shown for a sensor with no files', colour == 'red', colour)
    # Repeated "true" while active, then "false" when the hold ends.
    time.sleep(max(HOLD_MS / 1000 + 1.5 - (time.time() - started), 0))
    during = nvr.events[before:]
    states = [re.search(r'Name="State" Value="(\w+)"', e[1]).group(1) for e in during]
    check('true repeats while active', states.count('true') >= 6, states)
    trues = [e[0] for e, st in zip(during, states) if st == 'true']
    gaps = [b - a for a, b in zip(trues, trues[1:])]
    check('repeat gap stays under the 2 s latch', bool(gaps) and max(gaps) < 1.9, gaps)
    check('false is sent when the hold ends', states[-1:] == ['false'], states)
    if s.hub_files_free:
        colour = grab_colour()
        check('picture is green again', colour == 'green', colour)


@case()
def a_clear_report_does_not_end_the_alert(s):
    """A clear report does not end the alert early, so activations close together make one NVR record."""
    nvr = s.nvr
    before = len(nvr.events)
    started = time.time()
    get(f'/sensor?{sid(2)}')
    time.sleep(0.5)  # the clear comes a moment after the activation, as from a real sensor
    check('a clear report is accepted', get(f'/sensor?{sid(2)}&state=clear')[0] == 200)
    time.sleep(1)  # time for a clear report to wrongly end the alert
    check('a clear report does not end the alert', name(2) in status()['active'] and 'false' not in nvr.states()[before:], nvr.states()[before:])
    get(f'/sensor?{sid(2)}')
    history = poll(event_list, lambda h: [e['active'] for e in h[:3]] == [True, False, True])
    check('each activation is in the event history', [e['active'] for e in history[:3]] == [True, False, True], history[:3])
    time.sleep(max(HOLD_MS / 1000 * 0.8 - (time.time() - started), 0))
    check('a second activation within the hold extends the same alert', name(2) in status()['active'] and 'false' not in nvr.states()[before:], nvr.states()[before:])
    # Waited for rather than slept: over a slow network the last activation lands late, and its hold ends later.
    wait_until(lambda: 'false' in nvr.states()[before:], timeout=HOLD_MS / 1000 * 0.4 + 6)
    check('the alert ends when the hold after the last activation runs out', nvr.states()[before:][-1:] == ['false'] and nvr.states()[before:].count('false') == 1, nvr.states()[before:])


@case()
def live_page(s):
    """The Live page shows the picture being sent, which changes on the next frame after an alert starts or ends."""
    idle = get_json('/api/live')
    code, idle_frame = api('GET', '/api/live/frame')
    check('Live sends a whole picture', code == 200 and idle_frame.startswith(b'\0\0\0\1') and idle_frame[4] & 0x1F == 7, code)
    get(f'/sensor?{sid(2)}')
    firing = poll(live, lambda j: j['seq'] != idle['seq'])
    check('Live reports a new picture when a sensor fires', firing['seq'] != idle['seq'], firing)
    check('Live picture changes when a sensor fires', api('GET', '/api/live/frame')[1] != idle_frame)
    clear(2)
    cleared = poll(live, lambda j: j['seq'] != firing['seq'])
    check('Live reports the picture going back', cleared['seq'] != firing['seq'], cleared)
    check('Live picture goes back', api('GET', '/api/live/frame')[1] == idle_frame)
    check('Live needs the web password', not PASSWORD or api('GET', '/api/live', auth=False)[0] == 401)


@case()
def nodes_page(s):
    """The Nodes and pairing page lists every sensor, with its state."""
    get(f'/sensor?{sid(2)}')
    clear(2)
    node_list = get_json('/api/espnow')
    entry = [n for n in node_list['nodes'] if n['node'] == SENSORS[2][0] and n['input'] == SENSORS[2][1]]
    check('Nodes and pairing page lists a sensor that has reported', len(entry) == 1 and entry[0]['state'] == 'idle' and entry[0]['ago'] is not None, node_list)
    quiet = [n for n in node_list['nodes'] if n['node'] == SENSORS[6][0] and n['input'] == SENSORS[6][1]]
    check('Nodes and pairing page shows the state of each sensor', len(quiet) == 1 and quiet[0]['state'] in ('never', 'idle'), node_list)
    get(f'/sensor?{sid(2)}')
    wait_until(lambda: name(2) in status()['active'])
    firing = [n for n in get_json('/api/espnow')['nodes'] if n['node'] == SENSORS[2][0] and n['input'] == SENSORS[2][1]]
    check('Nodes and pairing page shows an active sensor', firing and firing[0]['state'] == 'active', firing)
    clear(2)
    check('Nodes and pairing page needs the web password', not PASSWORD or api('GET', '/api/espnow', auth=False)[0] == 401)


@case(pc=True)
def radio_reports(s):
    """Reports over the radio, which the PC build stands in for: confirmed to their sensor, and from strangers listed."""
    control('last-sent')
    control('radio-known')
    seen = node_entry(radio())
    to, _, sent = control('last-sent').partition(' ')
    got = bytes.fromhex(sent)
    number = int.from_bytes(got[3:7], 'little')
    check('radio report shows signal, battery and report number', (seen['rssi'], seen['battery'], seen['counter']) == (-61, 55, number) and number > 0, seen)
    signature = hmac.new(b'test-espnow-key-0123456789', bytes.fromhex(to) + got[:26], hashlib.sha1).digest()[:8]
    check('the hub confirms a report to its sensor, signed for that sensor', to == '020000000001' and got[:3] == bytes([3, 1, 0]) and got[26:] == signature, (to, sent))
    clear(1)
    check('a report without a battery keeps the last reading', node_entry(radio())['battery'] == 55, node_entry(radio()))
    control('radio-huge')
    check('a report number above 2 billion stays positive', node_entry(radio())['counter'] == 2147483700, node_entry(radio()))
    control('last-sent')
    control('radio-huge')
    check('a resend is confirmed again, because its sensor missed the first confirmation', control('last-sent') != '')
    clear(1)
    stranger = '02-00-00-00-00-99'
    api('DELETE', f'/api/file?path={stranger}')
    check('no unknown senders yet', [u for u in radio()['unknown'] if u['mac'] == stranger] == [], radio()['unknown'])
    control('radio-unknown')
    check('an unknown sender gets no confirmation', control('last-sent') == '')
    control('radio-unknown')
    listed = [u for u in radio()['unknown'] if u['mac'] == stranger]
    check('unknown sender is listed', len(listed) == 1 and listed[0]['input'] == 1 and listed[0]['rssi'] == -61, listed)
    check('unknown sender messages are counted', listed and listed[0]['messages'] == 2, listed)
    check('unknown sender is not listed as a node', not [n for n in radio()['nodes'] if n['node'] == stranger])
    api('POST', f'/api/mkdir?path={stranger}/1')
    check('adding the sender removes it from the unknown list', [u for u in radio()['unknown'] if u['mac'] == stranger] == [], radio()['unknown'])
    api('DELETE', f'/api/file?path={stranger}')


@case(pc=True)
def sensor_names(s):
    """A name for a sensor, shown wherever it is."""
    label = 'Back "door"'
    try:
        check('a sensor can be named', api('POST', f'/api/sensor-settings?path={name(1)}', 'name=' + urllib.parse.quote(label))[0] == 200)
        check('a name on two lines is refused', api('POST', f'/api/sensor-settings?path={name(1)}', 'name=a%0Ab')[0] == 400)
        check('a name over 64 characters is refused', api('POST', f'/api/sensor-settings?path={name(1)}', 'name=' + 'x' * 65)[0] == 400)
        check('the name is shown with the node', node_entry(radio())['name'] == label, node_entry(radio()))
        check('the name is on the Sensors page data', any(n.get('name') == label for x in get_json('/api/tree')['nodes'] for n in x['sensors']))
    finally:
        api('POST', f'/api/sensor-settings?path={name(1)}', 'name=' + urllib.parse.quote(SENSOR_1_NAME))


@case(pc=True)
def time_off_the_network_is_logged(s):
    """Being kept off the network is logged when the hub is back."""
    control('network-lost')
    lost = event_list()[0]
    check('time off the network is logged', lost['kind'] == 9 and lost['sensor'] == 'hub' and lost['off_s'] == 125 and lost['event'] == 'network lost', lost)


@case(pc=True)
def other_names_for_the_hub(s):
    """Other names the hub answers to, besides its own."""
    def asked_as(host):
        r = fetch('GET', '/status', headers={'Host': host, 'Authorization': login_header('GET', '/status')})
        return r.status

    before = asked_as('hub.example.lan')
    try:
        code, body = api('POST', '/api/settings', 'hosts=' + urllib.parse.quote('esp-alarmhub.fritz.box, hub.example.lan'))
        check('other names for the hub can be saved, without a restart', code == 200 and json.loads(body).get('restart') is False, (code, body))
        check('and the hub answers to them at once', before == 421 and asked_as('hub.example.lan') == 200, before)
        check('a bad other name is refused', api('POST', '/api/settings', 'hosts=' + urllib.parse.quote('bad name!'))[0] == 400)
        check('more than four other names are refused', api('POST', '/api/settings', 'hosts=a,b,c,d,e')[0] == 400)
    finally:
        api('POST', '/api/settings', 'hosts=')


@case(pc=True)
def hub_firmware_must_be_signed(s):
    """Firmware for the hub: signed with its key, whole, valid, and no older than its own release."""
    check('firmware update needs the web password', api('PUT', '/api/firmware', b'\xe9' * 100, auth=False)[0] == 401)
    image = b'\xe9' + b'\x01' * 9000
    check('signed firmware is accepted', api('PUT', '/api/firmware', signed(image))[0] == 200)
    code, reply = api('PUT', '/api/firmware', image)
    check('firmware without a signature is refused', code == 400 and b'not signed' in reply, (code, reply[:80]))
    code, reply = api('PUT', '/api/firmware', other_key_signed(image))
    check('firmware signed with another key is refused', code == 400 and b'not signed' in reply, (code, reply[:80]))
    changed = bytearray(signed(image))
    changed[5000] ^= 1
    check('signed firmware changed afterwards is refused', api('PUT', '/api/firmware', bytes(changed))[0] == 400)
    check('signed firmware with its last byte cut off is refused', api('PUT', '/api/firmware', signed(image)[:-1])[0] == 400)
    check('a file shorter than a signature is refused', api('PUT', '/api/firmware', b'\xe9' * 50)[0] == 400)
    code, reply = api('PUT', '/api/firmware', signed(b'not firmware' * 500))
    check('other files are refused as firmware, signed or not', code == 400 and b'not valid firmware' in reply, (code, reply[:80]))
    # Refused from its first bytes, the rest is read through before the answer. It once closed at once now and then,
    # about 3 times in 100, with the rest unread, which resets the connection before the answer is read: so, many times.
    answered = 0
    for _ in range(100):
        try:
            answered += api('PUT', '/api/firmware', signed(b'not firmware' * 500))[0] == 400
        except OSError:
            pass
    check('and its answer arrives every time, of 100', answered == 100, answered)
    check('and the next signed firmware is still accepted', api('PUT', '/api/firmware', signed(image))[0] == 200)
    # Never an older release than the hub's own (4000 here, as 0.4.0), whose faults may since have been fixed.
    code, reply = api('PUT', '/api/firmware', signed(image, 3999))
    check('an older release is refused, as older', code == 400 and b'older' in reply, (code, reply[:90]))
    check('a newer release is accepted', api('PUT', '/api/firmware', signed(image, 4001))[0] == 200)
    code, reply = api('PUT', '/api/firmware', signed(image, None))
    check('a signed firmware from before release numbers is refused, as older', code == 400 and b'older' in reply, (code, reply[:90]))
    raised = bytearray(signed(image, 3999))
    raised[len(image)] = 0xFF  # its number raised after signing
    check('a release number changed after signing is refused', api('PUT', '/api/firmware', bytes(raised))[0] == 400)


@case(pc=True)
def no_update_while_a_new_firmware_proves_itself(s):
    """A firmware just put on is on trial, and goes back to the one before should it fail. An update then would write
    over that one, and before the update's signature is checked, so it is refused, saying why."""
    s.restart(env={'S2O_FIRMWARE_ON_TRIAL': '1'})
    try:
        code, reply = api('PUT', '/api/firmware', signed(b'\xe9' + b'\x01' * 9000))
        check('an update is refused while the firmware is on trial', code == 409 and b'proving itself' in reply, (code, reply[:120]))
        check('and the hub still answers', get_json('/api/info') is not None)
    finally:
        s.restart()
    check('once it has proved itself, an update is taken', api('PUT', '/api/firmware', signed(b'\xe9' + b'\x01' * 9000))[0] == 200)


@case(pc=True)
def onvif_and_rtsp_logins(s):
    """ONVIF and RTSP with the login on: digest and plain, wrong passwords and users, and the snapshot's token."""
    control('auth-on')
    try:
        check('ONVIF needs a login', soap('GetProfiles')[0] == 400 and 'NotAuthorized' in soap('GetProfiles')[1])
        check('the clock is open before login', soap('GetSystemDateAndTime', DEVICE_SERVICE)[0] == 200)
        check('ONVIF accepts a digest login', soap_login('GetProfiles', 'onvif-secret')[0] == 200)
        check('ONVIF accepts a plain login', soap_login('GetProfiles', 'onvif-secret', digest=False)[0] == 200)
        check('ONVIF refuses a wrong password', soap_login('GetProfiles', 'wrong')[0] == 400)
        check('ONVIF refuses a wrong user', soap_login('GetProfiles', 'onvif-secret', user='bob')[0] == 400)
        # A login sent again as it was, nonce and all, is counted: for now still let in, until the NVR's are known not to repeat.
        before = get_json('/api/info')['onvifRepeats']
        body = (f'<?xml version="1.0"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope">{wsse_header("onvif-secret")}'
                '<s:Body><GetProfiles xmlns="x"/></s:Body></s:Envelope>')
        codes = []
        for _ in range(2):
            r = fetch('POST', '/onvif/media', body, {'Content-Type': 'application/soap+xml'}, port=ONVIF)
            codes.append(r.status)
        after = get_json('/api/info')['onvifRepeats']
        check('a login sent again with the same nonce is counted, and still let in for now', codes == [200, 200] and after == before + 1, (codes, before, after))
        check('fresh logins are not counted', soap_login('GetProfiles', 'onvif-secret')[0] == 200 and get_json('/api/info')['onvifRepeats'] == after)
        info = get_json('/api/info')
        check('the logins are counted too, since the clock was set', info['onvifLogins'] >= 4 and info['onvifCountSince'] > 1600000000, info)
        s.restart()
        control('auth-on')
        kept = get_json('/api/info')
        check('a repeat is still counted after a restart, as a power cut would make, and since when',
              kept['onvifRepeats'] == after and kept['onvifCountSince'] == info['onvifCountSince'], kept)
        sock, code, challenge = rtsp_describe()
        sock.close()
        check('RTSP asks for a login', code == 401 and any('Digest' in l for l in challenge), (code, challenge))
        sock, code, challenge = rtsp_describe()
        nonce = re.search(r'nonce="([^"]+)"', challenge[0]).group(1)
        uri = f'rtsp://{HOST}:{RTSP}/stream'
        md5 = lambda v: hashlib.md5(v.encode()).hexdigest()
        response = md5(md5('admin:SensorCam:onvif-secret') + ':' + nonce + ':' + md5('DESCRIBE:' + uri))
        sock.sendall(f'DESCRIBE {uri} RTSP/1.0\r\nCSeq: 2\r\nAuthorization: Digest username="admin", realm="SensorCam", nonce="{nonce}", uri="{uri}", response="{response}"\r\n\r\n'.encode())
        check('RTSP accepts a digest login', sock.recv(4096).startswith(b'RTSP/1.0 200'))
        sock.close()
        sock, code, _ = rtsp_describe('Basic ' + base64.b64encode(b'admin:onvif-secret').decode())
        sock.close()
        check('RTSP accepts a basic login', code == 200, code)
        sock, code, _ = rtsp_describe('Basic ' + base64.b64encode(b'admin:wrong').decode())
        sock.close()
        check('RTSP refuses a wrong password', code == 401, code)
        r = fetch('GET', '/onvif/snapshot', port=ONVIF)
        check('snapshot needs its token', r.status == 403, r.status)
        uri = re.search(r'<tt:Uri>http://[^/]+([^<]+)</tt:Uri>', soap_login('GetSnapshotUri', 'onvif-secret')[1]).group(1)
        r = fetch('GET', uri, port=ONVIF)
        check('the snapshot address from a login works', r.status == 200 and 'token=' in uri, (r.status, uri))
    finally:
        control('auth-off')
    check('ONVIF is open again without a password', soap('GetProfiles')[0] == 200)


@case()
def pull_point(s):
    """Clients that poll for events instead: told the state once, then only of a change; a poll with a timeout waits for
    one; and only the subscription's maker can pull from it or end it."""
    code, data = soap('CreatePullPointSubscription', '/onvif/events')
    address = re.search(r'/onvif/sub/\d+', data).group(0)
    check('pull point delivers the state once', 'Value="false"' in soap('PullMessages', address)[1])
    check('pull point is quiet until a change', 'NotificationMessage' not in soap('PullMessages', address)[1])
    # A poll with a timeout waits for news, instead of being answered at once.
    started = time.time()
    quiet = soap('PullMessages', address, '<Timeout>PT2S</Timeout>')
    check('a quiet poll waits for its timeout', 1.5 < time.time() - started < 4 and 'NotificationMessage' not in quiet[1], time.time() - started)
    held = {}

    def hold():
        begun = time.time()
        held['reply'] = soap('PullMessages', address, '<Timeout>PT8S</Timeout>')
        held['took'] = time.time() - begun
    waiter = threading.Thread(target=hold)
    waiter.start()
    time.sleep(0.5)  # so the poll is already being held when the alert comes
    get(f'/sensor?{sid(3)}')
    waiter.join(9)
    check('a held poll is answered when something changes', held.get('took', 99) < 3 and 'Value="true"' in held['reply'][1], held.get('took'))
    clear(3)
    soap('PullMessages', address)
    # Another device cannot pull from or end the subscription: pulling it would take the change the NVR waits for.
    if not DEVICE:  # needs a second address on this computer
        get(f'/sensor?{sid(3)}')
        other = soap('PullMessages', address, source='127.0.0.2')
        check("another address pulling the NVR's subscription learns nothing", 'NotificationMessage' not in other[1], other)
        check("another address cannot end the NVR's subscription", soap('Unsubscribe', address, source='127.0.0.2')[0] == 400)
        own = soap('PullMessages', address)
        check('the NVR still gets the change', 'Value="true"' in own[1], own)
        clear(3)
    soap('Unsubscribe', address)


@case()
def ws_discovery(s):
    """WS-Discovery, sent directly."""
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.settimeout(3)
    probe = ('<e:Envelope xmlns:e="http://www.w3.org/2003/05/soap-envelope" xmlns:w="a" xmlns:d="b" xmlns:dn="c"><e:Header><w:MessageID>uuid:test-1</w:MessageID>'
             '</e:Header><e:Body><d:Probe><d:Types>dn:NetworkVideoTransmitter</d:Types></d:Probe></e:Body></e:Envelope>')
    udp.sendto(probe.encode(), (HOST, DISCOVERY))
    reply = udp.recv(4096).decode()
    udp.close()
    check('discovery answers a Probe', 'ProbeMatch' in reply and 'uuid:test-1' in reply and f'http://{HOST}:{ONVIF}/onvif/device_service' in reply, reply[:300])


@case()
def a_slightly_old_report_is_live(s):
    """A report a few seconds old still counts as live."""
    get(f'/sensor?{sid(6)}&age=5')
    now = status()
    check('recent report is treated as live', now['active'] == [name(6)], now)
    clear(6)
    newest = [e for e in json.loads(get('/events')[1]) if e['sensor'] == name(6) and e['active']][0]
    check('live report is not marked delayed', newest['delayed'] is False, newest)


@case()
def past_events(s):
    """Alerts that arrive late: the past-event picture, one NVR record each, and their true time in the event list."""
    nvr = s.nvr
    before = len(nvr.events)
    get(f'/sensor?{sid(4)}&age=100&direction=1&distance=250&battery=80')
    get(f'/sensor?{sid(5)}&age=unknown')
    now = poll(status, lambda st: st['active'] == [name(4)] and st['delayed_waiting'] == 1)
    check('first cached alert plays, second waits', now['active'] == [name(4)] and now['delayed_waiting'] == 1, now)
    check('delayed alert still reaches the NVR', 'true' in nvr.states()[before:], nvr.states()[before:])
    colour = grab_colour()
    check('missing direction picture falls back to the delayed one', colour == 'amber', colour)
    wait_until(lambda: status()['active'] == [name(5)], timeout=20)
    check('second cached alert plays after the first', status()['active'] == [name(5)])
    wait_until(lambda: 'false' in nvr.states()[before:] and 'true' in nvr.states()[before:][nvr.states()[before:].index('false'):], timeout=3)
    seen = nvr.states()[before:]
    first_false = seen.index('false') if 'false' in seen else -1
    check('NVR sees the first event end before the second starts', first_false >= 0 and 'true' in seen[first_false:], seen)

    events = json.loads(get('/events')[1])
    by_sensor = {e['sensor']: e for e in reversed(events)}
    e4, e5 = by_sensor[name(4)], by_sensor[name(5)]
    check('event list keeps distance, direction and battery', e4['targets'] == [{'distance_cm': 250, 'direction': 1}] and e4['battery'] == 80, e4)
    if e4['received']:
        received = datetime.datetime.strptime(e4['received'], '%Y-%m-%dT%H:%M:%SZ')
        happened = datetime.datetime.strptime(e4['happened'], '%Y-%m-%dT%H:%M:%SZ')
        check('event time is arrival minus age', (received - happened).total_seconds() == 100, e4)
    check('unknown age has no event time', e5['happened'] is None and e5['age_s'] is None and e5['delayed'] is True, e5)
    heard = {h['sensor']: h for h in status()['heard']}
    check('status tracks last heard and battery', heard[name(4)]['battery'] == 80 and heard[name(4)]['silent'] is False, heard)
    get(f'/sensor?{sid(4)}&state=clear&battery=300')
    heard = {h['sensor']: h for h in status()['heard']}
    check('an impossible battery reading does not replace the last good one', heard[name(4)]['battery'] == 80, heard)


@case()
def a_node_past_event_time(s):
    """Each node sets how old an alert must be to count as a past event, and when it counts as silent. Sensor 3 has no
    pictures."""
    node3 = SENSORS[3][0]

    def node_row():
        return [x for x in get_json('/api/tree')['nodes'] if x['mac'] == node3][0]
    try:
        check('a node can have its own past-event time', api('POST', f'/api/node-settings?path={node3}', 'late=300')[0] == 200)
        check('the Sensors page data shows it', node_row()['late'] == 300)
        check("it is kept in the node's folder", api('GET', f'/api/file?path={node3}/node.txt') == (200, b'late=300\n'))
        get(f'/sensor?{sid(3)}&age=100')
        wait_until(lambda: status()['active'] == [name(3)])
        check("an alert younger than the node's time is live", status()['active'] == [name(3)] and json.loads(get('/events')[1])[0]['delayed'] is False, json.loads(get('/events')[1])[0])
        colour = grab_colour()
        check('a live alert with no pictures shows the built-in alert', colour == 'red', colour)
        clear(3)
        get(f'/sensor?{sid(3)}&age=400')
        wait_until(lambda: status()['active'] == [name(3)])
        check("an alert older than the node's time is a past event", json.loads(get('/events')[1])[0]['delayed'] is True and status()['active'] == [name(3)], json.loads(get('/events')[1])[0])
        colour = grab_colour()
        check('a past event with no pictures shows the built-in past-event picture', colour == 'amber', colour)
        clear(3)
        check('a bad past-event time is refused', api('POST', f'/api/node-settings?path={node3}', 'late=0')[0] == 400)
        check('a node can have its own silent time', api('POST', f'/api/node-settings?path={node3}', 'late=300&silent=600')[0] == 200
              and api('GET', f'/api/file?path={node3}/node.txt') == (200, b'late=300\nsilent=600\n'))
        check('the Sensors page data shows it', node_row()['silent'] == 600)
        check('a silent time under a minute is refused', api('POST', f'/api/node-settings?path={node3}', 'silent=30')[0] == 400)
        check('settings for a node that does not exist are refused', api('POST', '/api/node-settings?path=02-00-00-00-00-77', 'late=60')[0] == 404)
        check('clearing the node settings removes the file', api('POST', f'/api/node-settings?path={node3}', '')[0] == 200 and api('GET', f'/api/file?path={node3}/node.txt')[0] == 404)
        get(f'/sensor?{sid(3)}&age=100')
        wait_until(lambda: event_list()[0]['active'])
        check('without the setting, 100 seconds is a past event again', json.loads(get('/events')[1])[0]['delayed'] is True)
        clear(3)
    finally:
        api('POST', f'/api/node-settings?path={node3}', '')


@case()
def a_hung_listener(s):
    """A listener that accepts and never answers must not stall the camera or the good subscriber."""
    hung = socket.socket()
    hung.bind((LOCAL, 0))
    hung.listen(8)
    reply = soap('Subscribe', DEVICE_SERVICE, f'<ConsumerReference><Address>http://{LOCAL}:{hung.getsockname()[1]}/x</Address></ConsumerReference>')[1]
    try:
        before = len(s.nvr.events)
        get(f'/sensor?{sid(1)}')
        slowest = 0
        for _ in range(15):
            t = time.time()
            code = soap('GetSystemDateAndTime', DEVICE_SERVICE)[0]
            slowest = max(slowest, time.time() - t)
            time.sleep(0.1)
        check('camera keeps answering with a hung listener', code == 200 and slowest < 0.5, slowest)
        check('good subscriber still gets events with a hung one present', 'true' in s.nvr.states()[before:], s.nvr.states()[before:])
        clear(1)
        check('still answering at the end', soap('GetSystemDateAndTime', DEVICE_SERVICE)[0] == 200)
    finally:
        unsubscribe(reply)
        hung.close()


@case(pc=True)
def a_push_answered_with_an_error_is_sent_again(s):
    """A listener that answers a push with an HTTP error did not take it, so the hub counts it failed and sends it again,
    as it would one that could not connect. One that closes without a reply, as the NVR does, gets it once."""
    refusing = FakeNvrListener(reply=b'HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
    reply = soap('Subscribe', DEVICE_SERVICE, f'<ConsumerReference><Address>http://{LOCAL}:{refusing.port}/x</Address></ConsumerReference>')[1]
    try:
        wait_until(lambda: refusing.events)
        wait_until(lambda: len(refusing.events) >= 2, timeout=40)  # the hub tries a failed push again every 30 s
        check('a push answered with HTTP 500 is sent again', len(refusing.events) >= 2, len(refusing.events))
        # Its first message never got there, so the one sent again is still the subscription's first.
        check('a first push that was refused is sent again as Initialized', 'PropertyOperation="Initialized"' in refusing.events[1][1])
    finally:
        unsubscribe(reply)


@case(pc=True)
def the_backup_network_is_told(s):
    """The NVR is usually on the main network, so the hub on its backup may not reach it: each move is an event, and the
    Overview says where it is meanwhile."""
    try:
        control('network-backup')
        moved = poll(event_list, lambda l: l and l[0]['kind'] == 23)
        check('joining the backup network is an event, naming it', moved and moved[0]['active'] and moved[0]['detail'] == 'test-backup'
              and moved[0]['event'] == 'on backup network', moved[:1])
        net = get_json('/api/overview')['network']
        check('and the Overview says so meanwhile', net['backup'] and net['name'] == 'test-backup' and net['for_s'] == 90, net)
    finally:
        control('network-main')
    back = poll(event_list, lambda l: l and l[0]['kind'] == 23 and not l[0]['active'])
    check('getting back on the main network is one too', back and back[0]['event'] == 'back on main network', back[:1])
    check('and the Overview no longer says so', get_json('/api/overview')['network']['backup'] is False)
    # The NVR found on the backup, which becomes the main network: an event of its own, naming it, not a move.
    control('networks-swapped')
    swapped = poll(event_list, lambda l: l and l[0]['kind'] == 29)
    check('the backup made the main network, as the NVR is on it, is an event of its own, naming it',
          swapped and swapped[0]['event'] == 'networks swapped' and swapped[0]['detail'] == 'test-backup'
          and swapped[0]['sensor'] == 'hub', swapped[:1])


def rtsp_play():
    """Opens the video as the NVR does, SETUP and PLAY, and returns the connection, which streams until closed."""
    v = socket.create_connection((HOST, RTSP), timeout=5)
    auth = 'Authorization: Basic ' + base64.b64encode(f'admin:{PASSWORD}'.encode()).decode() + '\r\n' if PASSWORD else ''
    for n, request in enumerate([f'SETUP rtsp://{HOST}:{RTSP}/stream/trackID=0 RTSP/1.0\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n',
                                 f'PLAY rtsp://{HOST}:{RTSP}/stream RTSP/1.0\r\n'], 1):
        v.sendall(f'{request}CSeq: {n}\r\n{auth}\r\n'.encode())
        reply = v.recv(4096)
        if not reply.startswith(b'RTSP/1.0 200'):
            raise AssertionError(f'the video refused {request.split()[0]}: {reply[:80]!r}')
    return v


@case(pc=True)
def an_nvr_whose_video_stops_is_not_listening(s):
    """An NVR that loses power drops the video it keeps open at once, but its event subscription lasts until it has
    been quiet for 10 minutes. The video stopped, and not started again within a while (a second here, a minute on the
    board), the NVR is not listening; started again, it is."""
    listening = lambda: get_json('/api/overview')['nvr']['listening']
    control('nvr-video-gone-ms 1000')
    api('POST', '/api/nvr', 'ip=127.0.0.1')
    try:
        soap('CreatePullPointSubscription', '/onvif/events')  # this PC listens, as an NVR that pulls events would
        v = rtsp_play()
        check('the NVR listens, its video open', wait_until(listening))
        v.close()
        check('not a moment after its video stops', wait_until(lambda: not listening(), timeout=10))
        v = rtsp_play()
        check('and again once its video starts again', wait_until(listening))
        v.close()
    finally:
        control('nvr-video-gone-ms 60000')
        api('POST', '/api/nvr', 'ip=')


@case(pc=True)
def frames_the_hub_skips_are_not_a_stalled_video(s):
    """A playing video connection that takes nothing is closed as stalled: an NVR that lost power goes silent rather
    than closing. But one the hub sent nothing to, as while it skips frames short of network buffers, is not stalled,
    or the hub would blame the NVR for its own shortage."""
    control('stall-ms 2000')
    v = rtsp_play()
    try:
        control('no-headroom')
        v.settimeout(0.3)
        closed, end = False, time.time() + 6
        while time.time() < end and not closed:
            try:
                closed = v.recv(65536) == b''
            except (socket.timeout, ConnectionError):
                closed = closed or False
        check('a viewer the hub sends nothing, short of buffers, is not closed as stalled', not closed)
    finally:
        control('headroom')
        control('stall-ms 30000')
        v.close()


@case(pc=True)
def the_overview_says_why_the_nvr_cannot_be_on_this_network(s):
    """The NVR not listening is the worst a hub can say. When its address is not on the Wi-Fi network the hub joined, the
    hub says so, with both; and when the fixed address, where the NVR looks for the hub, is saved for another network."""
    try:
        api('POST', '/api/nvr', 'ip=192.168.8.230')
        nvr = get_json('/api/overview')['nvr']
        check('an NVR address off the network joined is told, with the address',
              nvr['elsewhere'] is True and nvr['ip'] == '192.168.8.230' and nvr['listening'] is False, nvr)
        control('joined Fabrica 192.168.8.192 255.255.255.0 Fabrica')
        o = get_json('/api/overview')
        check('and not once the hub is on its network', o['nvr']['elsewhere'] is False, o['nvr'])
        check("the network joined and the fixed address's are given", o['network']['joined'] == 'Fabrica'
              and o['network']['fixedFor'] == 'Fabrica', o['network'])
        control('joined UZO 192.168.1.236 255.255.255.0 Fabrica')
        o = get_json('/api/overview')
        check('a fixed address saved for another network is given beside the one joined', o['nvr']['elsewhere'] is True
              and o['network']['joined'] == 'UZO' and o['network']['fixedFor'] == 'Fabrica', o)
    finally:
        control('joined')
        api('POST', '/api/nvr', 'ip=')


@case(pc=True)
def an_alert_push_takes_a_socket_from_a_page(s):
    """The board has 16 sockets, and a browser alone holds six. A push that finds none takes the place of the oldest web
    connection that is not the NVR's: an alert outranks a page."""
    idle = socket.create_connection((HOST, WEB), timeout=5)  # as a browser keeps one open
    try:
        time.sleep(0.2)  # the hub takes it, so it is the oldest
        before = len(s.nvr.events)
        control('push-no-socket')
        get(f'/sensor?{sid(1)}')
        check('a push that found no socket still reaches the NVR', wait_until(lambda: len(s.nvr.events) > before, timeout=5),
              (len(s.nvr.events), before))
        idle.settimeout(3)
        try:
            closed = idle.recv(1) == b''
        except OSError:
            closed = True  # reset, which is closed too
        check('and the oldest web connection made room for it', closed)
        clear(1)
    finally:
        idle.close()


@case(pc=True)
def pushes_wait_for_sockets(s):
    """Web connections and pushes share a few sockets, so a push may have to wait for one. It must still go out."""
    second = FakeNvrListener()
    reply = soap('Subscribe', DEVICE_SERVICE, f'<ConsumerReference><Address>http://{LOCAL}:{second.port}/x</Address></ConsumerReference>')[1]
    try:
        wait_until(lambda: second.events)  # its first state, so what follows is the alert's
        first_seen, second_seen = len(s.nvr.events), len(second.events)
        idle = [socket.create_connection((HOST, WEB), timeout=5) for _ in range(5)]
        time.sleep(0.2)  # the hub accepts the idle connections, so they hold sockets
        get(f'/sensor?{sid(1)}')
        time.sleep(2)  # the push must get out while the sockets stay taken
        for c in idle:
            c.close()
        check('pushes that wait for a socket still go out', len(s.nvr.events) > first_seen and len(second.events) > second_seen,
              (len(s.nvr.events), first_seen, len(second.events), second_seen))
        clear(1)
    finally:
        unsubscribe(reply)


@case()
def the_sensor_limit(s):
    """The limit of 32 is refused up front. Everything made here is under a node this test owns, and is removed again."""
    extra = '02-00-00-00-33-33'
    free = 32 - status()['sensors']
    try:
        made = [api('POST', f'/api/mkdir?path={extra}/{i + 1}')[0] for i in range(free)]
        check('sensor folders up to the limit are accepted', set(made) <= {200}, made)
        check('a sensor folder beyond the limit is refused', api('POST', f'/api/mkdir?path={extra}/{free + 1}')[0] == 409)
        check('a name for a sensor beyond the limit is refused', api('PUT', f'/api/file?path={extra}/{free + 1}/sensor.txt', b'name=x\n')[0] == 409)
        if free:
            check('an existing sensor can still be changed at the limit', api('PUT', f'/api/file?path={extra}/1/sensor.txt', b'name=x\n')[0] == 200)
    finally:
        api('DELETE', f'/api/file?path={extra}')
    check('the limit frees up when sensors are deleted', status()['sensors'] == 32 - free, status())


@case()
def a_deleted_sensors_past_event(s):
    """A past event belongs to its device: a new sensor that takes a deleted one's place in the table must not play it."""
    gone, newcomer = '02-00-00-00-44-01', '02-00-00-00-44-02'
    api('POST', f'/api/mkdir?path={gone}/1')
    try:
        get(f'/sensor?{sid(1)}')
        get(f'/sensor?mac={gone}&input=1&age=unknown')
        check('a delayed alert waits while another sensor is active', status()['delayed_waiting'] == 1, status())
        api('DELETE', f'/api/file?path={gone}')
        api('POST', f'/api/mkdir?path={newcomer}/1')
        clear(1)
        shown = set()

        def watched():
            st = status()
            shown.update(st['active'])
            return st
        # Until the queue is empty, then through the time it would have played for, since it must not appear.
        poll(watched, lambda st: st['delayed_waiting'] == 0, timeout=2 * (HOLD_MS / 1000 + 4) + 5, step=0.2)
        end = time.time() + HOLD_MS / 1000 + 1
        while time.time() < end:
            watched()
            time.sleep(0.2)
        check("a deleted sensor's delayed alert does not play as another sensor", f'{newcomer}/1' not in shown and status()['delayed_waiting'] == 0, shown)
    finally:
        api('DELETE', f'/api/file?path={gone}')
        api('DELETE', f'/api/file?path={newcomer}')


@case()
def late_alerts_from_one_sensor(s):
    """Late alerts from one sensor close together are one record, as they would have been live."""
    get(f'/sensor?{sid(1)}')
    get(f'/sensor?{sid(5)}&age=200')
    get(f'/sensor?{sid(5)}&age=197')
    check('late alerts from one sensor within its hold make one record', status()['delayed_waiting'] == 1, status())
    get(f'/sensor?{sid(5)}&age=120')
    check('a late alert further apart makes its own record', status()['delayed_waiting'] == 2, status())
    clear(1)
    end = time.time() + 2 * (HOLD_MS / 1000 + 4) + 5
    wait_until(lambda: not status()['delayed_waiting'], timeout=end - time.time())
    check('both late records play', status()['delayed_waiting'] == 0, status())
    check('the page is served with a query string', get('/?x=1')[0] == 200)


@case(last=True)
def deleting_folders_and_restarts(s):
    """Deleting folders removes the sensors without a restart; and what a restart keeps, logs and plays."""
    count = status()['sensors']
    check('sensor folder can be deleted', api('DELETE', f'/api/file?path={name(6)}')[0] == 200)
    check('deleted sensor is unknown at once', get(f'/sensor?{sid(6)}')[0] == 404 and status()['sensors'] == count - 1)
    check('node folder can be deleted with its contents', api('DELETE', f'/api/file?path={A}')[0] == 200)
    check('all its sensors are gone', get(f'/sensor?{sid(1)}')[0] == 404 and status()['sensors'] == count - 4)
    if s.proc:
        # A planned restart writes the waiting alerts as they are, so an alert the NVR already got does not play again.
        get(f'/sensor?{sid(4)}')
        wait_until(lambda: name(4) not in status()['active'], timeout=20)  # its hold runs out, after its push showed it to the NVR
        control('save-now')
        s.restart('1500')
        time.sleep(3)  # time for a stale entry to wrongly start playing
        check('after a planned restart, an alert the NVR got does not play again', name(4) not in status()['active'] and status()['delayed_waiting'] == 0, status())

        # A past event still waiting when the power goes must play after the restart: its sensor was told it was received.
        get(f'/sensor?{sid(4)}')  # keeps it waiting
        get(f'/sensor?{sid(5)}&age=500')
        check('a past event waits while another alert is on', status()['delayed_waiting'] >= 1, status())
        s.restart('1500')
        check('folders are still sensors after a restart', status()['sensors'] == count - 4, status())
        check('stored pictures survive a restart', api('GET', f'/api/file?path={name(4)}/active.h264')[1] == s.files['active.h264'])
        check('a past event waiting at the restart still plays', wait_until(lambda: name(5) in status()['active']), status())
        control('end-alerts')
        quiet_nodes = poll(lambda: get_json('/api/espnow')['nodes'], lambda n: n and all(x['state'] == 'silent' for x in n))
        check('a node quiet since the restart is reported silent', quiet_nodes and all(n['state'] == 'silent' for n in quiet_nodes), quiet_nodes)
        check('going silent after a restart is logged', any(e['kind'] == 1 for e in get_json('/api/events')))
        starts = [e for e in event_list() if e['kind'] == 8]
        check('the start is logged with its reason and how long the hub was off', starts and starts[0]['sensor'] == 'hub' and starts[0]['detail'] == 'PC build started'
              and starts[0]['event'] == 'hub started' and starts[0]['off_s'] is not None and starts[0]['off_s'] < 3600, starts[:2])
        # A third start soon after the last two, none of them asked for: the hub counts them as restarting often.
        s.restart('1500')
        loop = poll(event_list, lambda l: any(e['kind'] == 16 for e in l))
        loop = [e for e in loop if e['kind'] == 16]
        check('three unplanned starts within an hour are logged as restarting often', loop and loop[0]['sensor'] == 'hub'
              and any(e['detail'] == '3 times in an hour' for e in loop), loop)
    api('DELETE', f'/api/file?path={B}')


# ---- the NVR's cameras, for a photo with each alert ----

JPEG = bytes([0xFF, 0xD8, 0xFF, 0xE0]) + b'a picture' + bytes([0xFF, 0xD9])


PHOTO_GAP_S = 10.5  # CamCameras::PHOTO_GAP_MS, and a little more


def sized_jpeg(width, height):
    """A JPEG whose start of frame gives its size, as a camera's stream's picture."""
    return (bytes([0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08]) + height.to_bytes(2, 'big') + width.to_bytes(2, 'big')
            + bytes([0x01, 0x01, 0x11, 0x00, 0xFF, 0xD9]))


class PretendNetIpNvr:
    """The NVR's NetIP as the hub reads it: the login, then its cameras and their names. Each message id the hub sent is
    kept (ids), so a test shows it never sends one that changes the NVR."""

    def __init__(self, cameras, password='nvrpass', clock_ahead=0):
        import socketserver
        import struct
        self.ids, self.cameras, self.password = [], cameras, password
        # Its clock, as far ahead of the PC's as clock_ahead; each channel's recordings ({"BeginTime", "EndTime",
        # "FileName"}, by that clock), its log (each {"Time", "Type", "Data"}, given positions here), and the bodies asked.
        self.clock_ahead, self.recordings, self.log, self.bodies = clock_ahead, {}, [], []
        # Its disk and its channels' state, as StorageInfo and WorkState (1020) give them: sizes in MB as hexadecimal.
        self.storage = [{'PartNumber': 1, 'Partition': [{'NewStartTime': '2026-12-02 13:00:57', 'OldStartTime': '2000-00-00 00:00:00',
                                                         'RemainSpace': '0x00000190', 'Status': 0, 'TotalSpace': '0x000003E8'}]}]
        self.work = {'AlarmState': {'VideoLoss': 0}, 'ChannelState': [{'Record': True}, {'Record': True}]}
        me = self

        def sofia(pw):
            d = hashlib.md5(pw.encode()).digest()
            return ''.join(chr(n + 48 if n < 10 else n + 55 if n < 36 else n + 61) for n in ((d[2 * i] + d[2 * i + 1]) % 62 for i in range(8)))

        class Conn(socketserver.BaseRequestHandler):
            def handle(self):
                while True:
                    head = self.request.recv(20, socket.MSG_WAITALL)
                    if len(head) < 20:
                        return
                    msg, length = struct.unpack('<BBHIIBBHI', head)[7:9]
                    body = json.loads(self.request.recv(length, socket.MSG_WAITALL).rstrip(b'\x00\n') or b'{}')
                    me.ids.append(msg)
                    me.bodies.append(body)
                    if msg == 1452:
                        reply = {'Name': 'OPTimeQuery', 'Ret': 100, 'OPTimeQuery': me.clock_text(time.time())}
                    elif msg == 1440:
                        files = me.recordings.get(body['OPFileQuery']['Channel'] + 1, [])
                        reply = {'Name': 'OPFileQuery', 'Ret': 100, 'OPFileQuery': files} if files else {'Name': '', 'Ret': 119}  # as the real one: no name
                    elif msg == 1442:  # 128 at most an answer, from the position asked, as the real one
                        q = body['OPLogQuery']
                        page = [dict(e, Position=i, User='System') for i, e in enumerate(me.log)
                                if i >= q['LogPosition'] and q['BeginTime'] <= e['Time'] <= q['EndTime']][:128]
                        reply = {'Name': 'OPLogQuery', 'Ret': 100, 'OPLogQuery': page}
                    elif msg == 1020 and body.get('Name') in ('StorageInfo', 'WorkState'):
                        name = body['Name']
                        reply = {'Name': name, 'Ret': 100, name: me.storage if name == 'StorageInfo' else me.work}
                    elif msg == 1000:
                        ok = body.get('PassWord') == sofia(me.password)
                        reply = {'Ret': 100 if ok else 203, 'SessionID': '0x0000002A', 'AliveInterval': 21}
                    elif msg == 1042 and body.get('Name') == 'NetWork.RemoteDeviceV3':
                        reply = {'Name': 'NetWork.RemoteDeviceV3', 'Ret': 100, 'NetWork.RemoteDeviceV3': me.cameras}
                    elif msg == 1042 and body.get('Name') == 'ChannelTitle':  # as the real NVR: titles only by 1048
                        reply = {'Name': 'ChannelTitle', 'Ret': 607}
                    elif msg == 1048 and body.get('Name') == 'ChannelTitle':
                        reply = {'Name': 'ChannelTitle', 'Ret': 100, 'ChannelTitle': ['Gate', 'Garden', 'Shed', 'Hub', 'Off', 'Porch']}
                    else:
                        return  # anything else is a fault in the hub: the connection goes, and the test sees the id
                    data = json.dumps(reply).encode() + b'\n\x00'
                    self.request.sendall(struct.pack('<BBHIIBBHI', 0xFF, 1, 0, 0x2A, 0, 0, 0, msg + 1, len(data)) + data)

        socketserver.ThreadingTCPServer.allow_reuse_address = True
        self.server = socketserver.ThreadingTCPServer((LOCAL, 34567), Conn)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def clock_text(self, t):
        """A time on the PC's clock, as this NVR writes it on its own."""
        return time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(t + self.clock_ahead))

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class PretendCamera:
    """A camera on the network: its ONVIF answers GetProfiles only with its login (WS-Security), and gives snapshot_uri as
    its picture address, empty as camera 12 gives; its picture is at path, behind a Digest or Basic login. With
    capabilities_login, GetCapabilities too needs the login, as the NVR's channel 6 (a GoAhead camera) does; with goahead,
    its picture comes as that camera sends it: "Content-Type:image/jpeg", and the header ended by a bare "\\n\\n".
    With pictures ({path: JPEG}) and profiles ([(token, snapshot_uri)]), it has more than one stream, each at its own
    address."""

    def __init__(self, ip, snapshot_uri='', path='/cgi-bin/snapshot.cgi', login='digest', user='admin', password='campass',
                 capabilities_login=False, goahead=False, pictures=None, profiles=None):
        self.asked, self.wsse_ok = [], []
        pictures = pictures or {path: JPEG}
        profiles = profiles or [('MainStreamToken', snapshot_uri)]
        self.fail = 0  # how many of the next pictures to refuse, as a camera off the network for a moment
        me = self

        class Cam(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def answer(self, code, data=b'', ctype='application/soap+xml', headers=()):
                self.send_response(code)
                for h in headers:
                    self.send_header(*h)
                self.send_header('Content-Type', ctype)
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_POST(self):
                soap = self.rfile.read(int(self.headers['Content-Length'])).decode()
                me.asked.append(self.path)
                nonce, created, sent = (re.search(f'<{t}[^>]*>([^<]*)</{t}>', soap) for t in ('Nonce', 'Created', 'Password'))
                good = all((nonce, created, sent)) and sent.group(1) == base64.b64encode(hashlib.sha1(
                    base64.b64decode(nonce.group(1)) + created.group(1).encode() + password.encode()).digest()).decode()
                refused = b'<s:Envelope><s:Body><s:Fault><s:Code><s:Value>ter:NotAuthorized</s:Value></s:Code></s:Fault></s:Body></s:Envelope>'
                if 'GetCapabilities' in soap:
                    if capabilities_login and not good:
                        return self.answer(400, refused)
                    return self.answer(200, f'<s:Envelope><s:Body><tds:GetCapabilitiesResponse><tt:Media><tt:XAddr>http://{ip}:{me.port}/onvif/Media'
                                       '</tt:XAddr></tt:Media></tds:GetCapabilitiesResponse></s:Body></s:Envelope>'.encode())
                me.wsse_ok.append(good)
                if not good:
                    return self.answer(400, refused)
                if 'GetProfiles' in soap:
                    each = ''.join(f'<trt:Profiles token="{t}" fixed="true"></trt:Profiles>' for t, _ in profiles)
                    return self.answer(200, f'<s:Envelope><s:Body><trt:GetProfilesResponse>{each}</trt:GetProfilesResponse></s:Body></s:Envelope>'.encode())
                for t, uri in profiles:
                    if 'GetSnapshotUri' in soap and f'>{t}<' in soap:
                        uri = uri.replace('{port}', str(me.port))
                        return self.answer(200, f'<s:Envelope><s:Body><trt:GetSnapshotUriResponse><trt:MediaUri><tt:Uri>{uri}</tt:Uri>'
                                           '</trt:MediaUri></trt:GetSnapshotUriResponse></s:Body></s:Envelope>'.encode())
                return self.answer(400)

            def do_GET(self):
                me.asked.append(self.path)
                if self.path not in pictures:
                    return self.answer(404, b'', 'text/plain')
                picture = pictures[self.path]
                if me.fail > 0:
                    me.fail -= 1
                    return self.answer(503, b'', 'text/plain')
                auth = self.headers.get('Authorization', '')
                if login == 'basic':
                    good = auth == 'Basic ' + base64.b64encode(f'{user}:{password}'.encode()).decode()
                    challenge = 'Basic realm="cam"'
                else:
                    p = dict(re.findall(r'(\w+)="?([^",]*)"?', auth))
                    ha1 = hashlib.md5(f'{user}:cam:{password}'.encode()).hexdigest()
                    ha2 = hashlib.md5(f'GET:{self.path}'.encode()).hexdigest()
                    want = hashlib.md5(f'{ha1}:n0nce:{p.get("nc")}:{p.get("cnonce")}:auth:{ha2}'.encode()).hexdigest()
                    good = auth.startswith('Digest ') and p.get('response') == want and p.get('uri') == self.path
                    challenge = 'Digest realm="cam", nonce="n0nce", qop="auth"'
                if not good:
                    return self.answer(401, b'', 'text/plain', [('WWW-Authenticate', challenge)])
                if goahead:  # as the real one, byte for byte but the date
                    self.wfile.write(b'HTTP/1.1 200 OK\r\nServer: GoaHead\r\nContent-Type:image/jpeg\r\nContent-Length:'
                                     + str(len(picture)).encode() + b'\r\nConnection: close\n\n' + picture)
                    self.close_connection = True
                    return
                return self.answer(200, picture, 'image/jpeg')

        self.server = http.server.ThreadingHTTPServer((ip, 0), Cam)
        self.port = self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


@case(pc=True)
def the_nvrs_cameras(s):
    """The NVR's cameras are brought in from the NVR over NetIP, reading only, with their logins, which are never shown;
    Test then finds each one's picture: ONVIF's address when it gives one, else each make's usual one."""
    dahua = PretendCamera('127.0.0.2')  # as camera 12: ONVIF gives no picture address, Dahua's has it
    onvif = PretendCamera('127.0.0.3', snapshot_uri='http://127.0.0.3:{port}/snap.jpg', path='/snap.jpg', login='basic', capabilities_login=True)
    goahead = PretendCamera('127.0.0.6', path='/snapshot.cgi', goahead=True)  # as channel 6's make, when its ONVIF gives no address
    channel = lambda ip, port, on=True: {'Enable': on, 'Decoder': [{'IPAddress': ip, 'Port': port, 'Protocol': 'ONVIF', 'UserName': 'admin', 'PassWord': 'campass'}]}
    nvr = PretendNetIpNvr([channel('127.0.0.2', dahua.port), channel('127.0.0.3', onvif.port), channel('127.0.0.4', 9),
                           channel(LOCAL, 18899), channel('127.0.0.5', 80, on=False), channel('127.0.0.6', goahead.port)])
    api('POST', '/api/nvr', f'ip={LOCAL}')
    cams = lambda: get_json('/api/cameras')
    try:
        check('bringing the cameras in needs the NVR user', api('POST', '/api/cameras/import', 'user=&password=x')[0] == 400)
        api('POST', '/api/cameras/import', 'user=admin&password=wrong')
        refused = poll(cams, lambda k: k['import'] != 'looking')
        check('a wrong NVR password is said', 'refused the login' in refused['import'], refused)
        api('POST', '/api/cameras/import', 'user=admin&password=nvrpass')
        k = poll(cams, lambda k: k['import'] != 'looking')
        names = [(c['channel'], c['name']) for c in k['cameras']]
        check('the cameras come in from the NVR, named as it names them, the hub and those turned off left out',
              k['import'] == 'found' and names == [(1, 'Gate'), (2, 'Garden'), (3, 'Shed'), (6, 'Porch')], k)
        check('the hub sent the NVR only its login and reads, nothing that changes it', set(nvr.ids) == {1000, 1042, 1048}, nvr.ids)
        page = api('GET', '/api/cameras')[1]
        check("the cameras' and the NVR's passwords are never shown", b'campass' not in page and b'nvrpass' not in page and k['nvrPassword'] is True)
        check('nor sent through the file API', api('GET', '/api/file?path=cameras.txt')[0] == 400)

        api('POST', '/api/cameras/test', 'channel=1')
        k = poll(cams, lambda k: not k['busy'], timeout=30)
        first = next(c for c in k['cameras'] if c['channel'] == 1)
        check("a camera whose ONVIF gives no picture address is found at its make's usual one, behind Digest", first['result'] == 'found'
              and first['picture'] and dahua.wsse_ok[:1] == [True] and '/cgi-bin/snapshot.cgi' in dahua.asked, (first, dahua.asked))
        check('and its picture is shown', k['pictureChannel'] == 1 and api('GET', '/api/cameras/picture?channel=1')[1] == JPEG)
        api('POST', '/api/cameras/test', 'channel=2')
        second = next(c for c in poll(cams, lambda k: not k['busy'], timeout=30)['cameras'] if c['channel'] == 2)
        check("a camera's own ONVIF picture address is used, behind Basic, though it answers ONVIF only with its login",
              second['result'] == 'found' and '/snap.jpg' in onvif.asked and api('GET', '/api/cameras/picture?channel=2')[1] == JPEG, (second, onvif.asked))
        api('POST', '/api/cameras/test', 'channel=6')
        sixth = next(c for c in poll(cams, lambda k: not k['busy'], timeout=30)['cameras'] if c['channel'] == 6)
        check('a camera whose picture is at /snapshot.cgi is found there', sixth['result'] == 'found' and '/snapshot.cgi' in goahead.asked, (sixth, goahead.asked))
        api('POST', '/api/cameras/test', 'channel=3')
        third = next(c for c in poll(cams, lambda k: not k['busy'], timeout=60)['cameras'] if c['channel'] == 3)
        check('a camera that gives no picture says so', 'no picture address answered' in third['result'], third)
        check('and the last picture found stays', get_json('/api/cameras')['pictureChannel'] == 6)

        code, sealed = sealed_backup()
        check("a settings backup carries the cameras' logins only sealed", code == 200 and b'campass' not in sealed and b'127.0.0.2' not in sealed)
        api('POST', '/api/cameras/import', 'user=admin&password=')  # the saved password is kept
        k = poll(cams, lambda k: k['import'] != 'looking')
        check('bringing them in again keeps the saved NVR password, and each picture address found', k['import'] == 'found'
              and next(c for c in k['cameras'] if c['channel'] == 1)['picture'], k)
    finally:
        api('POST', '/api/nvr', 'ip=')
        nvr.close()
        dahua.close()
        onvif.close()
        goahead.close()


@case(pc=True)
def a_photo_follows_each_alert(s):
    """A sensor whose camera was brought in from the NVR, and found, sends its picture to Telegram after each alert's
    message: one a camera every 10 seconds, none for an alert from the past, and an alert never waits for it."""
    from e2e_sensors import PretendTelegram, TOKEN
    cam = PretendCamera('127.0.0.2')
    nvr = PretendNetIpNvr([{'Enable': True, 'Decoder': [{'IPAddress': '127.0.0.2', 'Port': cam.port, 'Protocol': 'ONVIF',
                                                          'UserName': 'admin', 'PassWord': 'campass'}]}])
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    path = name(1)
    api('POST', '/api/nvr', f'ip={LOCAL}')
    cams = lambda: get_json('/api/cameras')
    try:
        api('POST', '/api/webhook', f'alerts=1&problems=1&tgtoken={urllib.parse.quote(TOKEN)}&tgchat=111')
        api('POST', '/api/cameras/import', 'user=admin&password=nvrpass')
        poll(cams, lambda k: k['import'] != 'looking')
        api('POST', '/api/cameras/test', 'channel=1')
        poll(cams, lambda k: not k['busy'], timeout=30)
        check('a sensor can take a camera brought in from the NVR', api('POST', f'/api/sensor-settings?path={path}', 'camera=Gate')[0] == 200)
        before = len(tg.sent())
        cam.fail = 1  # its first try fails: the hub tries again a few seconds later
        get(f'/sensor?{sid(1)}')
        got = wait_until(lambda: tg.photos(), timeout=20)
        photo = tg.photos()[0] if got else {}
        check("the camera's picture follows the alert's message", tg.sent()[before:] and photo.get('photo') == JPEG and photo.get('chat_id') == '111'
              and photo.get('caption', '').startswith('📷 Gate, when '), {k: v for k, v in photo.items() if k != 'photo'})
        check('a camera that failed the first try is tried again', cam.fail == 0 and photo.get('photo') == JPEG)
        first_photo = next(i for i, (p, _) in enumerate(tg.asked) if p.endswith('/sendPhoto'))
        first_alert = next(i for i, (p, b) in enumerate(tg.asked) if p.endswith('/sendMessage') and 'Alert' in b.get('text', ''))
        check('after the message, which never waits for it', first_alert < first_photo, [p for p, _ in tg.asked])
        clear(1)
        control('end-alerts')
        get(f'/sensor?{sid(1)}')
        time.sleep(2)
        check('a second alert within 10 seconds sends no second photo', len(tg.photos()) == 1, len(tg.photos()))
        clear(1)
        control('end-alerts')
        time.sleep(9)
        get(f'/sensor?{sid(1)}&age=600')  # an alert from the past, played back
        time.sleep(3)
        check('an alert from the past sends no photo, as one now would not show it', len(tg.photos()) == 1, len(tg.photos()))
        control('end-alerts')
        control('forget-waiting')
        cam.close()  # the camera gone: the alert still goes, and the page says why there was no photo
        before = len(tg.sent())
        get(f'/sensor?{sid(1)}')
        check('with the camera gone, the alert still goes at once', wait_until(lambda: len(tg.sent()) > before, timeout=10))
        missing = poll(cams, lambda k: k['photo'] != 'sent', timeout=30)
        check('and the page says the camera gave no photo', missing['photo'] == 'could not reach the camera', missing)
        clear(1)
    finally:
        control('end-alerts')
        control('telegram-port 0')
        api('POST', f'/api/sensor-settings?path={path}', '')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        api('POST', '/api/nvr', 'ip=')
        nvr.close()
        tg.close()
        cam.close()


@case(pc=True)
def a_photo_comes_from_the_stream_chosen(s):
    """Test finds a camera's main stream and its sub-stream at their own addresses, ONVIF's for each profile, by the size
    of each one's picture; each sensor then chooses which its photo comes from, the main stream unless it says."""
    from e2e_sensors import PretendTelegram, TOKEN
    main, sub = sized_jpeg(1920, 1080), sized_jpeg(640, 360)
    uri = 'http://127.0.0.2:{port}'
    cam = PretendCamera('127.0.0.2', pictures={'/main.jpg': main, '/sub.jpg': sub},
                        profiles=[('Profile_1', uri + '/main.jpg'), ('Profile_2', uri + '/sub.jpg')])
    nvr = PretendNetIpNvr([{'Enable': True, 'Decoder': [{'IPAddress': '127.0.0.2', 'Port': cam.port, 'Protocol': 'ONVIF',
                                                          'UserName': 'admin', 'PassWord': 'campass'}]}])
    tg = PretendTelegram()
    control(f'telegram-port {tg.port}')
    path = name(1)
    api('POST', '/api/nvr', f'ip={LOCAL}')
    cams = lambda: get_json('/api/cameras')
    try:
        begun = time.time()  # an earlier test's last photo was asked before this
        api('POST', '/api/webhook', f'alerts=1&problems=1&tgtoken={urllib.parse.quote(TOKEN)}&tgchat=111')
        # An earlier test's photo may still be tried again, from a camera now gone, so the hub is busy a while; and that
        # camera's photo was asked for within the gap.
        check('the cameras come in', wait_until(lambda: api('POST', '/api/cameras/import', 'user=admin&password=nvrpass')[0] == 200, timeout=30, step=0.5))
        poll(cams, lambda k: k['import'] != 'looking')
        check('and its test starts', wait_until(lambda: api('POST', '/api/cameras/test', 'channel=1')[0] == 200, timeout=30, step=0.5))
        gate = poll(cams, lambda k: not k['busy'], timeout=60)['cameras'][0]
        check("Test finds the camera's main stream and its sub-stream, each by its picture's size", gate['result'] == 'found'
              and gate['mainSize'] == '1920x1080' and gate['subStream'] and gate['subSize'] == '640x360', (gate, cam.asked))
        check('and the page shows the larger', api('GET', '/api/cameras/picture?channel=1')[1] == main)
        check('a sensor refuses a stream that is neither', api('POST', f'/api/sensor-settings?path={path}', 'camera=Gate&stream=third')[0] == 400)
        check('a sensor can choose the sub-stream', api('POST', f'/api/sensor-settings?path={path}', 'camera=Gate&stream=sub')[0] == 200)
        time.sleep(max(0, PHOTO_GAP_S - (time.time() - begun)))
        got = lambda after, picture: [p for p in tg.photos()[after:] if p.get('photo') == picture]
        before = len(tg.photos())  # and any of that earlier photo's tries again, now from this camera, are passed by
        get(f'/sensor?{sid(1)}')
        check("its photo is the sub-stream's", wait_until(lambda: got(before, sub), timeout=20))
        clear(1)
        control('end-alerts')
        api('POST', f'/api/sensor-settings?path={path}', 'camera=Gate')  # no stream: the main one
        time.sleep(PHOTO_GAP_S)
        before = len(tg.photos())
        get(f'/sensor?{sid(1)}')
        check("left unchosen, it is the main stream's", wait_until(lambda: got(before, main), timeout=20), len(tg.photos()))
        clear(1)
    finally:
        control('end-alerts')
        control('telegram-port 0')
        api('POST', f'/api/sensor-settings?path={path}', '')
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1&tgforget=1&tgchat=')
        api('POST', '/api/nvr', 'ip=')
        nvr.close()
        tg.close()
        cam.close()


@case(pc=True)
def the_timeline(s):
    """The Timeline: each sensor that fired over a span, oldest first by when it happened, a past one where it happened
    though heard later; and what the NVR has then: each camera's recordings and the motion its log noted, read by its own
    clock and matched to the hub's, a page of its log at a time, reading only."""
    import calendar
    secs = lambda iso: calendar.timegm(time.strptime(iso, '%Y-%m-%dT%H:%M:%SZ'))
    start = int(time.time())
    try:
        get(f'/sensor?{sid(1)}')
        clear(1)
        get(f'/sensor?{sid(2)}&age=1000')  # a past one, heard now: it happened 1000 s ago
        control('end-alerts')
        end = int(time.time()) + 5
        t = poll(lambda: get_json(f'/api/timeline?from={start - 1005}&to={end}'), lambda t: not t['reading'], timeout=30)
        # Only these two: earlier tests fired the same sensors, at other times.
        mine = [x for x in t['steps'] if x['sensor'] in (name(1), name(2)) and (secs(x['at']) >= start or abs(secs(x['at']) - (start - 1000)) <= 5)]
        check('the activations come oldest first, by when each happened', [x['sensor'] for x in mine] == [name(2), name(1)], t)
        check('a past one where it happened, though heard later', mine and abs(secs(mine[0]['at']) - (start - 1000)) <= 3, mine)
        check('a clear is not an activation', len([x for x in mine if x['sensor'] == name(1)]) == 1, mine)
        check('a span too long is refused', api('GET', f'/api/timeline?from={end - 8 * 86400}&to={end}')[0] == 400)
        check('as is one without its times', api('GET', '/api/timeline?from=&to=')[0] == 400)
    finally:
        control('end-alerts')
        control('forget-waiting')

    channel = lambda ip: {'Enable': True, 'Decoder': [{'IPAddress': ip, 'Port': 80, 'Protocol': 'ONVIF', 'UserName': 'admin', 'PassWord': 'campass'}]}
    nvr = PretendNetIpNvr([channel('127.0.0.2'), channel(LOCAL)], clock_ahead=30)  # channel 2 is the hub
    now = int(time.time())
    nvr.recordings = {1: [{'BeginTime': nvr.clock_text(now - 3600), 'EndTime': nvr.clock_text(now - 600), 'FileName': '/idea0/d/001/a[R][@1][0].h264'},
                          {'BeginTime': nvr.clock_text(now - 600), 'EndTime': nvr.clock_text(now), 'FileName': '/idea0/d/001/b[M][@2][0].h264'}]}
    nvr.log = ([{'Time': nvr.clock_text(now - 200), 'Type': 'LogIn', 'Data': ''}] * 125 +  # a first page of 128 that is not motion
               [{'Time': nvr.clock_text(now - 50), 'Type': 'EventStart', 'Data': 'MotionDetect,1'},
                {'Time': nvr.clock_text(now - 45), 'Type': 'EventStart', 'Data': 'LossDetect,1'},
                {'Time': nvr.clock_text(now - 40), 'Type': 'EventStop', 'Data': 'MotionDetect,1'},
                {'Time': nvr.clock_text(now - 30), 'Type': 'EventStart', 'Data': 'MotionDetect,2'},
                {'Time': nvr.clock_text(now - 20), 'Type': 'EventStop', 'Data': 'MotionDetect,2'}])
    api('POST', '/api/nvr', f'ip={LOCAL}')
    look = lambda: get_json('/api/timeline/nvr')
    try:
        api('POST', '/api/cameras/import', 'user=admin&password=nvrpass')
        poll(lambda: get_json('/api/cameras'), lambda k: k['import'] != 'looking')
        check('the NVR can be asked for a span of at most 6 hours', api('POST', '/api/timeline/nvr', f'from={now - 7 * 3600}&to={now}&channels=1')[0] == 400)
        check('of its channels by number', api('POST', '/api/timeline/nvr', f'from={now - 300}&to={now}&channels=1,x')[0] == 400)
        del nvr.ids[:], nvr.bodies[:]
        check('what the NVR has over a span is asked for', api('POST', '/api/timeline/nvr', f'from={now - 300}&to={now}&channels=1')[0] == 200)
        k = poll(look, lambda k: k['state'] != 'looking', timeout=30)
        check("it reads the NVR's clock, its recordings and its log, and nothing that changes it",
              k['state'] == 'found' and set(nvr.ids) <= {1000, 1452, 1440, 1442} and 1440 in nvr.ids, (k['state'], nvr.ids))
        check("the NVR's clock, 30 s ahead, is matched to the hub's", k['clockOffset'] in (-31, -30, -29) and k['hubChannel'] == 2, k)
        asked = next(b for i, b in zip(nvr.ids, nvr.bodies) if i == 1440)['OPFileQuery']
        check('it asks for the span by the NVR\'s clock, a minute either side', asked['Channel'] == 0 and abs(
            secs(asked['BeginTime'].replace(' ', 'T') + 'Z') - (now - 360 + 30)) <= 2, asked)
        recs = k['recordings']
        check("each camera's recordings come by the hub's clock, those made for motion marked",
              [(r['channel'], r['motion']) for r in recs] == [(1, False), (1, True)] and abs(secs(recs[1]['end']) - now) <= 2, recs)
        pages = [b['OPLogQuery']['LogPosition'] for i, b in zip(nvr.ids, nvr.bodies) if i == 1442]
        motion = [(m['channel'], m['start'], secs(m['at']) - now) for m in k['motion']]
        check("its log is read a page at a time, and only motion kept", pages == [0, 128] and [m[:2] for m in motion] ==
              [(1, True), (1, False), (2, True), (2, False)] and all(abs(m[2] - d) <= 2 for m, d in zip(motion, (-50, -40, -30, -20))), (pages, motion))
        api('POST', '/api/nvr', 'ip=')
        check('without the NVR address, it says so', api('POST', '/api/timeline/nvr', f'from={now - 300}&to={now}&channels=1')[0] == 400)
    finally:
        api('POST', '/api/nvr', 'ip=')
        nvr.close()


@case(pc=True)
def the_nvr_in_the_daily_check_and_weekly_summary(s):
    """The daily check and the weekly summary read the NVR's own log, disk and channels, reading only: a camera that lost
    its video, one covered, one not recording, the disk, motion by camera, and a restart."""
    channel = lambda ip: {'Enable': True, 'Decoder': [{'IPAddress': ip, 'Port': 80, 'Protocol': 'ONVIF', 'UserName': 'admin', 'PassWord': 'campass'}]}
    nvr = PretendNetIpNvr([channel('127.0.0.2'), channel('127.0.0.3'), channel(LOCAL)], clock_ahead=30)  # channel 3 is the hub
    now = int(time.time())
    nvr.log = ([{'Time': nvr.clock_text(now - 7000), 'Type': 'LogIn', 'Data': ''}] * 130 +  # more than a page
               [{'Time': nvr.clock_text(now - 5000), 'Type': 'EventStart', 'Data': 'LossDetect,1'},
                {'Time': nvr.clock_text(now - 3800), 'Type': 'EventStop', 'Data': 'LossDetect,1'},  # 20 minutes without video
                {'Time': nvr.clock_text(now - 3000), 'Type': 'EventStart', 'Data': 'BlindDetect,2'},
                {'Time': nvr.clock_text(now - 2990), 'Type': 'EventStop', 'Data': 'BlindDetect,2'},
                {'Time': nvr.clock_text(now - 2000), 'Type': 'EventStart', 'Data': 'MotionDetect,1'},
                {'Time': nvr.clock_text(now - 1990), 'Type': 'EventStart', 'Data': 'MotionDetect,3'},
                {'Time': nvr.clock_text(now - 1000), 'Type': 'Reboot', 'Data': ''}])
    # Garden's video lost twice with no "back" logged between; its recordings show it came back after 5 minutes.
    nvr.log[130:130] = [{'Time': nvr.clock_text(now - 6000), 'Type': 'EventStart', 'Data': 'LossDetect,2'},
                        {'Time': nvr.clock_text(now - 5400), 'Type': 'EventStart', 'Data': 'LossDetect,2'},
                        {'Time': nvr.clock_text(now - 5300), 'Type': 'EventStop', 'Data': 'LossDetect,2'}]
    nvr.recordings = {2: [{'BeginTime': nvr.clock_text(now - 5700), 'EndTime': nvr.clock_text(now - 5400), 'FileName': '/idea0/d/002/a[R][@1][0].h264'}]}
    nvr.work = {'AlarmState': {'VideoLoss': 0}, 'ChannelState': [{'Record': True}, {'Record': False}, {'Record': True}]}
    hook = HookCatcher()
    sent = lambda event: [m for m in (json.loads(b) for _, b in list(hook.received) if b.startswith(b'{')) if m.get('event') == event]
    api('POST', '/api/nvr', f'ip={LOCAL}')
    try:
        api('POST', '/api/cameras/import', 'user=admin&password=nvrpass')
        poll(lambda: get_json('/api/cameras'), lambda k: k['import'] != 'looking')
        del nvr.ids[:]
        if time.gmtime().tm_sec > 50:
            time.sleep(11)  # not at the end of a minute, which would be over before the hub looks
        t = time.gmtime()
        api('POST', '/api/webhook', f'url={hook.url}&format=json&alerts=1&problems=1&daily={t.tm_hour * 60 + t.tm_min}')
        daily = wait_until(lambda: sent('daily check'), timeout=30)
        said = daily[0].get('nvr', '') if daily else ''
        check("the daily check says what is wrong at the NVR", said.startswith('📹 NVR\n') and '• Not recording: Garden' in said
              and 'Gate, 1 time, 20 min in all' in said and '• Covered: Garden, 1 time, 1 min in all' in said
              and '• Restarted 1 time' in said and said in daily[0]['message'], daily)
        check("reading the NVR's log a page at a time, its disk and its channels, and nothing that changes it",
              set(nvr.ids) <= {1000, 1452, 1442, 1440, 1020} and nvr.ids.count(1442) == 2 and nvr.ids.count(1020) == 2, nvr.ids)
        check('and where video was lost twice with no "back" between, the recordings between, to see when it came back',
              nvr.ids.count(1440) == 1 and 'Garden, 2' not in said, nvr.ids)
        api('POST', '/api/webhook', f'url={hook.url}&format=json&alerts=1&problems=1')
        count = len(sent('weekly summary'))
        check('a weekly summary can be sent now', api('POST', '/api/webhook/weekly', 'x=1')[0] == 200)
        weekly = wait_until(lambda: sent('weekly summary')[count:], timeout=30)
        said = weekly[0].get('nvr', '') if weekly else ''
        check('the weekly summary gives the disk, how far back it records, and motion by camera, not the hub',
              said.startswith('📹 NVR\n• Disk 40% free, recordings for the last ') and '• Motion: Gate (1)' in said
              and 'Hub (' not in said and 'Video lost' in said, said)
        check('Garden lost its video twice, 5 minutes and then 2, as its recordings show', 'Garden, 2 times, 7 min in all' in said, said)
        nvr.ids.clear()
        nvr.close()  # the NVR gone: the summary says it could not be read, and still goes
        count = len(sent('weekly summary'))
        api('POST', '/api/webhook/weekly', 'x=1')
        later = wait_until(lambda: sent('weekly summary')[count:], timeout=60)
        check('with the NVR away, the summary still goes, and says it could not be read',
              later and later[0].get('nvr', '') == '📹 The NVR could not be read: could not reach the NVR', later)
    finally:
        api('POST', '/api/webhook', 'url=&alerts=1&problems=1')
        api('POST', '/api/nvr', 'ip=')
        try:
            nvr.close()
        except Exception:
            pass
        hook.server.shutdown()


@case(pc=True)
def the_timeline_says_which_sensors_were_silent(s):
    """A sensor that goes silent and reports again is logged "heard again"; the Timeline gives when each sensor was
    silent, so the page can mark those that could not have seen anything."""
    import calendar
    secs = lambda iso: calendar.timegm(time.strptime(iso, '%Y-%m-%dT%H:%M:%SZ'))
    s.restart('1500')  # silent after 1.5 s without a report
    try:
        wait_until(lambda: any(e['kind'] == 1 and e['sensor'] == name(2) for e in json.loads(get('/events')[1])), timeout=15)
        back = int(time.time())
        get(f'/sensor?{sid(1)}')  # sensor 1 is heard again; sensor 2 stays silent
        control('end-alerts')
        events = json.loads(get('/events')[1])
        check('a silent sensor reporting again is logged "heard again"',
              any(e['kind'] == 30 and e['sensor'] == name(1) and e['event'] == 'heard again' for e in events), [e['event'] for e in events[:6]])
        t = poll(lambda: get_json(f'/api/timeline?from={back - 60}&to={back + 60}'), lambda t: not t['reading'], timeout=30)
        by = {}
        for p in t['silent']:
            by.setdefault(p['sensor'], []).append(p)
        one, two = by.get(name(1), []), by.get(name(2), [])
        check('the one heard again was silent until then', len(one) == 1 and one[0]['to'] and abs(secs(one[0]['to']) - back) <= 2, one)
        check('the one still silent is silent still', len(two) == 1 and two[0]['to'] is None, two)
        check('and its silence began its silent time after it was last heard', two and two[0]['from'] and secs(two[0]['from']) <= back, two)
    finally:
        control('end-alerts')
        s.restart()
