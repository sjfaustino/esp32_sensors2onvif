"""Pairing a node, and what a paired node gets from the hub: sealed messages, settings, the time, a walk test, proof that it is
there, restart and battery reports, firmware updates and its hardware. Each test pairs a node of its own."""
from e2e_common import *  # noqa: F401,F403  (the helpers every part shares)
import e2e_common as common
from s2o_seal import open_sealed, seal  # made here independently of the firmware

HUB_PAIRING_KEY = 'a8abababababababababababababababababababababababababababababab6b'  # the PC build's, in host_main.cpp
SHARED_KEY = b'test-espnow-key-0123456789'  # the PC build's key for nodes that are not paired


def raw(key):
    from cryptography.hazmat.primitives import serialization
    return key.public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def fingerprint(public):
    h = hashlib.sha1(public).hexdigest().upper()
    return f'{h[0:4]}-{h[4:8]}-{h[8:12]}-{h[12:16]}'


def hub_public():
    from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey
    return raw(X25519PrivateKey.from_private_bytes(bytes.fromhex(HUB_PAIRING_KEY)).public_key())


def hardware(number, sensor, sensor_pin, tamper_pin, battery_pin, cell):
    return number.to_bytes(4, 'little') + bytes([sensor, sensor_pin, tamper_pin, battery_pin, cell])


_next_node = [0x60]


class PairedNode:
    """A node of the test's own, played here with real X25519 keys: paired, approved, and saying what it is, as a node
    does when it first starts. It numbers its own reports and keeps the number the hub last asked it to send back, so a
    test never counts for it. close() deletes its folder."""

    def __init__(self, inputs=2):
        from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
        n = _next_node[0]
        _next_node[0] += 1
        self.mac, self.folder = f'0200000000{n:02x}', f'02-00-00-00-00-{n:02X}'
        private = X25519PrivateKey.generate()
        self.public = raw(private.public_key())
        self.hello = bytes([4, inputs]) + self.public
        api('POST', '/api/pairing/open', 'x=1')
        self.say(self.hello)
        shown = next((w['fingerprint'] for w in get_json('/api/pairing')['waiting'] if w['mac'] == self.folder), '')
        approved = api('POST', '/api/pairing/approve', f'mac={self.folder}&fingerprint={shown}')[0]
        api('POST', '/api/pairing/close', 'x=1')
        if approved != 200:
            raise ValueError(f'the test node {self.folder} could not be paired: HTTP {approved}')
        theirs = hub_public()
        self.key = hmac.new(private.exchange(X25519PublicKey.from_public_bytes(theirs)), b'sensors2onvif node key' + theirs + self.public,
                            hashlib.sha1).digest()
        self.counter = 0
        self.fresh = 0  # the number from the hub's last confirmation, which proves the next report is not played back
        self.say(self.info())

    def close(self):
        api('DELETE', f'/api/file?path={self.folder}')

    def say(self, data, sender=None):
        """Sends a message as the node, and returns the hub's immediate answer as (to, bytes), or None."""
        control('last-sent')
        control(f'radio-raw {sender or self.mac} {data.hex()}')
        sent = control('last-sent')
        return (sent.split(' ')[0], bytes.fromhex(sent.split(' ')[1])) if sent else None

    def said_all(self, data):
        """Sends a message, and returns every message the hub sent for it."""
        control('all-sent')
        control(f'radio-raw {self.mac} {data.hex()}')
        sent = control('all-sent')
        return [bytes.fromhex(m.split(' ')[1]) for m in sent.split(';')] if sent else []

    def sign(self, data, key=None):
        return hmac.new(key or self.key, bytes.fromhex(self.mac) + data, hashlib.sha1).digest()[:8]

    def report(self, input_number=1, battery=80, key=None, fresh=None, active=True):
        """A report, numbered one past the last, carrying the hub's number unless told otherwise; signed."""
        self.counter += 1
        body = (bytes([2, input_number, 1 if active else 0, battery]) + self.counter.to_bytes(4, 'little') + bytes(4)
                + (self.fresh if fresh is None else fresh).to_bytes(4, 'little') + bytes([0]))
        return body + self.sign(body, key)

    def info(self, every=7200, saving=0, sensor=b'RCWL-0516', version=b'3f2a1b0', key=None, restart=1, restarts=0, response=0xFFFF,
             chip=13, refused=0, hw=b''):
        body = (bytes([6]) + every.to_bytes(4, 'little') + bytes([saving, restart]) + restarts.to_bytes(2, 'little') + response.to_bytes(2, 'little')
                + chip.to_bytes(2, 'little') + refused.to_bytes(4, 'little') + bytes([len(sensor)]) + sensor + bytes([len(version)]) + version + hw)
        return body + self.sign(body, key)

    def confirmation_of(self, answer, sealed=False):
        """The hub's confirmation in an answer, checked as the node checks it; empty if it is not one."""
        data = answer[1] if answer else b''
        if sealed:
            return open_sealed(data, self.key, self.mac, True) or b''
        # 34 bytes, or 35 to a node that takes more, with a second byte of flags
        return data if len(data) in (34, 35) and data[-8:] == self.sign(data[:-8]) else b''

    def keep_fresh(self, body):
        if len(body) >= 26:
            self.fresh = int.from_bytes(body[22:26], 'little')

    def confirmed(self, battery=80):
        """Sends a report as the node does, and returns the confirmation, keeping its number for the next."""
        control('end-alerts')
        body = self.confirmation_of(self.say(self.report(1, battery)))
        self.keep_fresh(body)
        control('end-alerts')
        return body

    def row(self, input_number=1):
        return next((n for n in get_json('/api/espnow')['nodes'] if n['node'] == self.folder and n['input'] == input_number), {})

    def tree(self):
        return next((n for n in get_json('/api/tree')['nodes'] if n['mac'] == self.folder), {})


def with_node(test):
    """The test, given a node of its own, which is deleted afterwards whatever happens."""
    def run(s):
        node = PairedNode()
        try:
            test(s, node)
        finally:
            node.close()
    run.__name__ = test.__name__
    return run


@case(pc=True)
def pairing(s):
    """A node pairs with public keys: this test plays the node, with real X25519 keys."""
    from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
    mac, folder = '020000000055', '02-00-00-00-00-55'
    private = X25519PrivateKey.generate()
    node_public = raw(private.public_key())
    hello = bytes([4, 2]) + node_public

    def say(data, sender=mac):
        control('last-sent')
        control(f'radio-raw {sender} {data.hex()}')
        sent = control('last-sent')
        return (sent.split(' ')[0], bytes.fromhex(sent.split(' ')[1])) if sent else None

    def signed(key, data):
        return hmac.new(key, bytes.fromhex(mac) + data, hashlib.sha1).digest()[:8]

    def report(input_number, counter, key):
        body = bytes([2, input_number, 1, 80]) + counter.to_bytes(4, 'little') + bytes(9)
        return body + signed(key, body)

    def row(input_number):
        return next((n for n in get_json('/api/espnow')['nodes'] if n['node'] == folder and n['input'] == input_number), {})

    try:
        check('a hello while pairing is closed gets no answer', say(hello) is None)
        check('opening pairing needs the web password', api('POST', '/api/pairing/open', 'x=1', auth=False)[0] == 401)
        check('pairing can be opened', api('POST', '/api/pairing/open', 'x=1')[0] == 200)
        answer = say(hello)
        to, data = answer or ('', b'')
        theirs = hub_public()
        check("a hello while pairing is open is answered: waiting, with the channel and the hub's public key",
              to == mac and len(data) == 43 and data[:3] == bytes([5, 0, 6]) and data[3:35] == theirs and data[35:] == bytes(8), answer)
        page = get_json('/api/pairing')
        waiting = [w for w in page['waiting'] if w['mac'] == folder]
        check("the node waits for approval, shown with its key's fingerprint", waiting and waiting[0]['fingerprint'] == fingerprint(node_public) and waiting[0]['inputs'] == 2, page)
        check("the page shows the hub's fingerprint", page['hub'] == fingerprint(theirs) and page['open'] > 100, page)
        check('a report before approval is ignored', say(report(1, 1, b'anything')) is None and not row(1))
        check('approval needs the web password', api('POST', '/api/pairing/approve', f'mac={folder}', auth=False)[0] == 401)
        # The key approved is the one whose fingerprint was checked: another sent from the node's address meanwhile, as
        # anyone in range could, takes the waiting one's place, and approving the fingerprint that was shown is refused.
        shown = waiting[0]['fingerprint'] if waiting else ''
        say(bytes([4, 2]) + raw(X25519PrivateKey.generate().public_key()))
        check("a stranger's key sent from the node's address is not approved with the fingerprint that was checked",
              api('POST', '/api/pairing/approve', f'mac={folder}&fingerprint={shown}')[0] == 409)
        check('nor without a fingerprint', api('POST', '/api/pairing/approve', f'mac={folder}')[0] == 409)
        say(hello)  # the node's own hello again
        check('the node can be approved, by the fingerprint that was checked', api('POST', '/api/pairing/approve', f'mac={folder}&fingerprint={shown}')[0] == 200)
        added = next((n for n in get_json('/api/tree')['nodes'] if n['mac'] == folder), {})
        check('approval adds the node and its sensors, paired', added.get('paired') is True and [x['input'] for x in added.get('sensors', [])] == [1, 2], added)
        check('and it leaves the waiting list', not [w for w in get_json('/api/pairing')['waiting'] if w['mac'] == folder])

        key = hmac.new(private.exchange(X25519PublicKey.from_public_bytes(theirs)), b'sensors2onvif node key' + theirs + node_public, hashlib.sha1).digest()
        to, data = say(hello) or ('', b'')
        check("once approved, the hello is answered as paired, signed with the node's own key", len(data) == 43 and data[1] == 1 and data[35:] == signed(key, data[:35]), data.hex())

        control('last-sent')
        control(f'radio-raw {mac} {report(1, 7, key).hex()}')
        check("a report signed with the node's own key is accepted", f'{folder}/1' in status()['active'], status())
        sent = wait_until(lambda: control('last-sent'))
        confirmation = bytes.fromhex(sent.split(' ')[1]) if ' ' in sent else b''
        check("and confirmed, signed with the node's own key", sent.startswith(mac + ' ') and len(confirmation) == 34 and confirmation[:7] == bytes([3, 1, 1]) + (7).to_bytes(4, 'little')
              and confirmation[26:] == signed(key, confirmation[:26]), sent)
        hub_time = int.from_bytes(confirmation[7:11], 'little')
        check("the confirmation carries the hub's time, for the node's clock", abs(hub_time - time.time()) < 5, hub_time)
        check('and nothing set for the node yet', confirmation[11:21] == bytes(10), confirmation.hex())
        check("a paired node's first report, without the hub's number, is asked to prove the node is there", confirmation[21] == 2 | 32
              and int.from_bytes(confirmation[22:26], 'little') != 0, confirmation.hex())
        control('end-alerts')
        control(f'radio-raw {mac} {report(2, 8, SHARED_KEY).hex()}')
        check("a paired node's report signed with the shared key is refused", row(2).get('refusal') == 'wrong signature', row(2))
        check('the Nodes and pairing page shows the node has its own key', row(1).get('paired') is True)

        other = raw(X25519PrivateKey.generate().public_key())
        api('POST', '/api/pairing/close', 'x=1')
        check('a hello with a different key outside pairing gets no answer', say(bytes([4, 2]) + other) is None)
        api('POST', '/api/pairing/open', 'x=1')
        say(bytes([4, 1]) + other, '020000000056')
        check('another node can be rejected', api('POST', '/api/pairing/reject', 'mac=02-00-00-00-00-56')[0] == 200
              and not get_json('/api/pairing')['waiting'])
        check('approving a node that is not waiting is refused', api('POST', '/api/pairing/approve', 'mac=02-00-00-00-00-56')[0] == 409)
    finally:
        api('POST', '/api/pairing/close', 'x=1')
        api('DELETE', f'/api/file?path={folder}')


@case(pc=True)
@with_node
def node_info(s, node):
    """What a node says of itself: how often it reports, its sensor, firmware, chip and why it last started."""
    row = node.row()  # what it said when it started
    check("the node's info shows on the Nodes and pairing page, for each of its sensors",
          (row.get('every'), row.get('sensor'), row.get('version'), row.get('saving')) == (7200, 'RCWL-0516', '3f2a1b0', False) and node.row(2).get('sensor') == 'RCWL-0516', row)
    check('its silent time follows from how often it reports', row.get('silentAfter') == 7200 + 1800, row)
    check('the Sensors page shows both', (node.tree().get('every'), node.tree().get('autoSilent')) == (7200, 9000), node.tree())
    check('it is kept in the node folder', api('GET', f'/api/file?path={node.folder}/node.txt')
          == (200, b'said.every=7200\nsaid.saving=0\nsaid.restart=1\nsaid.restarts=0\nsaid.chip=13\nsaid.refused=0\nsaid.sensor=RCWL-0516\nsaid.version=3f2a1b0\n'))
    check('with its chip and why it last started', (row.get('chip'), row.get('restart'), row.get('restarts'), row.get('restartFault')) == ('ESP32-C6', 'power on', 0, False), row)
    node.say(node.info(6 * 3600, 1))
    check('a node saving its battery reports less often, and the silent time follows', (node.row().get('saving'), node.row().get('silentAfter')) == (True, 6 * 3600 + 5400), node.row())
    api('POST', f'/api/node-settings?path={node.folder}', 'silent=600')
    check("the node's own setting comes first", node.row().get('silentAfter') == 600 and node.tree().get('autoSilent') == 6 * 3600 + 5400, node.row())
    api('POST', f'/api/node-settings?path={node.folder}', 'silent=')
    check('and emptied, the node is followed again', node.row().get('silentAfter') == 6 * 3600 + 5400, node.row())
    node.say(node.info(60, 0, b'forged', b'x', SHARED_KEY))
    check('info signed with the wrong key is refused', node.row().get('sensor') == 'RCWL-0516' and node.row().get('refusal') == 'wrong signature', node.row())
    node.say(node.info(60, 0, b'bad\nline', b'x'))
    check('info with a line break in its text is ignored', node.row().get('sensor') == 'RCWL-0516', node.row())


@case(pc=True)
def a_node_that_has_said_nothing(s):
    """Before a node says how often it reports, the hub takes it as silent after its default of 3 hours."""
    node = PairedNode.__new__(PairedNode)
    # Paired by hand, without the info a node sends when it starts.
    from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey
    n = _next_node[0]
    _next_node[0] += 1
    node.mac, node.folder = f'0200000000{n:02x}', f'02-00-00-00-00-{n:02X}'
    node.public = raw(X25519PrivateKey.generate().public_key())
    try:
        api('POST', '/api/pairing/open', 'x=1')
        node.say(bytes([4, 1]) + node.public)
        shown = next((w['fingerprint'] for w in get_json('/api/pairing')['waiting'] if w['mac'] == node.folder), '')
        api('POST', '/api/pairing/approve', f'mac={node.folder}&fingerprint={shown}')
        check('before it says how often it reports, the node is silent after the default', node.row().get('silentAfter') == 3 * 3600, node.row())
    finally:
        api('POST', '/api/pairing/close', 'x=1')
        node.close()


@case(pc=True)
@with_node
def a_report_played_back(s, node):
    """A recorded report played back still raises its alert, as a false alert is better than a missed one, but does not
    show the node is there, and its battery reading is not taken."""
    first = node.confirmed()
    check('a report without the number is asked for proof', first[21] & 2 == 2, first.hex())
    recorded = node.report(1, 33)
    control('end-alerts')
    body = node.confirmation_of(node.say(recorded))
    node.keep_fresh(body)
    check('a report with the number is taken as the node being there, and asks for nothing more', body[21] & 2 == 0 and node.row().get('battery') == 33, (body.hex(), node.row()))
    node.confirmed()
    node.confirmed()
    control('end-alerts')
    body = node.confirmation_of(node.say(recorded))
    check('the same report played back later raises its alert', f'{node.folder}/1' in status()['active'], status())
    check('but it is asked for proof, and its battery reading is not taken', body[21] & 2 == 2 and node.row().get('battery') == 80, (body.hex(), node.row()))
    battery = api('GET', f'/api/file?path={node.folder}/battery.txt')
    check('the reading that was taken is kept in the node folder, for the forecast', battery[0] == 200 and battery[1].decode().split()[-1] == '33', battery)
    check('one reading is not enough for a forecast', node.row().get('daysLeft') is None, node.row())


@case(pc=True)
@with_node
def sealed_messages(s, node):
    """Sealed, what a report says is hidden, and so is the confirmation, which repeats it."""
    plain = node.report()[:-8]
    sealed = seal(plain, node.key, node.mac, 0xABCD0001)
    check('a sealed report hides the input, state and battery', plain[1:4] not in sealed[5:-8])
    control('end-alerts')
    answer = node.say(sealed)
    body = node.confirmation_of(answer, True)
    node.keep_fresh(body)
    check('a sealed report is accepted, and confirmed sealed', f'{node.folder}/1' in status()['active'] and body[:7] == bytes([3, 1, 1]) + plain[4:8], (answer, body))
    check('the Nodes and pairing page shows it was sealed', node.row().get('sealed') is True, node.row())
    check('a confirmation to a node sealing in the present form is in that form', answer and answer[1][:1] == bytes([12]), answer)
    forged = bytearray(seal(plain, node.key, node.mac, 0xABCD0002))
    forged[7] ^= 1
    control('end-alerts')
    check('a sealed report that was changed on the way is refused', node.say(bytes(forged)) is None and node.row().get('refusal') == 'wrong signature', node.row())
    check('a sealed report signed with the shared key is refused', node.say(seal(node.report()[:-8], SHARED_KEY, node.mac, 3)) is None)
    check('only a report or node info is taken sealed', node.say(seal(bytes([4, 1]) + bytes(32), node.key, node.mac, 4)) is None)
    node.say(seal(node.info(response=240)[:-8], node.key, node.mac, 5))
    check('sealed node info is read too, with how long the last alert took', node.row().get('responseMs') == 240, node.row())
    # The older sealed form, 7, from node firmware before v0.2.0, is no longer taken.
    control('end-alerts')
    old = bytes([7]) + (0xABCD0010).to_bytes(4, 'little') + node.report()[:-8] + bytes(8)
    check('a message in the older sealed form is ignored', node.say(old) is None)


@case(pc=True)
@with_node
def node_settings_reach_the_node(s, node):
    """The report and repeat times set for a node reach it with each confirmation."""
    check('the report and repeat times can be set for the node', api('POST', f'/api/node-settings?path={node.folder}', 'every=3600&repeat=30')[0] == 200)
    check('a report time below a minute is refused', api('POST', f'/api/node-settings?path={node.folder}', 'every=30')[0] == 400)
    check('the Sensors page shows them', (node.tree().get('reportEvery'), node.tree().get('repeat')) == (3600, 30), node.tree())
    body = node.confirmed()
    check('they reach the node with its next confirmation', int.from_bytes(body[11:15], 'little') == 3600, body.hex())
    check("the repeat is kept below the sensor's alert time, so the alert does not lapse between repeats", int.from_bytes(body[15:17], 'little') == HOLD_MS // 1000 - 1, body.hex())


@case(pc=True)
@with_node
def node_walk_test(s, node):
    """A walk test, which the node learns of with the confirmation of its next alert."""
    check('a walk test can be started for a node', api('POST', f'/api/walk-test?path={node.folder}', 'go=1')[0] == 200)
    check('a walk test for a node that does not exist is refused', api('POST', '/api/walk-test?path=02-00-00-00-00-77', 'go=1')[0] == 404)
    body = node.confirmed()
    until, now_hub = int.from_bytes(body[17:21], 'little'), int.from_bytes(body[7:11], 'little')
    check("the confirmation says when the walk test ends, on the hub's time", 590 <= until - now_hub <= 600, (until, now_hub))
    check('the Sensors page shows it running', 0 < node.tree().get('walkLeft', 0) <= 600, node.tree())
    api('POST', f'/api/walk-test?path={node.folder}', 'stop=1')
    check('and it can be stopped', node.confirmed()[17:21] == bytes(4))


@case(pc=True)
@with_node
def node_restarts(s, node):
    """A restart for a fault shows a node failing before it goes silent."""
    node.say(node.info(restart=6, restarts=1))
    row = node.row()
    check('a node that restarted by a brownout is shown so', (row.get('restart'), row.get('restarts'), row.get('restartFault')) == ('brownout', 1, True), row)

    def logged():
        return sum(e['event'] == 'node restarted by a fault' and e['sensor'] == f'{node.folder}/1' for e in event_list())
    check('and logged', logged() == 1, event_list()[:3])
    node.say(node.info(restart=6, restarts=1))
    check('the same restart is logged once', logged() == 1)
    check("its row counts it among the day's restarts for a fault", node.row().get('faultsToday') == 1, node.row())
    check('and the Overview counts the node as restarting', get_json('/api/overview')['nodes'].get('restarting', 0) >= 1,
          get_json('/api/overview')['nodes'])
    node.say(node.info(restart=6, restarts=2))
    check('another counts again', node.row().get('faultsToday') == 2, node.row())


@case(pc=True)
@with_node
def node_placing(s, node):
    """Placing a node: its confirmations ask it to report again in 2 s, for 5 minutes or until stopped, and its row
    shows how long is left. Every confirmation says the hub reads how many sends an alert took."""
    body = node.confirmed()
    check('every confirmation says the hub reads the sends', body[21] & 32 == 32 and body[21] & 8 == 0, body.hex())
    check('placing a node that does not exist is refused', api('POST', '/api/place-node?path=02-00-00-00-00-77', 'go=1')[0] == 404)
    check('a node can be placed', api('POST', f'/api/place-node?path={node.folder}', 'go=1')[0] == 200)
    check('its next confirmation asks it to report again shortly', node.confirmed()[21] & 8 == 8)
    check('and its row says for how long', 290 <= node.row().get('placingS', 0) <= 300, node.row())
    api('POST', f'/api/place-node?path={node.folder}', 'stop=1')
    check('stopped, it is asked no more', node.confirmed()[21] & 8 == 0 and node.row().get('placingS') is None, node.row())


@case(pc=True)
@with_node
def node_finding(s, node):
    """Finding a node: the confirmation of its next report asks it to blink, until a report carries the number that
    came with that confirmation, which shows the node got it."""
    node.confirmed()
    check('finding a node that does not exist is refused', api('POST', '/api/find-node?path=02-00-00-00-00-77', 'go=1')[0] == 404)
    check('a node can be asked to blink', api('POST', f'/api/find-node?path={node.folder}', 'go=1')[0] == 200)
    check('its row says it is asked', node.row().get('finding') is True and node.row().get('foundAgo') is None, node.row())
    control('end-alerts')
    lost = node.confirmation_of(node.say(node.report(1)))  # its number never reaches the node, as if this was lost
    check('the confirmation asks it to blink', lost[21] & 16 == 16, lost.hex())
    check('a report without the number from that confirmation is asked again', node.confirmed()[21] & 16 == 16)
    check('one with it shows the node blinked: asked no more', node.confirmed()[21] & 16 == 0)
    row = node.row()
    check('and its row says when', row.get('finding') is False and 0 <= row.get('foundAgo', -1) <= 5, row)
    api('POST', f'/api/find-node?path={node.folder}', 'go=1')
    node.confirmed()  # asks it to blink; the info it sends after blinking carries that confirmation's number
    node.say(node.info(hw=hardware(0, 1, 2, 255, 255, 0) + node.fresh.to_bytes(4, 'little')))
    check('the info after blinking shows it blinked, before its next report', node.row().get('finding') is False, node.row())
    api('POST', f'/api/find-node?path={node.folder}', 'go=1')
    api('POST', f'/api/find-node?path={node.folder}', 'stop=1')
    check('an ask taken back is not sent', node.confirmed()[21] & 16 == 0 and node.row().get('finding') is False)


@case(pc=True)
@with_node
def node_alert_times(s, node):
    """How long each alert took to reach the hub, and in how many sends, from the info that follows it: the slowest of
    the past week is kept, and info with no alert before it adds nothing."""
    node.confirmed()  # for the hub's number, which the info must carry
    hw = hardware(0, 1, 2, 255, 255, 0)

    def info_after(ms, sends):
        return node.info(response=ms, hw=hw + node.fresh.to_bytes(4, 'little') + bytes([sends, 0, 0]))  # the extras: sends, lost
    node.confirmed()  # an alert
    node.say(info_after(2400, 3))
    row = node.row()
    check('after an alert, its time and sends are shown', (row.get('responseMs'), row.get('sends')) == (2400, 3), row)
    check('and kept as the slowest of the week, resent', (row.get('slowestMs'), row.get('slowestSends'), row.get('alertsResent')) == (2400, 3, 1), row)
    node.say(info_after(5000, 9))  # no alert since
    row = node.row()
    check('info with no alert before it adds no alert time', (row.get('slowestMs'), row.get('alertsResent')) == (2400, 1), row)
    node.confirmed()
    node.say(info_after(300, 1))
    row = node.row()
    check('a quicker one after it leaves the slowest as it was', (row.get('responseMs'), row.get('slowestMs'), row.get('alertsResent')) == (300, 2400, 1), row)


@case(pc=True)
@with_node
def node_lost_alerts_and_long_range(s, node):
    """Alerts a node lost when its power went, from its info's extras, shown and sent once each time they go up; and Long
    Range, set under its Node settings, which the hub's radio then hears, and in which it answers the node once the node
    says it sends so."""
    node.confirmed()
    hw = hardware(0, 1, 2, 255, 255, 0)

    def info(lost, long_range=False):
        extras = bytes([1]) + lost.to_bytes(2, 'little')
        return node.info(saving=2 if long_range else 0, hw=hw + node.fresh.to_bytes(4, 'little') + extras)

    def logged():
        return sum(e['event'] == 'node lost alerts' and e['sensor'] == f'{node.folder}/1' for e in event_list())
    node.say(info(0))
    check('a node that lost nothing says so', node.row().get('lost') == 0 and logged() == 0, node.row())
    node.say(info(2))
    check('alerts it lost are shown', node.row().get('lost') == 2, node.row())
    check('and logged', logged() == 1, event_list()[:2])
    node.say(info(2))
    check('the same count again is not logged again', logged() == 1)
    node.say(node.info(hw=hw + node.fresh.to_bytes(4, 'little')))  # without the extras
    check('info without the extras keeps the count', node.row().get('lost') == 2, node.row())
    check('its signal log may be read, once there is one', api('GET', f'/api/file?path={node.folder}/signal.txt')[0] == 404)

    check('a node is set to Long Range under its Node settings', api('POST', f'/api/node-settings?path={node.folder}', 'longRange=1')[0] == 200)
    check('which the Sensors page shows', node.tree().get('longRange') == 1, node.tree())
    check("the hub's radio then hears Long Range", control('long-range').startswith('allowed'), control('long-range'))
    check('and the confirmation asks the node to send in it', node.confirmed()[21] & 64 == 64)
    check('the node is not answered in it before it says it sends so', node.folder not in control('long-range'))
    node.say(info(2, long_range=True))
    check('once it says so, it is answered in Long Range', node.folder in control('long-range'), control('long-range'))
    check('and its row says so', node.row().get('inLongRange') is True, node.row())
    api('POST', f'/api/node-settings?path={node.folder}', 'longRange=0')
    check('turned off, the confirmation no longer asks for it', node.confirmed()[21] & 64 == 0 and node.tree().get('longRange') == 0)
    node.say(info(2))
    check('and once the node says it is back, it is answered as before', node.folder not in control('long-range'), control('long-range'))
    check('a node can be let to choose Long Range by itself', api('POST', f'/api/node-settings?path={node.folder}', 'longRange=2')[0] == 200
          and node.tree().get('longRange') == 2, node.tree())
    body = node.confirmed()
    check('its confirmation lets it, without asking it to', body[21] & 128 == 128 and body[21] & 64 == 0, body.hex())
    node.say(info(2, long_range=True))
    check('once it says it chose it, it is answered in it', node.folder in control('long-range'), control('long-range'))

    # Back on firmware from before Long Range, as when its update was undone, it hears only the usual mode, and it resends
    # what it is answered in Long Range, the hub taking it for the firmware its last info named.
    control('end-alerts')
    report = node.report(1)
    node.say(report)
    check('a report is confirmed in Long Range to a node that said it sends so', control('last-mode') == 'lr')
    answers = []
    for _ in range(3):
        node.say(report)
        answers.append(control('last-mode'))
    check('its resends in turn in the usual mode and in Long Range, the usual first', answers == ['usual', 'lr', 'usual'], answers)
    control('end-alerts')
    node.say(node.report(1))
    check('a new report is answered in Long Range again', control('last-mode') == 'lr')
    control('end-alerts')

    node.say(info(2))
    api('POST', f'/api/node-settings?path={node.folder}', 'longRange=0')
    check('a Long Range value the page does not offer is taken as never', api('POST', f'/api/node-settings?path={node.folder}', 'longRange=3')[0] == 200
          and node.tree().get('longRange') == 0, node.tree())


@case(pc=True)
@with_node
def node_test_alert_and_second_sensor(s, node):
    """A node from v0.6.0 on says so with its info's longer extras: it is then sent a second byte of flags, which can ask
    it for a test alert of its own, and the longer hardware settings, with a second sensor. One from before gets neither."""
    node.confirmed()
    hw = hardware(0, 1, 2, 255, 255, 0)

    def info(sensor2=0, pin2=255, lost=0):
        return node.info(hw=hw + node.fresh.to_bytes(4, 'little') + bytes([1]) + lost.to_bytes(2, 'little') + bytes([sensor2, pin2]))
    settings = 'sensor=1&sensorPin=2&tamperPin=&batteryPin=&cell=0'
    check('a node from before is not asked for a test of its own', api('POST', f'/api/test-alert?path={node.folder}&from=node', 'go=1')[0] == 409)
    check('nor given a second sensor', api('POST', f'/api/node-hardware?path={node.folder}', settings + '&sensor2=1&sensor2Pin=4')[0] == 409)
    check('and its confirmations are as before', len(node.confirmed()) == 34)
    node.say(info())
    check('a node saying its second sensor takes more', node.tree().get('takesMore') is True and node.row().get('takesMore') is True, node.tree())
    check('and its confirmations carry the second byte of flags', len(node.confirmed()) == 35)

    check('it can be asked for a test alert of its own', api('POST', f'/api/test-alert?path={node.folder}&from=node', 'go=1')[0] == 200
          and node.row().get('testAsked') is True, node.row())
    control('end-alerts')
    alert = node.confirmation_of(node.say(node.report(1)))
    node.keep_fresh(alert)
    check('not with the confirmation of an alert, which the test could be taken for', alert[26] & 1 == 0, alert.hex())
    quiet = node.confirmation_of(node.say(node.report(1, active=False)))
    node.keep_fresh(quiet)
    check('but with that of a report that is not one', quiet[26] & 1 == 1, quiet.hex())
    tests = len([e for e in event_list() if e['kind'] == 15 and e['sensor'] == f'{node.folder}/1'])
    node.say(node.report(1))  # the node's test alert, with the number that came with the ask
    after = [e for e in event_list() if e['kind'] == 15 and e['sensor'] == f'{node.folder}/1']
    check("the node's alert goes as a test alert", len(after) == tests + 1, event_list()[:2])
    row = node.row()
    check('and the ask is done, with when', row.get('testAsked') is False and 0 <= row.get('testAgo', -1) <= 5, row)
    control('end-alerts')

    check('a second sensor can be set for it', api('POST', f'/api/node-hardware?path={node.folder}', settings + '&sensor2=1&sensor2Pin=4')[0] == 200)
    check('which gets its folder, as its input 3', any(x['input'] == 3 for x in node.tree().get('sensors', [])), node.tree())
    check('and is kept with the rest', node.tree().get('hwSet', '').endswith(',1,4'), node.tree())
    ask = bytes([10]) + node.sign(bytes([10]))
    sent = node.say(ask)
    check('the node is sent the longer settings, with it', sent and len(sent[1]) == 20 and sent[1][10:12] == bytes([1, 4]), sent)
    check('a second sensor on a pin used already is refused',
          api('POST', f'/api/node-hardware?path={node.folder}', settings + '&sensor2=1&sensor2Pin=2')[0] == 400)

    node.say(info(lost=1))
    check('alerts a node lost this week show on the Overview', get_json('/api/overview')['nodes'].get('lostAlerts', 0) >= 1,
          get_json('/api/overview')['nodes'])

    # Back on firmware from before, as when its update was undone: it cannot open the longer confirmation the hub still
    # sends it, and resends. Without the hub's number, as after a restart, it is asked to prove it is there, too.
    control('end-alerts')
    report = node.report(1, fresh=0)
    first = node.say(report)
    check('a node that took more still gets the longer confirmation first', first and len(first[1]) == 35, first)
    again = node.say(report)
    short = again[1] if again and len(again[1]) == 34 and again[1][-8:] == node.sign(again[1][:-8]) else b''
    check('but the shorter, which every node opens, for the resend', short, again)
    node.keep_fresh(short)
    node.say(node.info(hw=hw + node.fresh.to_bytes(4, 'little')))  # as the firmware from before says it: no extras
    check('then its info from before says it no longer takes more', node.row().get('takesMore') is False, node.row())
    check('and it is heard, and confirmed as before', len(node.confirmed()) == 34 and node.row().get('ago', 99) <= 5, node.row())
    control('end-alerts')


class PretendWeather:
    """Open-Meteo: each GET's path kept in asked, answered with the last fortnight and the coming week, each day's
    sunshine given, from today by the PC's own date."""

    def __init__(self, sun=12.5):
        import datetime
        import http.server
        import json
        import threading
        self.asked, self.code = [], 200
        today = datetime.datetime.now(datetime.timezone.utc).date()  # the PC build's local day is UTC
        days = [today + datetime.timedelta(days=d) for d in range(-14, 7)]
        self.body = json.dumps({'latitude': 37.02, 'daily': {
            'time': [d.isoformat() for d in days], 'shortwave_radiation_sum': [sun] * len(days),
            'sunrise': [d.isoformat() + 'T07:30' for d in days], 'sunset': [d.isoformat() + 'T17:20' for d in days]}}).encode()
        me = self

        class Service(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                me.asked.append(self.path)
                body = me.body if me.code == 200 else b'{}'
                self.send_response(me.code)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Service)
        self.port = self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


@case(pc=True)
@with_node
def solar_forecast(s, node):
    """The hub's place, the weather read for it from Open-Meteo, and a node that says its charging: its voltages and
    charging on its row, its days learnt, and the charger's pins set for it, which a node that cannot read them is
    refused."""
    weather = PretendWeather()
    control(f'weather-port {weather.port}')
    try:
        check('a place that is not one is refused', api('POST', '/api/weather', 'place=91,0')[0] == 400)
        check('reading the weather needs a place', api('POST', '/api/weather/test', 'x=1')[0] == 400
              and get_json('/api/weather')['on'] is False)
        check('the place is saved', api('POST', '/api/weather', 'place=37.0194,-7.9304')[0] == 200
              and get_json('/api/weather')['place'] == '37.0194,-7.9304')
        check('and the weather read for it at once', wait_until(lambda: get_json('/api/weather')['last'] == 'read', timeout=15),
              get_json('/api/weather'))
        w = get_json('/api/weather')
        check('a fortnight back and a week ahead', len(w['days']) == 21 and w['days'][0]['centiMj'] == 1250
              and w['days'][0]['sunrise'] == 7 * 60 + 30, w)
        asked = weather.asked[-1] if weather.asked else ''
        check("Open-Meteo is asked for the place's daily sunshine", asked.startswith('/v1/forecast?latitude=37.0194&longitude=-7.9304&daily='
              'shortwave_radiation_sum,sunrise,sunset') and 'past_days=14' in asked, asked)
        before = len(weather.asked)
        check('and again when asked', api('POST', '/api/weather/test', 'x=1')[0] == 200
              and wait_until(lambda: len(weather.asked) > before, timeout=10))
        weather.code = 500
        api('POST', '/api/weather/test', 'x=1')
        check('a failed reading says so, keeping the days it has', wait_until(lambda: get_json('/api/weather')['last'] == 'the service answered 500',
              timeout=10) and len(get_json('/api/weather')['days']) == 21, get_json('/api/weather'))
        weather.code = 200

        node.confirmed()  # the hub's number first, so the next report counts as the node's
        node.confirmed(battery=76)
        hw = hardware(0, 1, 2, 255, 3, 1)
        settings = 'sensor=1&sensorPin=2&tamperPin=&batteryPin=3&cell=1'
        check('a node that cannot read a charger is not given its pins',
              api('POST', f'/api/node-hardware?path={node.folder}', settings + '&chargePin=14&fullPin=15&panelPin=4')[0] == 409)

        def info(charge, mv=3920, panel=5810, pins=(255, 255, 255)):
            extras = (bytes([1]) + (0).to_bytes(2, 'little') + bytes([0, 255]) + mv.to_bytes(2, 'little') + bytes([charge])
                      + panel.to_bytes(2, 'little') + bytes(pins))
            return node.info(hw=hw + node.fresh.to_bytes(4, 'little') + extras)
        node.say(info(2))
        row = node.row()
        check('a node saying its charging takes solar', row.get('takesSolar') is True and node.tree().get('takesSolar') is True, row)
        solar = row.get('solar') or {}
        check('its row has its voltages and charging', solar.get('mv') == 3920 and solar.get('panelMv') == 5810 and solar.get('charge') == 'charging',
              solar)
        check('and the forecast learning, with the weather', solar.get('ready') is False and solar.get('weather') is True
              and solar.get('weatherRead') is True and solar.get('needed') == 3, solar)
        check('today begun among its days', any(d.get('today') for d in solar.get('past', [])), solar)
        check('the charger and panel pins are set for it',
              api('POST', f'/api/node-hardware?path={node.folder}', settings + '&chargePin=14&fullPin=15&panelPin=4')[0] == 200
              and node.tree().get('hwSet', '').endswith(',0,255,14,15,4'), node.tree())
        check('a charger pin the chip cannot pull up is refused',
              api('POST', f'/api/node-hardware?path={node.folder}', settings + '&chargePin=12&fullPin=15&panelPin=4')[0] == 400)
        sent = node.say(bytes([10]) + node.sign(bytes([10])))
        check('the node is sent the longest settings, with them', sent and len(sent[1]) == 23 and sent[1][12:15] == bytes([14, 15, 4]), sent)
        node.say(info(3, pins=(14, 15, 4)))
        check('then says it runs them, and its battery full', node.row().get('solar', {}).get('charge') == 'full'
              and node.tree().get('hwRuns', '').endswith(',14,15,4'), node.row())
        check('the place can be forgotten', api('POST', '/api/weather', 'place=&forget=1')[0] == 200 and get_json('/api/weather')['on'] is False)
    finally:
        api('POST', '/api/weather', 'place=&forget=1')
        control('weather-port 0')
        weather.close()


def node_firmware_image():
    image = bytearray(os.urandom(3000))
    image[0], image[12], image[13] = 0xE9, 13, 0
    mark = b'sensors2onvif-node-version=4b5c6d7\0'
    image[1500:1500 + len(mark)] = mark
    return bytes(image)


@case(pc=True)
@with_node
def node_firmware(s, node):
    """Firmware for the node: put on the hub, offered to nodes of that chip on another version, fetched in parts."""
    raw_image = node_firmware_image()
    image = signed_node(raw_image)  # as the node project signs it: the hub keeps it whole, signature and all, for the nodes
    try:
        check('a file that is not a node firmware is refused', api('PUT', '/api/node-firmware', signed_node(b'\xe9' + bytes(2999)))[0] == 400)
        code, reply = api('PUT', '/api/node-firmware', raw_image)
        check('a node firmware without a signature is refused', code == 400 and b'not signed' in reply, (code, reply[:80]))
        code, reply = api('PUT', '/api/node-firmware', common.signed(raw_image))
        check("one signed as the hub's own firmware is refused too", code == 400 and b'not signed' in reply, (code, reply[:80]))
        changed = bytearray(image)
        changed[1600] ^= 1
        check('and one changed after signing', api('PUT', '/api/node-firmware', bytes(changed))[0] == 400)
        check('node firmware needs the web password', api('PUT', '/api/node-firmware', image, auth=False)[0] == 401)
        code, reply = api('PUT', '/api/node-firmware', image)
        check('a node firmware can be put on the hub', code == 200 and json.loads(reply) == {'ok': True, 'chip': 'ESP32-C6', 'version': '4b5c6d7'}, reply)
        listed = get_json('/api/espnow')['nodeFirmware']
        check('the Nodes and pairing page lists it', [{k: f[k] for k in ('chip', 'name', 'version', 'size', 'pilot')} for f in listed]
              == [{'chip': 13, 'name': 'ESP32-C6', 'version': '4b5c6d7', 'size': len(image), 'pilot': ''}], listed)
        body = node.confirmed()
        check('a node of that chip on another version is told an update is ready', body[21] & 1 == 1, body.hex())
        check('and the Nodes and pairing page says so', node.row().get('update') == 'update ready', node.row())

        def ask(number, offset, signed=True):
            data = bytes([8]) + number.to_bytes(4, 'little') + offset.to_bytes(4, 'little')
            parts = node.said_all(data + (node.sign(data) if signed else bytes(8)))
            return [p for p in parts if p[0] == 9 and p[-8:] == node.sign(p[:-8])]

        described = ask(0, 0xFFFFFFFF)
        number = int.from_bytes(described[0][1:5], 'little') if described else 0
        check('asked, the hub describes the update: its number, size and version', len(described) == 1 and described[0][5:13] == len(image).to_bytes(4, 'little') + bytes([0xFF] * 4)
              and described[0][13:-8] == b'4b5c6d7', described)
        fetched = b''
        while len(fetched) < len(image):
            parts = ask(number, len(fetched))
            if not parts:
                break
            for p in parts:
                if int.from_bytes(p[9:13], 'little') == len(fetched):
                    fetched += p[13:-8]
        check('the node fetches it in signed parts, four at a time', fetched == image, (len(fetched), len(image)))
        row = node.row()
        check('the Nodes and pairing page shows the update going', row.get('update', '').startswith('updating'), row)
        nodes = get_json('/api/overview')['nodes']
        check('the Overview counts it among the nodes, and as updating', nodes['count'] >= 1 and nodes['updating'] >= 1
              and nodes['fine'] + nodes['silent'] <= nodes['count'], nodes)
        check('not stalled, as it just got its last part, and its speed shown only once it has run a few seconds',
              row.get('updateStalledS') is None and (row.get('updateBps') is None) == (row.get('updateLeftS') is None), row)
        # A node on ESP-NOW from IDF 5.4 on takes parts of up to 1440 bytes, and says so in a longer ask.
        def ask_big(offset, most):
            data = bytes([8]) + number.to_bytes(4, 'little') + offset.to_bytes(4, 'little') + most.to_bytes(2, 'little')
            return [p for p in node.said_all(data + node.sign(data)) if p[0] == 9 and p[-8:] == node.sign(p[:-8])]

        big = ask_big(0, 1440)
        sizes = [min(1440, len(image) - at) for at in range(0, min(len(image), 4 * 1440), 1440)]
        check('a node that takes big parts gets them that big, four at a time', [len(p) - 21 for p in big] == sizes
              and b''.join(p[13:-8] for p in big) == image[:sum(sizes)], [len(p) for p in big])
        check('never bigger than ESP-NOW carries', [len(p) - 21 for p in ask_big(0, 60000)][:1] == [1440])
        check('nor smaller than the small parts', [len(p) - 21 for p in ask_big(0, 50)][:1] == [200])
        check('asking for another image gets this one described', len(ask(number + 1, 0)) == 1)
        check('an unsigned ask gets nothing', node.said_all(bytes([8]) + number.to_bytes(4, 'little') + bytes(4) + bytes(8)) == [])
        # Tried on one node first: this one, the pilot, still gets it; a node not of that chip cannot be the pilot.
        check('a node firmware can be tried on one node first', api('POST', '/api/node-firmware/pilot', f'chip=13&mac={node.folder}')[0] == 200)
        check('only on a node of its chip', api('POST', '/api/node-firmware/pilot', f'chip=13&mac={A}')[0] == 400)
        firmware = get_json('/api/espnow')['nodeFirmware'][0]
        check('the page shows which, and that it has not run it yet', firmware['pilot'] == node.folder and not firmware['pilotRuns'], firmware)
        node.say(node.info(version=b'4b5c6d7'))
        check('once the node runs it, the update is over', node.row().get('update') == '', node.row())
        mine = lambda kind: [e for e in get_json('/api/events') if e['kind'] == kind and e['sensor'].startswith(node.folder)]
        check('and the history says the node was updated', len(mine(24)) == 1 and mine(24)[0]['event'] == 'node updated', mine(24))
        firmware = get_json('/api/espnow')['nodeFirmware'][0]
        check("the pilot runs it, so the others' day starts", firmware['pilotRuns'] and 86000 < firmware.get('pilotLeft', 0) <= 86400, firmware)
        check('every node at once again', api('POST', '/api/node-firmware/pilot', 'chip=13&mac=')[0] == 200
              and get_json('/api/espnow')['nodeFirmware'][0]['pilot'] == '')
        check('and no longer offered', node.confirmed()[21] & 1 == 0)
        node.say(node.info(refused=number))
        check('a node that had the update undone is not offered it again', node.confirmed()[21] & 1 == 0)
        check('and the page says it was undone', node.row().get('update') == 'update undone', node.row())
        check('and so does the history', len(mine(26)) == 1 and mine(26)[0]['event'] == 'node update undone', mine(26))
        node.say(node.info(saving=1))
        check('a node saving its battery is not offered an update', node.confirmed()[21] & 1 == 0)
        node.say(node.info(chip=0))
        check('nor is a node of another chip', node.confirmed()[21] & 1 == 0)
        check('a node firmware can be deleted', api('POST', '/api/node-firmware/delete', 'chip=13')[0] == 200 and get_json('/api/espnow')['nodeFirmware'] == [])
    finally:
        api('POST', '/api/node-firmware/delete', 'chip=13')


@case(pc=True)
@with_node
def node_hardware(s, node):
    """Hardware set on the Sensors page: the node fetches it once a confirmation says the hub has other settings for it."""
    node.say(node.info(hw=hardware(0, 3, 2, 255, 255, 0)))
    check('the node says which hardware it runs', node.tree().get('hwRuns') == '0,3,2,255,255,0' and node.tree().get('chip') == 13, node.tree())
    # Its built-in hardware, never chosen on the hub, may be nothing like what is wired: a problem until it is chosen,
    # or until its sensor fires on it, which shows that is what is wired.
    unchosen = lambda: [p for p in get_json('/api/overview')['problems'] if p['sensor'].startswith(node.folder) and p['problem'] == 'hardware not chosen']
    check('a node running its built-in hardware, never chosen here, is a problem', unchosen() and not node.tree().get('hwOk'),
          get_json('/api/overview')['problems'])
    check('with nothing set on the hub, the confirmation asks nothing of it', node.confirmed()[21] & 4 == 0)
    check("a report not yet carrying the hub's number, as one played back, confirms nothing", unchosen() and not node.tree().get('hwOk'),
          node.tree())
    asks = node.confirmed()[21] & 4  # this one carries the number: the node is there
    check('its sensor firing on its built-in hardware confirms it: no longer a problem, and nothing sent to the node',
          node.tree().get('hwOk') is True and not unchosen() and asks == 0, node.tree())
    check("kept in the node's file", b'hwok=1\n' in api('GET', f'/api/file?path={node.folder}/node.txt')[1])
    for bad, why in (('sensor=4&sensorPin=9&tamperPin=&batteryPin=&cell=0', b'cannot wake'), ('sensor=4&sensorPin=3&tamperPin=&batteryPin=1&cell=0', b'both'),
                     ('sensor=4&sensorPin=3&tamperPin=3&batteryPin=&cell=0', b'twice'), ('sensor=9&sensorPin=3&tamperPin=&batteryPin=&cell=0', b'no such')):
        code, reply = api('POST', f'/api/node-hardware?path={node.folder}', bad)
        check(f'hardware that cannot work on this chip is refused, saying why: {bad}', code == 400 and why in reply, (code, reply[:90]))
    check('saved hardware for the node', api('POST', f'/api/node-hardware?path={node.folder}', 'sensor=4&sensorPin=3&tamperPin=4&batteryPin=1&cell=1')[0] == 200)
    check('the page shows it, numbered one past what the node runs', node.tree().get('hwSet') == '1,4,3,4,1,1', node.tree())
    check('and, chosen, it is no longer a problem', not unchosen(), get_json('/api/overview')['problems'])
    check('a tamper switch gets its input 2, so its alerts are taken', any(n['input'] == 2 for n in node.tree().get('sensors', [])), node.tree())
    check('the next confirmation says the hub has other hardware for it', node.confirmed()[21] & 4 == 4)
    asked = bytes([10])
    answer = (node.said_all(asked + node.sign(asked)) or [b''])[0]
    check('asked, the hub answers with it, signed for the node', answer[:1] == bytes([11]) and answer[1:10] == hardware(1, 4, 3, 4, 1, 1)
          and answer[10:] == node.sign(answer[:10]), answer.hex())
    check('an unsigned ask gets nothing', node.said_all(asked + bytes(8)) == [])
    node.say(node.info(hw=hardware(1, 4, 3, 4, 1, 1)))
    check('once the node runs it, the page says so and the confirmation asks nothing more',
          node.tree().get('hwRuns') == '1,4,3,4,1,1' and node.confirmed()[21] & 4 == 0, node.tree())
    kept = api('GET', f'/api/file?path={node.folder}/node.txt')[1]
    check("it is kept in the node's file, beside what the page set", kept.startswith(b'hw=1,4,3,4,1,1\n') and b'\nsaid.hw=1,4,3,4,1,1\n' in kept, kept)
    api('POST', f'/api/node-settings?path={node.folder}', 'silent=600')
    check('saving the node\'s other settings keeps its hardware', node.tree().get('hwSet') == '1,4,3,4,1,1', node.tree())
    node.say(node.info())
    check('a node from before hardware settings is never asked to fetch them', node.confirmed()[21] & 4 == 0 and node.tree().get('hwRuns') == '', node.tree())


@case(pc=True)
@with_node
def a_nodes_built_in_hardware_can_be_kept(s, node):
    """Keep this on the Sensors page: the node's built-in hardware taken as what is wired, before its sensor has fired,
    and nothing sent to the node. A tamper switch firing says nothing of the sensor, so it confirms nothing."""
    node.say(node.info(hw=hardware(0, 3, 2, 255, 255, 0)))
    unchosen = lambda: [p for p in get_json('/api/overview')['problems'] if p['sensor'].startswith(node.folder) and p['problem'] == 'hardware not chosen']
    node.say(node.report(2))
    control('end-alerts')
    check("a tamper switch firing does not confirm the sensor's hardware", unchosen() and not node.tree().get('hwOk'), node.tree())
    check('Keep this is taken', api('POST', f'/api/node-hardware/keep?path={node.folder}', 'x=1')[0] == 200)
    check('and the hub stops asking, with nothing set for the node to fetch', node.tree().get('hwOk') is True and not unchosen()
          and node.tree().get('hwSet') == '', node.tree())
    check('for no such node it says so', api('POST', '/api/node-hardware/keep?path=02-00-00-00-00-99', 'x=1')[0] == 404)


@case(pc=True)
@with_node
def a_recorded_node_info_is_ignored(s, node):
    """Info played back later could tell the hub the node reports only every few hours, buying a thief that long. Once a
    node sends the hub's number in its info, info without it, or with an old one, is ignored."""
    runs = hardware(0, 3, 2, 255, 255, 0)

    def info(every, saving, fresh):
        return node.info(every, saving, hw=runs + fresh.to_bytes(4, 'little'))

    node.confirmed()  # the node has the hub's number
    node.say(info(7200, 0, node.fresh))
    check("info with the hub's current number is taken", node.row().get('every') == 7200, node.row())
    recorded = info(6 * 3600, 1, node.fresh)  # what a thief records
    node.confirmed()
    node.confirmed()  # the number moves on with each report
    node.say(recorded)
    check('played back later, it is ignored', node.row().get('every') == 7200 and node.row().get('saving') is False, node.row())
    node.say(node.info(6 * 3600, 1, hw=runs))
    check('and so is info without the number, from a node that has sent it', node.row().get('every') == 7200, node.row())
    kept = api('GET', f'/api/file?path={node.folder}/node.txt')[1]
    check('the hub keeps that the node sends it, through a restart', b'\nsaid.fresh=1\n' in kept, kept)
    node.say(info(6 * 3600, 1, node.fresh))
    check('with the current number, a change is taken', node.row().get('every') == 6 * 3600 and node.row().get('saving') is True, node.row())


@case(pc=True)
@with_node
def a_backup_keeps_node_keys_sealed(s, node):
    """A paired node's key goes in the sealed settings backup, never in the clear, and comes back with it. It is never
    sent otherwise, nor written over a node's key."""
    key = node.key.hex().encode()
    check("a node's key is not sent through the file API", api('GET', f'/api/file?path={node.folder}/pairing.txt')[0] == 403)
    other = b'public=' + b'00' * 32 + b'\nkey=' + b'00' * 20 + b'\n'
    check('nor written through it', api('PUT', f'/api/file?path={node.folder}/pairing.txt', other)[0] == 403)
    check('which is left as it was', node.confirmed()[:1] == bytes([3]))
    code, sealed = sealed_backup()
    check("the node's key is not readable in the backup",
          code == 200 and key not in sealed and key.upper() not in sealed and node.folder.encode() not in sealed)
    api('DELETE', f'/api/file?path={node.folder}/pairing.txt')
    check('without its key, the node is no longer paired', node.tree().get('paired') is False, node.tree())
    code, reply = api('POST', '/api/restore', sealed, headers=backup_key(sealed))
    check('restored, its key comes back as it was: the node is paired again, its reports taken with that key',
          code == 200 and node.tree().get('paired') is True and node.confirmed()[:1] == bytes([3]), (reply, node.tree()))
