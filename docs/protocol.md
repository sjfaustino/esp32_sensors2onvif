# The ESP-NOW messages

Every message between the hub and its nodes, byte by byte, for whoever builds a node or another sensor. They are written
once, in `lib/s2o_proto`, which the hub and the node firmware ([esp32_sensors2onvif_node](https://github.com/sjfaustino/esp32_sensors2onvif_node))
both build from; the two projects' tests check that code against the values worked out from this page alone. What the
hub then does with an alert, such as how long it lasts and when it counts as a past event, is in the
[user guide](user-guide.md#sensor-input-over-esp-now).

## Reports and confirmations

Each device sends this message unicast to the MAC address the serial console prints. It is little-endian and 17 bytes,
plus 3 for each target, plus the 8-byte signature. The messages are written once, in `lib/s2o_proto`, which the hub
and the node firmware (esp32_sensors2onvif_node) both build from.

| Bytes | Field |
|---|---|
| 1 | `2`, a report |
| 1 | Input number on the device, starting at `1` |
| 1 | Active: `1` active, `0` inactive |
| 1 | Battery percent, `0xFF` when unknown or mains powered. Other values above 100 also count as unknown. |
| 4 | Event counter. A resend of the same event repeats it, and the hub ignores a repeat within a minute. It need not survive the sensor's restarts. |
| 4 | Age in seconds, `0` when live, `0xFFFFFFFF` when unknown |
| 4 | Fresh: the number from the hub's last confirmation, `0` when the device has none (see below) |
| 1 | Number of targets, `0` to `3` |
| 2 per target | Distance in cm, `0xFFFF` when unknown |
| 1 per target | Direction: `0` unknown, `1` approaching, `2` moving away, `3` left to right, `4` right to left |
| 8 | The first 8 bytes of HMAC-SHA1, keyed with the ESP-NOW key as text, over the sender's 6-byte MAC address followed by every byte above |

The hub only accepts a device and input that have a folder on LittleFS.

ESP-NOW has to use the same radio channel as the Wi-Fi network, so the channel is set by your router.
Sensors should try channels 1 to 13 until a send reports delivery, keep that channel, and search again if
sends start failing, because a router on automatic channel selection can move.

Once it has accepted a report and saved it, the hub sends a **confirmation** back to that MAC address, usually within
100 ms; wait at least 300 ms before resending. A sensor should resend a report, with the same number, until the
confirmation arrives: delivery by ESP-NOW only means the radio got it. A resend is confirmed again. Messages that are
refused, malformed or from a device without a folder get no confirmation. The confirmation is 34 bytes. With it comes
what the hub has for the node; a sensor that needs none of it can read just the first 7 bytes and check the signature.

| Bytes | Field |
|---|---|
| 1 | `3`, a confirmation |
| 1 | The report's input number |
| 1 | The report's active value |
| 4 | The report's event counter |
| 4 | The hub's time, in seconds since 1970 UTC, `0` while its clock is not set |
| 4 | How often the node should report with nothing to report, in seconds, as set on the hub; `0` for the node's own |
| 2 | How often it should report while a sensor stays on, in seconds, as set on the hub; `0` for its own |
| 4 | The end of a walk test started on the hub, on the hub's time; `0` for none |
| 1 | Flags: `1` when a firmware update is ready for the node; `2` asking the node to prove it is there (see below); `4` when the hub has other hardware settings for it (see Hardware settings); `8` while it is being placed, so it reports again in 2 seconds and shows the signal on its light; `16` asking it to blink, so someone can find it; `32` when the hub reads the node info's extras (below); `64` asking the node to send in ESP-NOW's Long Range mode, as set for it on the hub; `128` letting it move to Long Range by itself while the usual mode struggles. A node ignores flags it does not know |
| 4 | The fresh number for the node's next report |
| 1 | Only to a node that takes more (its info's extras say a second sensor): more flags, `1` asking it to send a test alert of its own (see below) |
| 8 | The first 8 bytes of HMAC-SHA1, keyed with the ESP-NOW key, over the **sensor's own** 6-byte MAC address followed by the 26 or 27 bytes above |

The repeat time is kept below the shortest alert time of the node's sensors, so the alert does not lapse between repeats.
A node's clock can run some percent fast or slow while it sleeps. A node that keeps alerts for hours can measure its rate
against the hub's time over successive confirmations and scale the ages it sends by it, so a past event's time is right.

A sensor should check the signature, so that nothing else in radio range can stop it resending. The confirmation means
the hub has the alert, not that the NVR got it or recorded it; the hub reports delivery separately (see [Events and alerts](user-guide.md#events-and-alerts) in the user guide).

Devices that cache alerts should send them oldest first and keep resending each until it is confirmed.
They should also report their current state regularly, a little more often than their node's **Report this node silent
after** time, so that a sensor that stops reporting is noticed.

## Node info

A node can also tell the hub about itself, with each regular report, so the hub learns of any change. It is signed like a
report, gets no confirmation, and is sent once per node, not per input:

| Bytes | Field |
|---|---|
| 1 | `6`, node info |
| 4 | How often the node reports with nothing to report, in seconds; `0` when it does not say |
| 1 | Flags: `1` while the node is saving its battery, so reporting less often; `2` while it sends in Long Range, as the hub asked; else `0`. A hub from before Long Range refuses `2`, which a node sets only when asked |
| 1 | Why it last restarted: `0` unknown, `1` power-up, `2` reset button, `3` software, such as an update, `4` crash, `5` watchdog, `6` brownout |
| 2 | How many times it has restarted since it was set up |
| 2 | How long its last alert took to be confirmed, in milliseconds; `0xFFFF` for none |
| 2 | Its chip, as in its firmware's header: `0` ESP32, `9` ESP32-S3, `13` ESP32-C6 and so on; `0xFFFF` unknown |
| 4 | The firmware update it refused, because it was undone (see Firmware updates, below); `0` for none |
| 1 + n | The length, 0 to 24, then the text of its sensor's kind, such as `RCWL-0516` |
| 1 + n | The same for its firmware version |
| 9 | Optional: the hardware settings it runs, as in Hardware settings below. A node from before them leaves these out |
| 4 | Optional, only after the hardware settings: the number from the hub's last confirmation, as a report carries it |
| 5 | Optional, only after that number, and only to a hub whose confirmations carry flag `32`, the extras: how many times the node sent its last alert before the hub confirmed it, through every wake that took, `1` when the first arrived (1 byte); how many alerts it lost with its power, since it was set up (2 bytes); and its second sensor's kind and GPIO, as in Hardware settings (1 byte each). Firmware before the second sensor sends only the first 3. Then, from firmware that reads a solar charger, 8 more: the battery's voltage in millivolts, `0` unknown (2 bytes); its charging, `0` unknown (no charger wired), `1` not charging, `2` charging, `3` full (1 byte); the panel's voltage in millivolts, `0` unknown (2 bytes); and the charger's CHRG, DONE and panel GPIOs it runs, as in Hardware settings (1 byte each). Such a hub ignores anything after them, so later firmware can add more |
| 8 | The signature, as a report's |

A hub from before flag `32` refuses node info longer than it knows, so a node adds the extras only once a confirmation
carries that flag. A node keeps how many alerts it holds unconfirmed in flash, only when a wake ends with some, so an
alert confirmed at once costs no write; starting with that count saved and none in the memory kept through sleep, it
lost power holding them, and adds them to the lost count, which it keeps in flash too. The hub logs and sends **node lost
alerts** each time the count goes up. It sends its info at once after each alert, so the hub has that alert's time and sends; the hub takes
them from the first info after an alert, so the same figures said again later count once.

A node asked to blink (flag `16`) does so after its reports, then sends its info, which carries the number from that
confirmation and tells the hub it got it, as a later report with it would; the hub then asks no more, and a
confirmation that was lost is asked again. A
node on the shared key has no such number, and is asked once. A node being placed (flag `8`) sends a report each wake
and sleeps 2 seconds, while confirmations carry the flag, and for 10 minutes at most however long they do.

Long Range (flag `64`) reaches further at 250 kbit/s, a quarter of the usual 1 Mbit/s. The hub's radio hears it beside
the usual modes once any node is set to it, which drops the hub's Wi-Fi for a moment the first time; its radio test
(`/api/radio-test`) showed its Wi-Fi works as before with it. A node told to keeps sending so, in flash, until a
confirmation no longer says it, and falls back to the usual mode for a message that goes unanswered. The hub answers a
node in Long Range only once its info says it sends so (flag `2`), so a node that cannot hear it is never answered in it.

Let to choose (flag `128`), a node tries Long Range for a message the usual mode does not get through. After 3 sends in
a row that the usual mode did not get through at its first try, it moves to Long Range and says so in its info; its
regular reports then try the usual mode first, and after 3 that it got through at once, it moves back. It does not
wait for anyone to notice, as a struggling mode is where alerts go missing. Counting starts with the first send after
a confirmation that lets it.

Texts are printable ASCII. The Nodes and pairing page shows them, and the hub keeps them in the node's `node.txt`, each after `said.`, all
but the alert time, which changes with every alert. A restart counted for a crash, the watchdog or a brownout is logged.
**Report this node silent after** is then a quarter longer than the node's report time, and at least 10 minutes longer,
and follows the node when that changes.

Played back later, a recording of a node's info could tell the hub the node reports only every few hours, giving a
thief that long before the node is missed. So a paired node puts the number from the hub's last confirmation in its
info, as in its reports. That number changes with each report. Once a node has sent it, the hub ignores that node's
info without it or with an old one. The hub keeps that the node sends it in `node.txt` (`said.fresh=1`), so a
restart of the hub does not make an old recording count again. A node on firmware from before keeps working as
it did. Set on the Sensors page, it comes first. A node that never says uses 3 hours.
Its report time and repeat time can also be set there, under **Node settings**; they reach the node with its next
confirmation, and the node then says its new report time, so the silent time follows.

The ESP-NOW key is made the first time the hub starts and is shown on the Nodes and pairing page. It is kept by a settings reset and
carried in backups. The hub refuses a message with a wrong signature or none; the Nodes and pairing page counts those it can read. The report
number is never a reason to refuse a correctly signed message, so a sensor that restarts its count, or loses it with a
battery change, is never ignored. It is used only to ignore a resend: the same number and state again within a minute.
Someone who records a sensor's message can play it back later. That makes a false alert, never a false all-clear,
because a clear report never ends an alert; a missed intruder is worse than a false alert. A paired node goes further,
so that a recording cannot keep a stolen node looking alive: each confirmation gives it a new fresh number, which it
puts in its next report. A report from a paired node that carries neither of the last two numbers the hub gave it
still raises its alert, but does not count as the node being there, nor is its battery reading taken; its
confirmation asks for proof (flag `2`), and the node reports again at once with the new number. That happens once
after the node or the hub lost power. Nodes on the shared key are taken at their word, as before.

## Sealed messages

A report says which sensor fired, whether it is on and the battery level, which anyone listening
could read. Sealed, only the hub can. A node may seal any report or node info, and the hub then seals its confirmation:

| Bytes | Field |
|---|---|
| 1 | `12`, sealed |
| 4 | A number the sender never uses twice with the same key; for a report, its event counter will do, as a resend is the same message again |
| n | The message inside, without its signature, encrypted with XChaCha20 |
| 16 | Its Poly1305 tag |

This is XChaCha20-Poly1305 (libsodium's `crypto_aead_xchacha20poly1305_ietf`, Monocypher's `crypto_aead_lock`). The key
is BLAKE2b, keyed with the signing key (the node's own, or the ESP-NOW key as text), of the text `sensors2onvif aead v1`,
32 bytes. The 24-byte nonce is the direction (`0` to the hub, `1` from it), the number, then zeros. The tag also covers,
unencrypted, the **node's** MAC address followed by the 5 bytes of type and number, so a message cannot pass for
another node's, nor for one going the other way. `tools/s2o_seal.py` makes and opens it independently of the firmware,
and the tests check the two agree. The hub opens it, checks the message inside as if it had come plain, and answers in
kind; its own numbers start at random at each start. Sealing hides what a message says, not that it was sent: someone
listening still sees a node send at other times than its regular reports.

ESP-NOW has encryption of its own, but only for a few peers at once (7 by default, 17 at most), and a hub has more nodes
than that, hence sealing of its own.

Nodes on firmware before the sensor node's 0.2.0 seal the old way: `7`, the number, the message XORed with a key stream
of HMAC-SHA1 blocks (keyed with HMAC-SHA1 of `sensors2onvif seal`, over the direction, the number and the block's
index), and an 8-byte signature over it all. The hub still reads that form, and answers a node that uses it the same
way, until every node runs the present one.
## Hardware settings

What a node's sensor is, and where it, a tamper switch and a battery are wired, is set for each node on the Sensors page,
so one firmware serves every node of a chip. The node says what it runs at the end of its info; when the hub has other
settings, its confirmations carry flag `4`, and the node, with nothing else to report, asks for them:

| Ask, node to hub, 9 bytes | |
|---|---|
| 1 | `10` |
| 8 | The signature, as a report's |

The hub answers at once:

| Settings, hub to node, 18 bytes, 20 to a node that takes more, or 23 to one that takes solar | |
|---|---|
| 1 | `11` |
| 4 | Their number: one more each time they are changed on the hub. The node takes only a higher one than it runs, so a recording played back cannot set it back |
| 1 | The sensor: `1` any whose output goes high while it detects, `2` one whose output goes low, `3` RCWL-0516, `4` HC-SR501, `5` LD2410 |
| 1 | The sensor's GPIO |
| 1 | The tamper switch's GPIO, `255` for none. It is the node's input 2, the sensor its input 1 |
| 1 | The battery's GPIO, read through a divider of two equal resistors, `255` for none |
| 1 | The battery: `0` none, `1` a lithium-ion or lithium-polymer cell, `2` lithium iron phosphate |
| 1 | Only to a node that takes more: a second sensor, as the sensor above, or `0` for none. It is the node's input 3 |
| 1 | Only likewise: its GPIO, `255` for none |
| 1 | Only to a node that takes solar: a solar charger's CHRG output, low while it charges, `255` for none. Read with the chip's pull-up |
| 1 | Only likewise: its DONE output, low once the battery is full, `255` for none |
| 1 | Only likewise: the panel's GPIO, read through a divider whose upper resistor is twice the lower, such as 200k and 100k, `255` for none |
| 8 | The signature, as a confirmation's |

The node checks that the settings can work on its chip (`s2oHardwareValid` in `lib/s2o_proto`: pins that can wake it
for the sensor and tamper switch, one that can read a voltage for the battery, none used twice), keeps them in flash and
restarts into them; its next info says so. The hub's page checks them by the same rules first. A second sensor needs a
pin that wakes the chip, used for nothing else, and on a classic ESP32 both sensors' outputs must go high.

A node that says its second sensor in its info's extras, even as none, takes more: the hub sends it the longer
settings, and a confirmation with a second byte of flags. A node from before refuses both, so it never gets them. Asked
on the hub's page for a test alert from the node, the hub sets that byte's `1` on the confirmation of a report that is
not an alert; after its reports the node sends an alert from its sensor's input, with the number from that
confirmation, then the input as it is. The hub takes that alert as the test, logs and sends it as its own test alert
is, and checks the NVR got it: the whole way, the node's radio included, from where it is mounted.

A node that sends the solar fields in its info's extras takes solar: the hub sends it the longest settings, 23 bytes,
with the three solar pins after the second sensor's, and refuses solar pins on its page for a node that does not.
Charger pins must have a pull-up (`s2oPinReadsCharger`: not input-only, nor the flash's, USB's or PSRAM's) and the
panel's one that reads a voltage, all with the battery's pin. The hub keeps each such node's days in `solar.txt` (see
`lib/sensorcam/cam_solar.h`) and forecasts its battery from them and the sunshine where the hub is.

## Firmware updates

When a confirmation says an update is ready, a node can ask for it, signed like a report:

| Ask, node to hub, 17 or 19 bytes | |
|---|---|
| 1 | `8` |
| 4 | The update's number, `0` when it does not know it yet |
| 4 | The offset it wants, or `0xFFFFFFFF` for a description |
| 2 | Only from a node that takes bigger parts: the most it takes in one, such as `1440` |
| 8 | The signature, as a report's |

The hub answers at once with up to 4 parts from that offset, or with a description when asked for one or for an update it
no longer has. Each part is 200 bytes, or as big as the longer ask says, from 200 to 1440: ESP-NOW from ESP-IDF 5.4 on
carries messages of up to 1470 bytes, and a node from before takes no more than 250. A hub from before the longer ask
ignores it, so a node that gets no answer to it twice, having had nothing from the hub yet, asks the short way:

| Part, hub to node | |
|---|---|
| 1 | `9` |
| 4 | The update's number, which changes with its file |
| 4 | Its size in bytes |
| 4 | The offset, or `0xFFFFFFFF` for a description |
| up to 1440 | That part of the file, or for a description its version |
| 8 | The signature, as a confirmation's |

The node asks for the next offset until it has the whole file, and asks again for anything that did not arrive.

The file is the node's firmware as the node project signs it (`sign_firmware.py --node`; the format is in
`lib/s2o_proto/s2o_fw_sig.h`): the image, its release number, and an Ed25519 signature with the project's key over a
context of its own, `s2o nodefirm v1\n`, so the hub's firmware cannot pass for a node's. The hub refuses an unsigned
file when it is put on it, and keeps the rest whole, signature and all. The node writes the image as it comes and holds
the last 72 bytes back; it starts the update only when the signature is good and the release number is not lower than
its own, and otherwise does not try that file again. A node from before signing writes those bytes after the image,
where nothing reads them, so a signed file updates it too.

## Pairing a node

A node can instead pair with the hub: it finds the hub by itself and gets a key of its own, which no one listening to the
radio can learn, and nothing secret is typed in or printed. Its reports and confirmations are then exactly as above, but
signed with its own 20-byte key instead of the ESP-NOW key, and the hub accepts only that key from it, never the shared
one. A stolen node then gives away its own key only.

The node makes an X25519 key pair (RFC 7748) when it is first set up, keeps the private key, and has the fingerprint of
its public key on a label: the first 6 bytes of the public key's SHA-1, in upper-case hex, as `4F2A-91C7-03BD`. To pair:

1. On the Nodes and pairing page, press **Allow new nodes to pair for 2 minutes**, or **Add a sensor** and choose a
   sensor node, which does the same.
2. The node sends a **hello** to the broadcast address `FF:FF:FF:FF:FF:FF`, on channel 1, then 2 and so on, waiting about
   100 ms on each for an answer, and repeats every few seconds until it is paired.
3. The hub lists the node with its fingerprint. Approve it once the fingerprint matches the label: that check is what stops
   anything else from pairing in its place. The hub makes a folder for each of its inputs, and the page asks where each
   sensor is, such as "Back door", which alerts and notifications then use.
4. The node's next hello is answered as paired, signed with its key. It keeps the hub's MAC address, the channel and the
   hub's public key, and starts reporting.

| Hello, node to hub, 34 bytes | |
|---|---|
| 1 | `4` |
| 1 | The number of inputs, `1` to `16` |
| 32 | The node's public key |

| Answer, hub to node, 43 bytes | |
|---|---|
| 1 | `5` |
| 1 | `0` waiting for approval, `1` paired |
| 1 | The hub's Wi-Fi channel |
| 32 | The hub's public key |
| 8 | When paired, the first 8 bytes of HMAC-SHA1, keyed with the node's key, over the node's own 6-byte MAC address followed by the 35 bytes above; while waiting, zeros |

The node's key is HMAC-SHA1, keyed with the 32-byte X25519 secret the two share, over the text
`sensors2onvif node key` followed by the hub's public key and then the node's: 20 bytes. The node works it out from its
private key and the hub's public key in the answer, and checks the paired answer's signature with it.

A paired hello is answered at any time, not only while pairing is open, so a node that stops getting confirmations can
search the channels again with it and learn where the hub has moved. Any other hello is answered only while pairing is
open. A node that keeps a hub should trust only that hub's public key afterwards, and pair again only when someone asks it
to: something that answered its first hello in the hub's place could otherwise take its alerts. After approval, check
that the node starts reporting: one that paired with something else stays "Not heard yet" on the hub.

The hub's key pair is made once and kept by a settings reset and in backups; the page shows its fingerprint. The node's
key is in `pairing.txt` in its folder; a full backup leaves that file out and keeps the key in its sealed settings
instead, so the key is never in a backup unsealed. Deleting the node's folder unpairs it. Nodes set
up with the shared ESP-NOW key keep working as before.
