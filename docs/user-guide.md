# User guide

Everything the hub does and how to set it, page by page. The [README](../README.md) gets a hub going;
[how-it-works.md](how-it-works.md) is for whoever changes the code, and [protocol.md](protocol.md) describes the
messages between the hub and its nodes.

![The Overview page](images/overview.png)

## Setting up a hub

### From a release

1. Plug the board into a computer, open the [install page](https://sjfaustino.github.io/esp32_sensors2onvif/) in Chrome or Edge, and press **Install** for your
   board, the ESP32-S3 with 16 MB of flash and 8 MB of PSRAM (N16R8), the least the hub needs. It writes the newest release to the whole board, checked against the release's `SHA256SUMS`.
2. Or by hand: download `sensors2onvif-<version>-<board>-full.bin` from the
   [releases](https://github.com/sjfaustino/esp32_sensors2onvif/releases) (`<board>` is `esp32s3`), and
   write it to the board at address 0 with [ESP Tool](https://espressif.github.io/esptool-js/): connect, press **Erase
   Flash**, add the file at address `0x0`, and press **Program**. `esptool.py write_flash 0x0 <file>` does the same
   from a PC.
3. Press the board's **BOOT** button once. The hub then opens its own Wi-Fi network, `esp-alarmhub-setup`, for 15
   minutes, and for as long as someone stays on it. Join it from a phone or laptop, and the setup page opens by itself,
   or browse to `http://192.168.4.1`. If the 15 minutes run out, press the button again.
4. Choose the hub password, then your Wi-Fi network and its password, and press **Save**. The hub restarts and joins
   that network.

<img src="images/setup.png" alt="The setup page of a new hub, on a phone" width="300">

The hub password guards its page, the NVR's login and, from then on, the setup network. Until one is chosen, the setup
network has no password, so anyone in range could set the hub up as their own. That is why it waits for the button,
which only someone holding the hub can press. A board without that button can be built with `SETUP_BUTTON_PIN` set to
`-1` in `include/config.h`; its setup network then opens at once, so set it up as soon as it first starts.

The page logs in with HTTP Digest, which every browser speaks by itself: the user is `admin`, and the password itself
never crosses the network, only a digest of it made for each request, which cannot be sent again. The hub takes no
Basic login on its web port, which would send the password readably. A script that calls the hub's API logs in the
same way, as `tools/hub_login.py` does.

### Status lights

Two LEDs, a green and a red, can tell someone standing by the hub how it is without a phone. They are a choice: a hub
has none until you add them. Wire each from a free pin through a resistor of about 330 ohm to ground, such as GPIO 32
and 33 on an ESP32, then choose their pins under **System > Device info > Status lights**; **Test green** and **Test
red** light each alone for 3 seconds, to check the wiring. The list offers only pins the board can spare, none that
the chip reads as it starts or that its flash, PSRAM, USB or serial port use, and the hub checks again as it starts, so
a backup from another board cannot set a pin this one needs. Choose **Low** for LEDs wired from 3.3 V to the pin.

An RGB LED, a WS2812 such as many ESP32-S3 boards carry on GPIO 48 or 38, can show the same in one light: choose its pin
under **RGB LED**. It is red while the red would be lit, otherwise green while the green would be, and dim. **Test RGB**
shows red, green and then blue, a second each, so a board with its colours in another order shows it. The hub shows
the same, quicker, 0.4 seconds each, every time it starts, so an RGB LED that has failed, or lost a colour,
is seen then. It can be used with the
two LEDs or alone.

| Light | Means |
| --- | --- |
| Green, steady | Armed away, and protecting |
| Green, blinking slowly | Armed home |
| Green, a short flash every 3 s | Disarmed: running, but raising no alerts |
| Red, flashing fast | A sensor is firing now |
| Red, steady | Not protecting: off Wi-Fi, or the NVR not set or not listening, so alerts are not recorded. Green is off. |
| Red, blinking slowly | The setup network is open |
| Red, a short flash every 2 s | A sensor has a problem: silent, a low battery, a weak signal |

### From source

1. Copy `include/secrets.example.h` to `include/secrets.h`. Everything in it may stay empty, and the hub then starts as
   one from a release does. `WIFI_SSID` and `WIFI_PASSWORD` give the first network to try, `WEB_PASSWORD` the hub
   password, and `SETUP_AP_PASSWORD` a fixed password for the setup network instead of the hub password.
2. Flash with `pio run -t upload`, which builds for the ESP32-S3 with 16 MB of flash and 8 MB of PSRAM (N16R8). Build
   from VS Code or PowerShell, because the pioarduino toolchain setup refuses to run under Git Bash.

Should storage fill, the older half of the history gives way, since a report that cannot be saved cannot be confirmed.
The hub sets its storage up only when it is blank, as on a new board. Storage that will not mount is never erased, as
it holds the nodes' keys, the sensors and the history: the hub runs on its built-in pictures, knows no sensors, and the
bar at the top of every page says it is not protecting. Restart it; if that does not help, restore a backup.

### Finding the hub

Open `http://esp-alarmhub.local` from a device on the same network as the hub. The name does not work through a VPN,
and some devices cannot resolve `.local` names. In those cases use the address your router gave the hub, or the one
printed on the serial console once Wi-Fi is up, as `http://<address>/`. Add the hub to the NVR by address, not by name.

### Language

The pages are in English, or in another language the hub has, now Portuguese (European), on a device whose browser
prefers it: a browser set to Brazilian Portuguese gets the European one until there is its own. **Language**, at the foot
of the menu, changes it for that device; each device keeps its own choice. The hub's messages, such as why it refused a
setting, are shown in the same language. Notifications and the daily check have their own language, under Notifications;
the NVR's built-in pictures stay English, and a picture made on the Sensors page starts with words in the page's
language. Each language's words come from the hub once, and the browser keeps them until the hub's firmware changes.

**Look**, under Language, chooses how the pages look on that device: **Automatic** follows the device's light or dark
setting, **Light** and **Dark** keep to one, and **Glass** lays the pages as frosted panels over a field of colour, which
an older phone or tablet may find slow. Each device keeps its own choice, as with the language. Every password field has
an eye at its end that shows what was typed, and hides it again; it starts hidden.

### IP address

**Network > Network** switches between DHCP and a fixed address. A fixed address is used only on the WiFi network the
hub was connected to when it was saved, and other networks use DHCP. If the router cannot be found from a fixed address
about two minutes after joining, the hub restarts and uses DHCP until its next start, keeping the fixed address: a
router that has stopped answering, as while it restarts, looks the same from the hub as a wrong address, and must not
lose a right one.

### Changing the Wi-Fi network

The hub keeps a main and a backup network. It tries the main network for 30 seconds, then the backup for 30 seconds.
On the backup, it looks for the main network every 2 minutes, in the background without leaving the backup, and goes
back to it once it is seen; should the main network then not take it, the wait doubles, up to 30 minutes. So an
outage of the main network, as while its router restarts, puts the hub on the backup only for as long as it lasts.
Each move is logged and sent with node problems, as **on backup network** and **back on main network**, the bar at the
top of every page says so while the hub is on the backup, and so does the daily check: the NVR is usually on the main
network, and gets the hub's alerts only if it is on the backup too.

The NVR decides over the order the networks were saved in. On each network it joins, the hub sees whether the NVR's
address (**Network > NVR**) is on it. On the main network without it, while the NVR does not listen, it looks for the
backup after 5 minutes and tries it; if the NVR's address is on the backup, the backup becomes the main network and
the other the backup, saved, logged and sent as **networks swapped**, naming the new main network. From then on every
start and every outage goes to it first. Only a backup the hub went to for the NVR is made the main network, never one
joined in an outage. An NVR that listens from across a router keeps the hub where it is, and so does one that has
listened there since the hub started, even once it stops: it is across a router, and only switched off. So networks saved
the wrong way round cannot keep the hub away from its NVR. While the NVR does not listen and its address is not on the
network joined, the bar at the top of every page says so, with both; and when the fixed address is saved for another
network, it says that too, as the NVR looks for the hub at that address.

If neither works, or none is saved, the hub opens its own network, `esp-alarmhub-setup`, protected by the hub password.
It uses WPA3, which phones from 2019 on and Windows 10 and macOS from that time on can join; an older device cannot.
With WPA3, someone who records you joining cannot try passwords on their own computer, as they could with WPA2.
A blank hub has no password yet, so its setup network has none either, and opens only for 15 minutes after the board's
**BOOT** button is pressed, as above.
Join it from a phone or laptop and the setup page opens by itself, or browse to `http://192.168.4.1`. Choose a network, and
whether it is the main or the backup. A new main network moves the previous main to the backup. Saved settings replace any
in `secrets.h` and survive reflashing.

The setup network closes as soon as the hub rejoins Wi-Fi, and the hub keeps trying both networks while nobody is connected
to the setup network. Networks can also be changed at any time from **Network > Wi-Fi** on the web page.

To try a phone on the setup network without taking the hub off its Wi-Fi, type `setup-test` and Enter in a serial terminal
on the hub's USB port: the setup network opens beside the Wi-Fi, for 10 minutes and while someone is on it. Join it with
the hub password and the setup page should open; nothing needs saving there. Only devices on the setup network itself get
the setup page, or can save the Wi-Fi without the login: on the main network the pages go on as ever.

## Events and alerts

![The Events page](images/events.png)

**Alarm > Events** lists the last 64 events, kept across restarts, 25 at a time with **Show more** for the rest. Each
event's label has the colour of what it is: red an alert, amber a problem, green the NVR listening again, the arm modes
in their own colours, grey the rest. The time says how long ago; hovering over it shows the date. Choosing a sensor or a
kind of event shows only those; tapping an event says what it means. **Download the full history (CSV)** gives
about the last 5400, in UTC. A download cut short, by a restart or a dropped connection, shows as failed in the browser,
so a complete file is the whole history. `/api/events.csv?sensor=AA-BB-CC-DD-EE-01/1&days=7` gives one sensor's events
over the last days, as each sensor's page uses; either part can be left out. The hub sends one download at a time and
answers 503 to another meanwhile. A sensor can be given a name on the Sensors page, which then appears on the ESP-NOW and
Events pages. Updating from older firmware keeps its history.

A node that stays silent for 3 hours, counted from the last restart if it has not reported since, reports 20% battery or
less, or whose ESP-NOW signal stays below -80 dBm, is logged as an event. The Nodes and pairing page can also raise an NVR alarm for
silence, low battery and nodes stopping together. A sensor that is unplugged, smashed or taken is only noticed once it has been silent that long,
so it should be a little over the time between the node's regular reports. A node that says how often it reports (see
"Node info" below) sets it for you; otherwise, or to change it, set **Report this node silent after** under its Node
settings, from 1 minute to 7 days.

A node that sends node info is also logged when it restarts for a fault, such as a crash, its watchdog or a brownout:
**node restarted by a fault**. That shows a weak battery or a bad wire before the node goes silent. From its battery
readings the hub works out how long the battery will last, shown on the Nodes and pairing page, and logs **battery running out**
once that is under a week. It keeps a reading every 6 hours in `battery.txt` in the node's folder, and needs the hub's
clock set, at least 4 readings over 3 days, and a fall of at least 3 points. A rise of 10 points or more, a new or
recharged battery, starts the readings again. A node on a solar panel that keeps up gets no forecast from these.

### Solar nodes and the weather

A node whose firmware reads a solar charger says, with each report, its battery's voltage and whether it is charging,
full or not. Wire the charger's **CHRG** and **DONE** outputs (a CN3791 pulls each low: CHRG while it charges, DONE once
full) and, if you like, the panel's voltage through two resistors, the upper twice the lower such as 200k and 100k,
then choose those pins under the node's **Hardware** on the Sensors page, beside the battery's.

Each day the hub keeps, in `solar.txt` in the node's folder, the battery's lowest, highest and last percent, how long it
charged and was full, and what it lost over the night, when the panel cannot help. Enter the hub's place, its latitude
and longitude, under **Weather, for solar nodes** on the Nodes and pairing page: the hub then reads the sunshine of the
last fortnight and the coming week from Open-Meteo, free and without an account, a few times a day, on Telegram's
connection between its messages. After 3 whole days it knows what the node uses a day, what each MJ/m² of sunshine
gives it, or, if the battery was always full, the least sunshine that filled it; the Battery card on the sensor's and
the node's pages then shows how long it lasts without sun, the coming days with their sunshine and the battery
forecast at each one's end, and its last fortnight.

The hub logs and sends **battery to run low** once a coming day's battery is forecast at 10% or under, until the
forecast is above 20% again; and **not charging** when the panel did not charge it on 2 sunny days in a row (3 days
without the weather), as one covered, dirty, broken or stolen would. Both show on the Overview, in the daily check and
in `/status`. Without the place the hub still learns, but cannot see cloudy days coming.

Batteries run out one node at a time. When two or more nodes that had been reporting steadily stop together, within
half an hour of each other, the hub logs **possible jamming** as one of its own events, with how many, and sends it with
node problems; with the Nodes and pairing page's NVR alarm on, the NVR records it as an alert from each of them. A node counts as
stopped once its regular report is a fifth of its report time late, and a minute more, so how soon this is noticed
depends on how often the nodes report: every 10 minutes, the nodes' default from their 0.4.0, about 12 minutes; every
2 hours, as earlier nodes did, about two and a half hours, little sooner than "went silent". Each node's Node settings
can change it. Only nodes that say
how often they report, or are told, count, and only once they have reported since the hub started.

A sensor that fires 20 times within an hour is logged once as **firing often** and sent with node problems: it is more
likely faulty or badly aimed than watching that many intruders, and its alerts bury the real ones. Every alert still
goes to the NVR. It can be logged again after an hour with fewer than 5.

The hub cannot report its own death: while it has no power or no Wi-Fi, nothing reaches the NVR, and the hub logs how long
it was off only once it is back. Turn on the NVR's video-loss alarm for the hub's channel so the NVR notices, and power the
hub from a small UPS. On a computer that stays on, `python tools/watch_hub.py <address>` asks the hub every minute and,
after 5 minutes without an answer, sends where the hub's Notifications send, saying why it may be, such as no answer to
ping and no board on the computer's USB; again every hour while it stays silent, and once when it is back. It says
nothing while the computer itself is off its network, or asleep.

The hub checks that each alert reached the NVR: an alert counts as delivered only once the NVR has been shown it, by a
push that got there or, for an NVR that pulls, by asking while it was on. One not shown within 12 seconds gets **Alert
not delivered** in the history, and Notifications sends it; the alert is kept, and once the NVR listens again it plays as a past event, so the NVR
still records that something happened. Set the NVR's address on the NVR page, or any device subscribed to the hub's
events counts as the NVR; the page warns at the top until you do. Past events, and alerts kept for the NVR, play only while the NVR is listening, so after a power cut they wait for it to
reconnect instead of being logged as missed. Alerts waiting for the NVR that were only tests can be dropped with
`POST /api/waiting/clear`, logged in; it is refused while an alert is on, and logged as **waiting alerts cleared**.
When the NVR has not been listening for 3 minutes,
the hub logs **NVR stopped listening**, and **NVR listening again** when it is back. If the hub rejoins its Wi-Fi after
losing it, it logs **network lost** with how long, because someone may be keeping it off on purpose.

Delivered is all the hub can see. Whether the NVR then records depends on its own settings for the hub's channel: motion
detection on, and recording and logging on motion. Check them when adding the hub, and check a recording after any NVR
update or reset.

Each time the hub starts it logs **Hub started** with the reason, such as a power cut or a firmware update, and how long
it was off, to within 10 minutes after a power cut. Three starts within an hour that nobody asked for, such as crashes,
watchdog restarts or power cuts, are logged as **restarting often** and sent like the hub's other events, as something
keeps stopping it. Updates, the restart button and new settings do not count.

The Events page can show one sensor's events, or only alerts, problems or the hub's own events.

**Alert settings** under each sensor on the Sensors page set how long its alert lasts, instead of the hub's 10 seconds, and
quiet hours in local time. During quiet hours that sensor's alerts are logged as "alert in quiet hours" but are not sent to the
NVR or to Notifications. Quiet hours need the clock to be set; until it is, alerts always go through. **Camera to look at**
names the NVR camera that covers the sensor, such as "Camera 3, garden": its alert notifications end with "Camera:
Camera 3, garden", the JSON has it as `camera`, and the Events page shows it beside each alert, so you know which recording to
watch. The settings are kept with its name in `sensor.txt` in the sensor's folder.

The whole hub can be disarmed, on the Overview page or from Home Assistant. Disarmed, every alert is logged as "alert while
disarmed" but is not sent to the NVR or to Notifications, and every page says so at the top. A late report of something
that happened before the disarm still goes through, and so does one whose time is not known. Arming and disarming are
logged as hub events, with where they came from. The setting survives restarts and resets to armed with the other
settings; it is not in backups, so restoring one never disarms the hub.

The hub can also be **armed home**, for when someone is in: each sensor's Alert settings mark it as perimeter, the
default, or interior. Armed home, an interior sensor's alerts are logged as "alert while armed home" but not sent to the
NVR, while perimeter sensors count as when armed away. A late report counts if what it reports happened while its sensor
still counted: for an interior sensor, before the hub left armed away; for a perimeter one, before it was disarmed.

A disarm can last a set time, from 30 minutes to a day, after which the hub arms itself again and logs "armed" from the
re-arm timer, armed away, so forgetting to arm it cannot leave the house unwatched. The Overview page asks how long each time;
**A disarm from Home Assistant lasts** sets how long one from Home Assistant does. "Until armed again" turns the timer
off. A timed disarm survives a restart, but if the hub cannot tell how much of it is left, because its clock was not set
when the disarm began or is not set within two minutes of the restart, it arms itself at once.

**Alarm > Overview**, the page the hub opens on, starts with the alarm's state in large type and its colour: red for
armed away, amber for armed home, green for disarmed, with an icon and words that say the same, and the buttons to
change it below. The mode's own button is filled in. A change is confirmed in a notice at the foot of the page, with
**Undo** to go back to the mode before; a disarm asks first, in the page. Under it, **Right now** lists any alert
running, the radio nodes at a glance, such as "3 nodes: 2 well, 1 silent", in red when one is silent and amber for a
low battery, a weak signal, a restart for a fault in the last day, or a battery that runs out within a month, with a
link to the Nodes and pairing page, any sensor that is silent, on a low battery,
on a weak signal or having messages refused, and the last alert, and **Connections** whether the NVR is listening, whether
Telegram is sending, and how the web address and Home Assistant are set up. **Nodes** lists each paired node on a line:
its signal in bars, the name of its first sensor, what it is, its signal in dBm, whether it is in Long Range and its
battery, and how it is, such as Well, Weak signal or Silent; each opens its node's page. The summary of what happened
since arming names each sensor once, as "Gate 3 times, 02:15 to 02:17"

The settings pages group their fields in cards, each with its help under the field and its **Save** at its foot. Once
something in a card is changed, a bar at the foot of the page says the changes are not saved, with **Save** and
**Discard**; going to another page meanwhile asks first. Lists show grey bars while they load, and an empty one says what
to do, with a button that does it.

**Log out**, at the top right of every page, makes this browser forget the hub password, so the next page asks for it
again; use it on a computer that others use. Every page works from the keyboard: Tab moves between the controls, the
first Tab offers to skip past the menu, and the menu's groups open with Enter.

The bar across the top of every page shows the hub's name and the alarm's state in the same colours, and links to the
Overview. A line below it sums the hub up: green when all is well, yellow when something needs attention (disarmed, a
sensor problem, or setup left to do, such as the NVR's address), red when the NVR is not listening, so alerts are not recorded.
The NVR counts as not listening once an alert pushed to it does not get there, once it has been quiet for 10 minutes,
or a minute after the video it keeps open stops and does not start again, as when its power is cut.
It is red too once the hub has not answered for 15 seconds, as when it is unplugged, with the time it last did: a page
left open never goes on saying all is well about a hub that has gone.
It leads to what it is about: the NVR page when the NVR is not listening, otherwise the Overview, where it shows the setup
steps left. Until everything is done, the Overview starts with **Getting started**: the next step left,
what to do and why, and a button that goes there. The steps are a hub password of your own rather than one built into
the firmware, the clock set, the NVR's address set and the NVR listening, a sensor heard, a test alert's recording
found on the NVR in the last month, notifications or Home Assistant, a daily check, and a sealed backup from the last month with every paired node
in it, which a node paired since asks for again. **Hide for now** puts them away; they stay listed under
**Ready to protect?** at the foot of the Overview, with a link to put each right and one to show them a step at a time
again. Both go once all are ticked, and come back if one slips.

Below it, **For production** lists what only you can check, on the NVR, before the hub guards a home day to day, and
keeps what you say on the hub: that the NVR alarms when the hub's channel loses video. A hub that is unplugged, broken
or taken cannot say so itself, but its video stops, and the NVR's video-loss alarm, with a notice to your phone or the
NVR's buzzer, says so for it. It never counts as a setup step left, so it does not nag while the hub is set up.

The pages follow the device's light or dark setting, and on a phone wide tables scroll sideways.

<img src="images/phone-dark.png" alt="The Overview on a phone set to dark, with the next first step" width="300">

**Alarm > Walk test** is for walking the property with a phone. **Start on every node** turns on every node's walk
test for 10 minutes; each sensor that sees you is ticked, with its signal and how long the hub took to hear it, while
each node's light blinks its signal too. Sensors still waiting at the end may not cover where you walked. Alerts still
reach the NVR meanwhile. With a floor plan, the walk test shows it too, each sensor lighting up as it fires. Below,
**What a node's light says** lists its blinks: after each report 3 green for a strong signal, 2 yellow for a fair one,
1 red for a weak one, and red for a second when the hub did not confirm; while pairing, 1 yellow again and again while
it looks for the hub, 2 yellow once the hub has it, and 3 green once paired. A light of one colour gives the same counts.

![The Walk test page](images/walk.png)

**Alarm > Floor plan** shows a picture of the property with each sensor where it is: red while it fires, amber with a
problem, grey until it is first heard. **Choose a picture** takes any image, such as a photo of a drawing or a
screenshot of a map; the browser makes it a JPEG of at most 30 KB, as the hub keeps it in its picture buffer, smaller
and coarser until it fits. Then choose each sensor and tap where it is. The hub keeps the picture as `plan.jpg` and the
places as `plan.json`, at the top of its storage, and a full backup carries both. Tapping a sensor on the plan opens its
page. Where sensors sit close together, a label that would cover another shows only its initials, or on the Timeline
its step numbers, and moves aside until it is clear; its whole name shows when you point at it.

Under the plan, **Show how well the hub hears each one** colours each sensor by its node's signal instead, in the steps
the pages and the node's light use: strong, good, fair, or weak (below -80 dBm, or weak on average), each spot with its
dBm and any refused messages. It shows where the radio struggles, and, with a node held where one might go, whether
the hub would hear it there.

**Alarm > Timeline** shows the path someone took: the sensors that fired, in order, on the floor plan. Activations less
than 5 minutes apart make one incident; the newest is shown first, and ◀ ▶ or the list go to the others, over the last
day or week. Each sensor's spot carries the numbers of its steps, an arrow leads from each sensor to the next, the
latest strongest, and **Play** goes through the incident a step at a time; tapping a row shows the path up to it. Each
step is placed when it happened, as the sensor said, so an alert a node kept and sent later still falls where it
belongs; one whose age the sensor did not give is marked "about". **Only while armed** leaves out what fired while
disarmed or armed home. A sensor not on the plan is named under it. A sensor that did not fire is a small grey dot,
its name shown when you point at it, so the path stands out; one ringed in amber was silent during the incident, so it
could not have seen anything (one that fired is never counted so), and is named under the plan too. The hub knows from its history: it logs when a sensor
goes silent, and "heard again" when it reports once more. **Show the path**, by each sensor's alert on the
Events page and the last alert on the Overview, opens its incident. A walk test makes a path to try it with.

Where a sensor has a camera brought in from the NVR, the hub asks the NVR, reading only, what it has around the
incident: for each step, whether that camera was recording then, and whether the camera's own motion detection saw
something too; for a live alert, whether the NVR's log has it. The NVR's clock is read and matched to the hub's, so the
times agree even when the NVR's is off. The hub asks the NVR only about incidents of up to 6 hours, and reads up to 8
pages of its log.

**Save report** saves the incident shown as a page of its own, for the police or an insurer: the plan with the whole
path, each step with its date, time, sensor and what the NVR has then, the sensors silent during it, and under
**Video to keep** each recording of a sensor's camera to export from the NVR before it records over it. The page needs
nothing from the hub, so it opens in any browser, and prints to PDF from there. Its times are in the time zone of the
phone or computer that saved it, and it says which.

Each sensor has a page of its own, opened by its name anywhere: on the Overview, the Events and Nodes and pairing pages,
and the floor plan. It shows how the sensor is now, when it fired over the last 7 days by hour of the day, its battery
readings over time, and its latest events, each explained, with a button for a test alert.

**Test everything**, on the Overview, sends a test alert from a sensor you choose and checks each step it takes: that
the hub sent it, that the NVR was listening, that Notifications delivered its message, and that Home Assistant is
connected. It ends by asking you to find the recording on the NVR, the one step the hub cannot check: **Yes, it
recorded** keeps when, which the Overview's steps count; **No recording** lists what to set on the NVR. The NVR page
lists the same, with the hub's own address and port: the hub added as an ONVIF camera, motion detection on for its
channel, recording and logging on motion with a schedule that covers every hour, and recording on with room on the
disk. Each is what any ONVIF NVR needs, whatever its menus call them.

Under its arm controls the Overview says what happened since the hub was armed, or, once disarmed, while it was:
"While armed, 23:10 to 07:02: 2 alerts, Back door 02:14, Gate 02:15; all reached the NVR". It reads the latest 64
events, so after a busy night it says "at least". On the Events page, tapping an event says what it means and what to
do; the Overview's problems carry a short next step too. They are listed a line for each kind, such as **Silent**,
then the sensors by name, the first five and **and N more** for the rest.

**Send test alert**, in each sensor's Alert settings and as a button on each sensor in Home Assistant, makes a real alert
from that sensor, whatever the alarm is set to: the NVR records it with that sensor's picture, the hub checks the NVR got
it, and Notifications and Home Assistant get it as `test alert`. Use it after changing the NVR, the network or an
automation, and check that a recording appeared. It is logged as a test, so it is never mistaken for a real alert.

## Notifications

![The Notifications page](images/notify.png)

**Sensors > Notifications** sends each alert, and optionally each node problem, to a server on your network. A message
its server does not take, as while Home Assistant or the router restarts, is sent again: an alert or a problem 8
times, each wait three times the last, from 10 seconds up to 10 minutes, about 37 minutes in all; a note such as
**armed** or the daily check 3 times, 10 seconds apart. A message the server refuses for what it is, with an HTTP 4xx
other than 408 or 429, is dropped at once rather than holding back the rest. While the hub is off its network nothing
is tried, so no try is spent where it cannot get through. The ones after it wait their turn; up to eight wait at a
time. Messages still waiting when the hub restarts are lost with it, and the **hub started** event says how many. When eight wait, as while the server is away for a while,
the oldest of the least urgent makes room for a more urgent one, so an alert is never lost to a note such as **armed**.
**Send to** chooses how:

- **ntfy**: a self-hosted [ntfy](https://ntfy.sh) server passes each message to the ntfy app on your phone. The address
  ends with the topic, as `http://192.168.1.10/alarm`; subscribe to that topic in the app. Each message has a title,
  such as `Alert: Gate`, and a priority: alerts and alerts the NVR missed are urgent, node and hub
  problems high, a test alert middling, and arming, the daily check and the weekly summary low. Give an access token if
  the topic needs one.
- **Gotify**: a [Gotify](https://gotify.net) server and its phone app. The address ends with `/message`, and the token
  is an application's, from Gotify's Apps page. Alerts arrive with priority 10.
- **Home Assistant, Node-RED or other (JSON)**: the hub posts JSON like
  `{"event":"alert","sensor":"AA-BB-CC-DD-EE-01/1","name":"Gate","battery":80,"camera":"Camera 3","time":"2026-11-11T18:00:12Z","hub":"esp-alarmhub.local","message":"🚨 Alert: Gate
Camera: Camera 3"}`.
  In Home Assistant, use a webhook trigger, at `http://<Home Assistant>:8123/api/webhook/<id>`.
- **Other (plain text)**: just the message.

Every message is written to be read on a phone: an icon and a short heading on its first line, such as "🚨 Alert: Gate",
"🔇 Gate went silent" or "🔒 Armed away", then on the lines under it what it means and what to do. Sensors are named as
you named them; the node's address, the hub's name and the event's English name are in the JSON (`sensor`, `hub`,
`event`), for automations. The daily check and the weekly summary come in sections, a line each: the counts, then the
sensors with a problem, then what the NVR says. Where the format has a title, it is the heading.

**Telegram** sends the same messages, chosen the same way, to a Telegram chat, beside the address above or instead of
it, straight to Telegram over https with nothing else to run. In Telegram, make a bot with @BotFather and copy the token
it gives. Paste it in **Bot token** and save, send your bot any message, then press **Find my chat**: the hub asks
Telegram who wrote to the bot, and lists them. Choose your chat and save again; **Send a test** then reaches it. Alerts,
problems and test alerts come with a sound; arming and disarming, the daily check and the weekly summary come silently.
Telegram's messages have a queue of their own, sent again as the others are; when Telegram asks the hub to wait, as
when too many were sent, the hub waits that long. A refused token or an unknown chat is said under **Status**. The hub
checks Telegram's certificate against the root certificates in its firmware, and sends from its second core, so a slow
or missing Telegram never holds up an alert reaching the NVR. Telegram needs the internet: cut off, its messages wait.

**Accept commands from this chat** lets you command the hub from that chat. They are in the app's **/** menu too:

| Command | What it does |
|---|---|
| `/status` | How it is armed, whether the NVR is listening, the nodes heard, problems, the last alert, the outside check |
| `/away`, `/home` | Arm away or home |
| `/disarm` | Asks first, with buttons: until armed again, for 1 h or for 8 h, or cancel |
| `/snap` | Buttons for each camera with a picture; the one pressed sends its picture now. `/snap D13` asks it at once, by the start of its name |
| `/sensors` | Each sensor and its state |
| `/help` | The commands |

Only the saved chat is obeyed: anything from another is ignored and not answered, so the bot tells a stranger nothing. A
command sent while the hub was off, or more than 2 minutes before it arrives, is not acted on, and a disarm question's
buttons last 5 minutes. Disarming is refused unless **Allow disarming from Telegram** is ticked as well, and even then
always asks first; arming home from away needs it too, as home watches less. Each change is in the history as from
Telegram. The hub listens on a connection of its own, so a command is answered within a second or two and the
messages never wait for it; while on, it takes one of the hub's 6 shared connections, leaving 5 for the pages. **Find
my chat** then lists the chats that wrote while it listened, as Telegram gives a bot's messages to one reader only; for
the same reason, a bot can command only one hub.

With commands on, each alert in Telegram comes with buttons, taken for a day; the alert then changes to say what was
done:

- **Disarm** asks first, as `/disarm` does. It is there only when disarming from Telegram is allowed.
- **Mute 1 h** stops that sensor's alert messages, Telegram's and the web address's, for an hour: for a sensor you know
  is set off, such as by a gardener at the gate. Its alerts still reach the NVR, which records them, the history and Home
  Assistant: only the messages stop. The Overview, the sensor's page, `/status` and the daily check show it muted, with
  **Unmute**; so do the alert in Telegram and `/unmute`. A restart ends every mute.
- **It was me** notes in the history that the sensor's alert was caused by you. It changes nothing else.

Each is in the history: `messages muted`, `messages unmuted` and `it was you`.

A photo follows each alert in Telegram, from the camera that covers the sensor. On the NVR page, bring the cameras in
from the NVR and **Test** the ones you want, so the hub knows where each gives its picture (some give none at all, such
as TP-Link's Tapo cameras, which give only video; a sensor on one of them sends no photo); then, in a sensor's **Alert
settings**, choose one of them as its **Camera to look at**. When that sensor's alert is sent, or a test alert, the hub
fetches the camera's picture and sends it after the message, captioned with the alert and the camera.

A camera gives a picture of each of its streams: the main stream's, large and sharp, and the sub-stream's, smaller. **Test**
tries every address the camera may give one at (ONVIF's for each of its profiles, and each make's usual ones) and keeps
the largest picture as the main stream's and the smallest as the sub-stream's; the NVR page shows both sizes, or one when
the camera gives only one. In the sensor's **Alert settings**, **Photo from the camera's** chooses which: the main stream
unless you choose the sub-stream, which is smaller and so reaches Telegram sooner. Test a camera again after changing its
streams' sizes. Some cameras give their picture only from the sub-stream, at a size that changes when the NVR or a viewer
asks the sub-stream for more, so the same photo may come larger one time than the next. The message never
waits for it: a slow or missing camera only means no photo, which the NVR page then says. A camera sends at most one photo
every 10 seconds, as the next would show the same; an alert from the past, played back later, sends none, as a picture
taken now would not show it. Photos are sent again as alerts are when Telegram cannot be reached. A camera that cannot be
reached, or gives no picture, is tried twice more, 4 seconds apart, as cameras drop off the network for moments; one that
fails every try is named in the next daily check, under "Photos that could not be taken", with how often and why.

A saved token is never shown again; leave the field blank to keep it, or tick **Forget the saved token**. Other services
on the internet, such as Pushover or ntfy.sh itself, need https, which the address above does not take: reach them
through a server on your network, such as Home Assistant or a self-hosted ntfy that forwards to ntfy.sh. Events are `alert`, `delayed alert`, `went silent`, `low battery`, `weak signal`,
`node restarted by a fault`, `battery running out`, `possible jamming`, `firing often`, `alert not delivered`, `delayed alert not delivered`, `NVR not listening`,
`NVR listening again`, `hub started`, `network lost`, `on backup network`, `back on main network`, `time refused`, `waiting alerts cleared`,
`node update stopped`, `node update undone`, `node lost alerts`, `signal dropped`, `networks swapped`, `battery to run low`, `not charging`, `armed`, `disarmed` and `test`.
The hub's own events have `"sensor":"hub"` and an empty name, and give the reason a hub started as `"detail"`. An alert not delivered is sent
whenever alerts or node problems are; the hub's own events are sent with node problems.
**Daily check at** sends one message a day at that local time, as event `daily check` from `"sensor":"hub"`: how many
nodes were heard in the last day (`nodes`, `heard`), the sensors with a problem (`problems`), the day's alerts and how many
did not reach the NVR (`alerts`, `notDelivered`; `allCounted` is false when more happened than the hub keeps in memory),
whether the NVR is listening, how the hub is armed, and how long since the last test alert (`testAgo_s`). Once that is
over a month, or none is known, it asks for a test alert from the Overview, so the reminder reaches the phone. It also
gives the least free memory since the last daily check, and how many web and video connections were open then
(`memoryLow_kb`, `memoryLowWeb`, `memoryLowVideo`), and says so in words when it fell below 40 KB. It shows
the system works; if it stops arriving, the hub is off, cut off from the network, or its clock is not set. Leave the time
empty for none.

Once the cameras are brought in from the NVR, the daily check and the weekly summary also say what the NVR itself
knows, as `nvr`, read from its log, disk and channels over NetIP with its saved login, reading only. The daily check says
only what is wrong over the last day:
- a camera that lost its video for 10 minutes or more in all, with how often and for how long;
- one covered, as the NVR's **Video Blind** alarm notes it;
- one not recording, or without video now;
- a disk error, or no disk;
- an NVR restart, or its disk cleared.

With nothing wrong it says "NVR: no problems". The weekly summary also gives the disk's free space and how many days of
recordings it holds, every camera that lost video, however briefly, and the motion each camera's own detection logged
(the hub's channel left out, as its motion is the hub's alerts). A camera that lost its video is a gap in the recordings,
so check its cable and power. Where the NVR logged video lost twice with no "back" between, as it can around its own
restart, the hub asks for that camera's recordings between the two: one that starts in between is when the video came
back, as a camera without video records nothing. The NVR notes video lost and covered only for the channels its alarms are turned on for,
under Alarm > Video Loss and Video Blind. Reading the NVR takes a few seconds and the message waits for it; when the NVR
cannot be read, it goes anyway and says why.

**Language of the messages** words every notification, the daily check, the weekly summary and Home Assistant's
`message` in English or in Portuguese (European). The event's name, such as `alert` or `daily check`, stays English
in either, as automations match it.
**Weekly summary** sends one message a week on that day and local time, as event `weekly summary`: the week's alerts and
how many did not reach the NVR (`alerts`, `notDelivered`), the sensor that fired most (`busiest`, `busiestAlerts`),
the alerts only logged while disarmed, armed home or in quiet hours (`held`), test alerts and problems reported
(`tests`, `problems`), the batteries forecast to run out within a month (`batteries`), the problems now
(`problemsNow`), whether the NVR is listening, how the hub is armed, and the last test alert. It is counted from the
history on storage, up to 2000 events; `allCounted` is false when the history did not reach back a week.
**Send the weekly summary now** sends one at once, to see what it says.
The address must be `http://` with an IP address, because the hub has no name lookup or TLS for this. Messages go one at a
time; up to 8 wait, and the page shows how the last one went.

### Outside check

A hub that is unplugged, stolen, broken or cut off from the internet cannot say so itself, and the daily check only
shows it a day later, by not arriving. **Outside check** fixes that: the hub calls a check-in service's address every
few minutes, and the service, outside your home, tells you when the calls stop.

To set it up with [healthchecks.io](https://healthchecks.io), which is free for up to 20 checks:

1. Make an account, and add a check with a **period** of 5 minutes and a **grace time** of 10 minutes.
2. Under **Integrations**, add **Telegram** and follow its steps, so its messages reach your phone.
3. Copy the check's address, as `https://hc-ping.com/…`, into **Check's address** on the Notifications page, choose
   **Every** 5 minutes, and save. The first call goes at once; **Send a check now** sends another.

While the hub is not protecting, because the NVR is not set or not listening, or its storage could not be read, each
call tells the service something is wrong instead: healthchecks.io's address with `/fail` after it. The service then
warns you too, whether or not the hub's own messages get through. The hub tells it at once when that changes, but not
more often than every 30 seconds. Being disarmed is not a problem: that is your choice.

The card shows how the last call went, and the Overview's Connections card and **Ready to protect?** show whether it is
getting through. The daily check says when it is not. A call that fails is tried again at the next interval, with no
pile-up. The calls go after Telegram's messages ready to go, and a service that does not answer is given up on after 5
seconds, so it never holds up an alert. The address is never shown again once saved, as anyone who has it could report
for the hub; it is kept in the sealed backup only. Any service that takes a call to an address works: `http://` or
`https://`, with a name or an IP address. An Uptime Kuma push address (`…/api/push/…`) is told `status=down` while the
hub is not protecting.

## Home Assistant

**Sensors > Home Assistant** connects the hub to an MQTT broker, and Home Assistant then finds the hub and each
sensor by itself. In Home Assistant, install the Mosquitto broker add-on and the MQTT integration, make a Home Assistant
user for the hub, and enter the broker's IP address, that user and its password here. The hub has no name lookup, so the
address must be an IP address, and the connection is not encrypted. Without a user, the hub takes no disarm from Home
Assistant, nor a change from armed away to armed home, which stops the interior sensors' alerts: a broker anyone can
use would let anything on the network do either. Arming a disarmed hub and test alerts still work.

Home Assistant then shows:

- **The hub**, with an Alert sensor that is on while any sensor's alert is, an NVR listening sensor, an Alarm panel, and
  an Events entity for the hub's own events: `hub started`, `network lost`, `NVR not listening`, `NVR listening again`,
  `armed`, `armed home` and `disarmed`. The Alarm panel arms away or home and shows disarmed, armed away, armed home,
  or triggered while an alert is on, works with
  Home Assistant's alarm cards and keypads, and asks for no code, so limit who can use it in Home Assistant. A disarm from
  it lasts the hub's re-arm time, and the hub state's `rearm_at` says when it ends. Anyone who can publish to the broker
  can use the panel too, so give the broker a login. The Armed switch of earlier firmware is taken away.
- **The hub's health**, as diagnostic sensors on the hub, sent every minute: free memory, the lowest it has been, the
  largest free block and the smallest that has been since the start, the work dropped for lack of memory, ESP-NOW
  messages dropped while busy, the Wi-Fi signal, and when the hub last started. Home Assistant keeps their history, so
  memory that keeps shrinking over days shows long before it matters.
- **Each sensor** as its own device, named as on the Sensors page, with Alert (on for as long as the NVR is shown the
  alert), Battery, Signal, Problem (silent, low battery or weak signal) and an Events entity carrying every event of
  its history, with the same names as the Events page, and a Send test alert button.

The hub leaves "offline" with the broker as its last will, so Home Assistant marks the hub and every sensor unavailable
the moment the hub's connection drops: from a power cut, a crash, or someone keeping it off the network. An automation on
that is the warning the hub cannot send itself. Events are sent with MQTT's acknowledgement, and one not acknowledged is
sent again after reconnecting; up to the newest 64 wait while the broker is away. Past events replaying for the NVR are
not shown as alerts, since they are not happening now; they arrive as `delayed alert` events instead.

The topics are under `sensors2onvif/<serial number>/`, and the discovery messages under `homeassistant/`. A sensor
deleted on the hub is taken away from Home Assistant too, unless the hub restarts before it next reaches the broker; then
delete it in Home Assistant.

### Automations to start from

Home Assistant names each entity after its device and itself, such as `alarm_control_panel.esp_alarmhub_alarm` for
the hub's panel and `event.sensor_02_00_00_00_77_01_1_events` for a sensor's events; check yours under Settings >
Devices & services > MQTT, and replace the names below. `notify.mobile_app_phone` is the Home Assistant app on your
phone. Paste each under Settings > Automations & scenes > Create automation > Edit in YAML.

The hub gone, which it cannot report itself: a power cut, a crash, or someone keeping it off the network.

```yaml
alias: Alarm hub offline
triggers:
  - trigger: state
    entity_id: alarm_control_panel.esp_alarmhub_alarm
    to: unavailable
    for: "00:02:00"
actions:
  - action: notify.mobile_app_phone
    data:
      title: Alarm hub offline
      message: The hub has been off the network for 2 minutes. Alerts are not reaching the NVR.
```

An alert while armed, saying which sensor. List each sensor's events entity.

```yaml
alias: Alarm alert
triggers:
  - trigger: state
    entity_id:
      - event.sensor_02_00_00_00_77_01_1_events
conditions:
  - condition: template
    value_template: "{{ trigger.to_state.attributes.event_type in ['alert', 'delayed alert'] }}"
actions:
  - action: notify.mobile_app_phone
    data:
      title: Alarm
      message: "{{ trigger.to_state.attributes.message }}"
```

Problems: a sensor silent, on a low battery or a weak signal, a node restarted by a fault or its battery running out,
a node's update stopped or undone, nodes stopping together, a sensor firing often, an alert the NVR missed, or the NVR not listening.

```yaml
alias: Alarm problem
triggers:
  - trigger: state
    entity_id:
      - event.sensor_02_00_00_00_77_01_1_events
      - event.esp_alarmhub_events
conditions:
  - condition: template
    value_template: >-
      {{ trigger.to_state.attributes.event_type in ['went silent', 'low battery', 'weak signal',
         'node restarted by a fault', 'battery running out', 'possible jamming', 'firing often',
         'alert not delivered', 'delayed alert not delivered', 'NVR not listening', 'time refused',
         'waiting alerts cleared', 'on backup network', 'node update stopped', 'node update undone',
         'node lost alerts', 'signal dropped'] }}
actions:
  - action: notify.mobile_app_phone
    data:
      title: Alarm problem
      message: "{{ trigger.to_state.attributes.message }}"
```

Armed away when everyone has left, and armed home late at night if still disarmed. Disarming is left to a person on
purpose: a phone's location can be wrong.

```yaml
alias: Arm when everyone leaves
triggers:
  - trigger: numeric_state
    entity_id: zone.home
    below: 1
actions:
  - action: alarm_control_panel.alarm_arm_away
    target:
      entity_id: alarm_control_panel.esp_alarmhub_alarm
---
alias: Arm home at night
triggers:
  - trigger: time
    at: "23:30:00"
conditions:
  - condition: state
    entity_id: alarm_control_panel.esp_alarmhub_alarm
    state: disarmed
actions:
  - action: alarm_control_panel.alarm_arm_home
    target:
      entity_id: alarm_control_panel.esp_alarmhub_alarm
```

The last block holds two automations; paste each part separately.

## ONVIF thumbnails

ONVIF clients ask the hub for a JPEG of the current picture. The hub stores only H.264 and cannot convert it, so the browser
saves a small JPEG beside each picture it uploads. **Create missing thumbnails** on the Sensors page makes them for pictures
that have none. A picture without a thumbnail shows the built-in All Clear, Alert or Past Event image instead.

## Security

One hub password, with the user name `admin`, protects the web page, ONVIF, RTSP and the setup network. It is chosen
on the setup page the first time, and can be changed, but not turned off, under **Network > HTTP**; a new one
has 8 to 63 characters. A hub built from source can take its first one from `WEB_PASSWORD` in `secrets.h`. An NVR needs
the same user and password on its channel. ONVIF clients may ask for the clock and capabilities before logging in, as
ONVIF requires. A hub that has no password, from an older firmware that could turn it off, asks for one at the top of
every page until it has one; meanwhile anyone on the network could change it and watch its video. Alerts reach the NVR
all the same.

HTTP sensor reports need `&token=<value>`. The hub makes a token the first time it starts and shows it on the HTTP page.
ESP-NOW reports are signed with a separate key instead; see "Sensor input over ESP-NOW".

Ten wrong passwords in a row from one address lock it out for a minute, then longer for each further one, up to 15
minutes; many addresses guessing at once share one such count, so more addresses do not mean more tries. The web page answers only to the hub's address, its own name with `.local` or a home router's usual ending,
and the **Other names** on the HTTP page: add the name your router gives the hub there if you use it. A refused name
gets a reply saying so. Details are in [docs/how-it-works.md](how-it-works.md).

Passwords travel over the network unencrypted, as HTTP, ONVIF and RTSP between local devices usually do, and are kept on
the hub's flash unencrypted, so someone who takes the hub can read the Wi-Fi password, the hub password and the ESP-NOW key.
Keep the hub out of reach.

## System

![Maintenance](images/maintenance.png)

**Maintenance** schedules a restart, updates the firmware from a `firmware.bin` file, dropped on the page or chosen, with
the upload's progress, downloads and restores a settings backup, and makes and restores a full backup, both sealed with a
passphrase you choose. When a newer release is out, **Firmware update** says so, with a link to what is new and to
the file for this hub's board, to download and drop in. The browser asks GitHub at most once a day; the hub itself never
reaches the internet. What stops the hub or cannot be undone is together at the foot, under **Danger zone**: restarting
the hub now, making new keys, clearing the event history, and resetting the settings; each asks first. Clearing the
history deletes every event, alerts, problems and the hub's own; the first event left, **history cleared**, says when and
from where, and is sent as the hub's events are, so clearing it never goes unseen.
A scheduled restart waits while an alert is on, so it never cuts an NVR record short; if the alert has not ended within
30 minutes, that restart is skipped until the next time.
The hub takes only firmware signed with the project's key, as each release's `.bin` is, so the hub password alone
cannot put other firmware on it; anything else is refused and nothing changes. Nor does it take a release older than its
own, which may have faults since fixed. A firmware built by someone else, or an older one, can be put on over the
board's USB cable, as a new hub is set up.
A new firmware is kept only once it has done the hub's work: stayed on the network for a minute, started ESP-NOW, and,
if the NVR was listening when the update began, got it listening again. If it crashes, stalls or loses the network
first, the power fails meanwhile, or it has not managed within 10 minutes, the hub goes back to the previous firmware
and Device Info says so. While a new firmware is on trial, another update is refused, saying why: it would write over the
firmware the hub would go back to. A reset erases the saved WiFi
networks, ports, name, web password, fixed address, time, notification and MQTT settings, arms the hub, and keeps the pictures, the sensor nodes,
and the ESP-NOW key and token that sensors use.

**New keys** makes a new ESP-NOW key, pairing key, sensor token and snapshot address, then restarts: the keys are
deleted and the start makes new ones, as on the first. Every sensor node must then be set up or paired again, so use it
only if a key may have got out. A settings backup made before brings the old keys back if restored.

A backup holds the Wi-Fi and hub passwords and the keys: the hub's pairing key, the ESP-NOW key and each paired node's
own key. Anyone who could read them could pose as the hub to the nodes, or as a node to the hub. So the hub seals the
settings with a **passphrase** you type at the top of **Backup and restore**, twice when downloading, as a mistyped one
would leave a backup nobody can open. The file then holds nothing anyone can read without it. Restoring asks for the
passphrase it was sealed with. Keep the passphrase apart from the file, for example in a password manager: without it,
nobody can open the backup, you included. A few words are easier to keep than a jumble of symbols. The passphrase is
stretched with 600,000 rounds of PBKDF2 in your browser, so each guess costs time; the hub only seals. If a backup has no hub password in it, the hub keeps the one it has.

A **full backup** is one `.tar` file with the settings, sealed as above, every picture and thumbnail, each sensor's name
and alert settings, each node's settings, and the floor plan. The nodes' keys are only in the sealed settings.
Your browser builds it one file at a time, so it works however many pictures there are. Restoring adds the nodes, sensors and
pictures in it, replacing any with the same name and keeping others, then replaces the settings, puts back the nodes'
keys, and restarts the hub. Use **New keys** if a backup and its passphrase may both have got out.

**Time** sets the timezone, daylight saving, and NTP or manual time, and can read the time from the PC. The NVR always
receives UTC, so these only change the time shown on the page and the scheduled restart. A manual time does not survive
a power cut, so the hub then reads the time once from the NTP server if it can reach it; otherwise set it again.
Up to three NTP servers go comma-separated, tried in turn; a new hub uses `ntp04.oal.ul.pt` and `ntp02.oal.ul.pt`, Portugal's
legal time from the Observatório Astronómico de Lisboa, then `pt.pool.ntp.org`. NTP readings are not signed, so anyone on
the network can fake one, and quiet hours, the scheduled restart and the re-arm timer go by the clock. Once its clock is
set, the hub therefore refuses a reading that would move it by more than 5 minutes, keeps its own time, and logs **time
refused**, sent with node problems. After a start, as after a power cut, it takes any reading no earlier than the last
time it knew it was running, which it notes every 10 minutes: time does not go back. If the clock really is wrong, save
the Time page: the next reading is then taken, whatever it says.

**Device info** shows firmware and hardware details, uptime, why the hub last restarted, memory, storage and WiFi status,
and the least free memory since the last daily check, or since the start on a hub without one: when, and with how many
connections open, as a fall that recovered leaves nothing else to see. **Least free stack of the main loop** is how
close the loop that serves every request and takes every alert has come to running out of its stack, which would restart
the hub; the daily check says so below 1 KB. **Largest free block** is the most one piece of work can have: memory can
be free in all but cut into pieces too small for a new connection. Should no piece of 4 KB be left for half an hour,
the hub restarts once no alert is on, which joins them again, and says **Memory cut into small pieces** as why.
**The last week** draws the hub's health an hour to a bar: the least free memory in each hour, as the memory itself
keeps it at every allocation, so even a moment's fall shows, the weakest Wi-Fi
signal, and how much of the hour the NVR was listening for alerts. A memory that keeps falling, a Wi-Fi that fades at
night, or an NVR that was off for hours shows at a glance. The hub keeps it once its clock is set, and saves it as each
hour ends, so a restart loses at most the hour under way.
**Print a label for the hub** prints a small label to stick on it: its page's address and name, its setup network and
when that opens, the fingerprint nodes are paired against, and its serial number, so whoever finds the hub later knows
what it is and how to reach it.
The firmware version is the git commit it was built from, such as `c336d03`, or the tag on that commit; `-modified`
means it was built with changes that were not committed.

After a crash, Device Info names the task and address where it happened and offers the crash report the chip saved,
until it is deleted or the next crash replaces it. The report holds a copy of the hub's memory, which can include
passwords. Reading it needs the `firmware.elf` of the exact build that crashed, because two builds of the same commit
differ. Each build keeps a copy in `builds/`, named after the board and version, such as
`builds/esp32s3-0adf209.elf`, and the newest 10 per board are kept. Then:

```
python -m esp_coredump --chip esp32 info_corefile -t raw -c hub-crash.bin firmware.elf
```

using the Python that comes with PlatformIO, with `tool-xtensa-esp-elf-gdb\bin` from the PlatformIO packages on the
PATH. Use `--chip esp32s3` for an S3 board.

## Nodes and pairing page

![The Nodes and pairing page](images/espnow.png)

**Sensors > Nodes and pairing** shows the hub's MAC address, WiFi channel and ESP-NOW key, which sensor nodes need, and lists every
sensor node in a block of its own: its signal in bars, its sensors' names, its address and chip, and a chip for how it is,
then each sensor's state, last contact, last report number and refused messages, and the node's battery and signal. A signal marked
"weak" has averaged below -80 dBm over the last few messages; it is cleared above -75 dBm. Only nodes added under
**Sensors > Sensors** are listed as nodes, and the page refreshes itself every few seconds. Reports from anything
else are ignored, and the eight most recent senders whose reports were signed with the ESP-NOW key appear under **Unknown
senders** until the hub restarts or they are added; a sender with the wrong key is not listed.
A node that sends node info also shows its sensor's kind, its firmware and chip, how often and why it last restarted, how
long its last alert took to be confirmed, how long its battery will last, and whether its last report was sealed.

**Add a node**, at the top of the Nodes and pairing page, takes a node through its setting up a step at a time:
flashing it, letting it pair, approving it, choosing its sensor and pins, naming its sensors, putting it on the floor
plan, and walking past it. Each step is ticked as the hub sees it done, for the node chosen there, or for a new one.
Flashing links to the node's [install page](https://sjfaustino.github.io/esp32_sensors2onvif_node/), which flashes a
node from Chrome or Edge and prints its label with its fingerprint; choosing its sensor and pins opens that node's
**Hardware** on the Sensors page, as approving it does.

Each node's card on the Sensors page says under its name how it is doing: when it was last heard, or that it went
silent, in red, with its battery, in red once low, and its signal.

Each node's address, on the Nodes and pairing page, and its name on the Sensors page, open the node's own page: its
board and firmware, the hardware it runs, its battery over time, its signal and restarts, each of its sensors with when
it fired over the last week, and its latest events.

Its **Restarts** say how many and why the last, and how many were for a fault in the last day, with what that fault
usually means: a brownout, the power dipping, is most often a battery nearly flat or failing, a loose wire, or a supply
too weak for the radio, and comes well before the battery's reading looks low. Its **Alerts** say how long the last took
to reach the hub, from the node waking, and how many sends it needed, with the slowest of the past week; an alert that
needed sending again was close to being missed, and the page says to move the node or the hub. A node from v0.6.0 on
says the sends; the hub keeps the times in memory, so a restart of the hub starts them again. Its **Battery** says when
to replace it by, once it has under two months left. From v0.6.0 on a node keeps the alerts it holds in flash, so after a power cut it sends them still, as past events whose
time went with its clock. Its **Lost alerts** count those it could not keep, since it was set up, which the Overview
counts for the week: what it saw then never reached the hub or the NVR. The hub logs and
sends **node lost alerts** each time that goes up; a weak battery or a loose wire is the usual cause. **Signal over the
week** draws each hour's average signal and its weakest, from `signal.txt` in the node's folder: a signal that drops at
some hours, as when a car is parked in the way, shows there. Once it has a day of hours, two hours in a row 12 dB or
more below the node's own usual, the median of the week before, log and send **signal dropped**, once, until it is back
within 6 dB: something may be in the way, or the node was moved. Its **Signal** then says so, and the Overview counts it. Its **Radio** says whether it sends in the usual mode or
Long Range.

**Place it**, on the node's page, is for finding where to mount it: hold it there, and for 5 minutes it reports every 2
seconds, and the page shows its signal in large type, as its light does with 3, 2 or 1 flashes for strong, fair or weak.
It starts at the node's next report, or at once when its reset button is pressed; **Stop placing it** ends it sooner.
**Ask it for a test alert**, on a node's page, has the node itself send a test alert at its next report, or at once when
its reset button is pressed, which the NVR should record as it would for an intruder: unlike **Send a test alert**, which
the hub raises, this tests the node's radio and its way to the hub too, from where it is mounted. It is logged and sent
as a test alert, and its latest events say whether the NVR got it. Needs the node's firmware from v0.6.0 on.
**Find this node** makes its light blink red and green for 15 seconds at its next report, so someone can tell which node
it is; the page says once it has. Both need the node's firmware from v0.6.0 on.

**Its first hour**, on the node's page, is what to check before trusting a node: heard at a good signal (-75 dBm or
better, and not weak on average), a test alert that reached the NVR, and a walk past each of its sensors. Each is
ticked as the hub sees it, with a button for the test alert and the walk test. A test alert counts once it is over and
the hub has seen that the NVR got it. Once all three are ticked, the hub keeps that they were, as `checked.txt` in the
node's folder, and the page says so; **Check it again** starts over, counting only what happens from then on, as after
moving the node.

**Node firmware** on the same page takes a node's `firmware.bin`, from the node project, one per kind of chip, kept in
`nodes/` on LittleFS. The hub reads the version from the file and refuses anything that is not a node's firmware, the
hub's own included, and any that is not signed with the project's key, as the node project's releases are. Each node
checks the signature again, and that the update is not an older release than its own, before it runs it. Each node of that chip that runs another version is told an update is ready with its next
confirmation and fetches it over ESP-NOW (see [Firmware updates](protocol.md#firmware-updates)). A node saving its battery is not offered one,
and a node whose update was undone is not offered that file again. The node's row, and its own page, show the update's
progress, its speed and about how long it has left, such as "updating, 45%, 17.2 KB/s, about 30 s left". A node with
firmware newer than v0.4.0 fetches parts of up to 1440 bytes, at about 42 KB/s, so 1 MB takes about 25 seconds; one before
fetches 200 bytes at a time, at about 20 KB/s, and takes about a minute. One that got no further for 15 seconds says "stalled for" how long; a node gives up after 5 minutes,
and the row then says "update ready" until it tries again after its next report. How each update ends is in the event
history: **node updated** once the node runs it; **node update stopped** when it gave up before the end, once for each
file however often it tries again; and **node update undone** when it went back to the firmware it had, as the new one
did not start or could not reach the hub. The last two are sent with node problems. Each
file says how many nodes of its chip run it, and can be tried on one node first: the others are offered it only once
that node has run it for a day, by the hub's clock, and while that node is well: still on the hub, still running it,
never having had it undone, and heard, not silent. A pilot the update broke holds it back however long it ran, so a bad
update cannot take every node out at once; the page says why the others wait.

**Hardware**, under each node on the Sensors page, says what the node's sensor is, and which pins its sensor, a tamper
switch and its battery are on, with the kind of battery. One firmware then serves every node of a chip, and a node is set
up without opening it: the node fetches the settings after its next report and restarts into them, and the section says
once it runs them. Only the pins the node's chip can use are offered, and the hub and the node both check them. A tamper
switch is the node's input 2, and gets its folder when it is set. A node whose firmware is from before hardware
settings runs what it was built with, and the section says so.
A node from v0.6.0 on can have a **second sensor**, its input 3, such as a door contact beside a motion sensor, on a pin
of its own; it gets its folder when it is set, and its own name, pictures and alerts. On a classic ESP32 both sensors'
outputs must go high. Until its hardware is chosen here, a node runs its built-in settings, a radar on its default pin, which may be nothing
like what is wired, and would then report nothing, or wrongly: the Overview lists it as **hardware not chosen**, and
approving a node offers to choose them at once. When they are what is wired, nothing needs choosing: once its sensor
fires on them, as in a walk test, the hub takes them as right by itself, and **Keep this** under its Hardware does the
same before then. Neither sends anything to the node. A tamper switch firing confirms nothing, as it says nothing of
the sensor. Each sensor shows its own needs as it is chosen: the HC-SR501's 4.5 V and its minute to settle,
the LD2410's mains power, and the RCWL-0516's 10 cm from the antenna.

**Long Range**, under a node's Node settings on the Sensors page, is for a node too far for the usual mode, such as at
a gate or a shed. ESP-NOW's Long Range mode reaches further at a quarter of the speed, so an update takes about four
times as long. **By itself, when needed**: the node tries it for a message the usual mode does not get through, moves
to it after 3 sends in a row that needed resending, and back after 3 regular reports that the usual mode got through at
once; the node's page says which it uses. **Always**: it sends, and is answered, in it, falling back to the usual mode
for a message the hub does not answer. Either changes at the node's next report. Turning it on for the first node drops the hub's Wi-Fi for
a moment, as its radio changes modes; it then stays able to hear Long Range until it restarts with no node set to it.
Walk the place with **Place it** in each mode to see what it gains there. Needs the node's firmware from v0.6.0 on.

**Walk test**, under each node's Node settings on the Sensors page, makes that node blink its LED after each alert the hub
confirms, for 10 minutes, by its signal: 3 blinks strong, 2 fair, 1 weak. It needs the hub's clock set. The node learns
of it with the confirmation of its next alert, so the first blink comes with the first alert.

**Long Range radio test.** ESP-NOW has an Espressif "Long Range" mode that reaches further at a lower speed. Before the
hub could use it for distant nodes, its own Wi-Fi must keep working with LR allowed beside the usual modes. `POST
/api/radio-test` allows it for 2 minutes, from a second after it answers, as the change briefly drops the Wi-Fi, then
puts the modes back as they were, by the hub's own clock, so a test that
cut the hub off its network undoes itself and the hub reconnects; a restart also undoes it. `GET /api/radio-test` says
how it is going or went: whether the chip took the mode, the Wi-Fi signal before and during, Wi-Fi drops, and the
router's answers to the hub's ping every 20 s. No drops, the router answering throughout and a steady signal mean the
hub's Wi-Fi is unaffected. It does not use LR for any node yet.

## NVR page and live video

![The NVR page](images/nvr.png)

**Recording > NVR** stores the NVR's IP address and shows whether that NVR has the video and motion events open. The NVR
connects to the hub; the hub contacts the NVR only to bring its cameras in, below.

**Cameras**, on the same page, is for a photo with each alert. **Bring the cameras in from the NVR** logs in to the NVR
over its own NetIP protocol, with the NVR's user and password, and reads its list of cameras: each one's address, port,
login, and the name the NVR gives its channel. It only reads: the hub builds no NetIP message but the login and the
settings read, so it cannot change the NVR or restart it. Cameras the NVR has turned off, or whose address is not whole,
are left out, and so is the hub itself. **Test** on a camera then finds where it gives its picture: the address its
ONVIF gives, if any, else the usual one of each make (Dahua's `/cgi-bin/snapshot.cgi`, Hikvision's, Xiongmai's,
Vstarcam's `snapshot.cgi`), on its ONVIF port and ports 80 and 81, with its Digest or Basic login. The first that gives a
JPEG is kept, and the picture is shown. Many cameras give none over ONVIF, so this matters: a camera that gives none at any
of these says so. The logins are kept on the hub in `cameras.txt`, never shown on the pages nor sent through the file
API, and carried only in the sealed settings backup. Bringing the cameras in again keeps each picture address found,
for the same camera.

**Recording > Live video** shows the picture the hub is sending to the NVR and names the file it came from. The page asks
once a second which picture is being sent, and your browser decodes a new one only when it changes, so no extra video stream
runs. The first use on a device needs internet access to load the decoder, about 30 MB.

## Pictures and the file manager

![The Sensors page](images/sensors.png)

Pictures are stored on LittleFS, and the folders are also the list of known sensors:

```
clear.h264                         optional replacement for the built-in "all clear"
AA-BB-CC-DD-EE-01/                 one folder per sensor node, named after its MAC address
AA-BB-CC-DD-EE-01/node.txt         the node's past-event, silent, report and repeat times and hardware, set on the Sensors
                                   page, and what it last said of itself, each line after "said."
AA-BB-CC-DD-EE-01/battery.txt      its battery readings, for the forecast
AA-BB-CC-DD-EE-01/signal.txt       its signal, each hour's average and weakest, over the last week
AA-BB-CC-DD-EE-01/checked.txt      when its first hour's checks all passed, kept for the node's page
AA-BB-CC-DD-EE-01/1/               one subfolder per sensor on that node
AA-BB-CC-DD-EE-01/1/active.h264    one file per state
AA-BB-CC-DD-EE-01/1/sensor.txt     optional name, alert time, quiet hours, zone and camera, set on the Sensors page
```

The state files are `active`, `approaching`, `away`, `ltr` and `rtl`, each with a `-delayed` version such as
`approaching-delayed.h264` for past events. `nodes/` holds the node firmware files. A missing picture falls back to `active.h264` or `active-delayed.h264`, and
finally to the built-in red "ALERT" or amber "PAST EVENT, CHECK LOGS", so a sensor with no pictures still makes motion
records. A past event never falls back to a live picture.

The page names each node by its sensors, with its MAC address below, and shows each sensor's ten pictures by what
they are shown for: seen, coming closer, going away, left to right and right to left, each for a live alert and for a
past event. Each has a small preview of the picture, or of the one shown in its place ("Same as Seen" or "Built-in").
Its **Change** button uploads, makes, shows, downloads or deletes it. **Show the file names**, at the foot of the
page, adds the names above to each picture. The page asks in the page before deleting anything, and says what it
saved in a notice at the foot of the page.

The page can add and delete nodes and sensors, and upload, download and delete pictures. Changes apply at once,
without a reboot. Pictures cannot use the last of the storage, which is kept for the event history; the Sensors page
shows how much. Files must be H.264 in the hub's video format, and are stored with the hub's own header: one picture
of at most 32 KB, or, on a hub with PSRAM such as the ESP32-S3 N16R8, a moving picture of up to 20 frames of at most
32 KB each. Others are refused, because the NVR cannot follow a format change mid-stream.

To change the words, open **Change the words** under a sensor, or under the all clear picture, and save. Your browser makes the
pictures and uploads them, so it needs internet access: it downloads the ffmpeg.wasm encoder from jsDelivr, about 30 MB
the first time. The hub remembers the words in a `text.json` file in the same folder.

To use a photo or drawing instead, click **Change** on any picture, then **Make it from an image**. The browser opens the image, fits it to
640x360 with black bars if the shape differs, adds any text you type, and encodes it. Detailed images are made softer
step by step until they fit the 32 KB limit, and a preview shows the result before you save. Only the finished picture
is stored on the hub, not the original. Saving **Change the words** replaces all 10 of that sensor's pictures,
including any images.

A GIF, an animated WebP or PNG, or a short video makes a **moving picture**: the browser takes up to 20 of its frames,
2 a second, so the first 10 seconds, and makes each as it would a still picture, with the same text. The hub plays
them in turn, looping, while that picture is shown. Each frame reaches the NVR exactly as a still picture does, at the
same rate, so nothing about the video the NVR records changes but what it shows. The preview plays the frames as they
will be sent, and **Show it**, or the picture's thumbnail on the Sensors page, plays a saved one the same way. A hub
whose picture buffer could not be had as it started holds still pictures only, and keeps the first frame.

Without internet, list the sensors in `sensors.json` and run `python tools/make_frames.py` (needs ffmpeg). The files
appear in `data/`, ready to upload one by one, or all together with `pio run -t uploadfs`, which replaces everything
on LittleFS.

```json
{ "sensors": [ { "mac": "AA-BB-CC-DD-EE-01", "input": 1, "label": "FRONT DOOR" } ] }
```

## Sensor input over ESP-NOW

Nodes report to the hub over ESP-NOW. The [node project](https://github.com/sjfaustino/esp32_sensors2onvif_node) is one;
[docs/protocol.md](protocol.md) describes every message, for anyone building another. The hub takes reports only
from a device and input that have a folder on LittleFS, and confirms each once it is saved, so a node keeps sending it
until the hub has it. ESP-NOW has to use the Wi-Fi network's channel, which the router sets, and the nodes find it by
themselves, again if the router moves.

An alert lasts its hold time, 10 seconds or the sensor's own alert time, from the sensor's latest activation. Another
activation before then extends it, so a person moving about makes one NVR record rather than several. A clear report is
logged but does not end the alert early. Every activation that starts an alert, and every clear report, is in the event
history.

A node has no clock, so it sends how many seconds ago the event happened, and the hub works out the time. An alert older
than 30 seconds, or of unknown age, is a **past event**. The time can be set for each node under **Node settings** on the
Sensors page, from 1 to 86400 seconds; set it to how long that node can take to deliver an alert, retries included. A past
event shows the sensor's `-delayed` picture, or else the built-in amber "PAST EVENT, CHECK LOGS", never the live picture,
so whoever watches the recording can tell it did not happen at that moment. Each past event gets its own NVR record,
filed at its arrival time; `GET /events` gives the true times.

The ESP-NOW key is made the first time the hub starts and is shown on the Nodes and pairing page. It is kept by a
settings reset and carried in backups. The hub refuses a message with a wrong signature or none, and the page counts
those it can read. Someone who records a node's message and plays it back later makes a false alert, never a false
all-clear, because a clear report never ends an alert. A paired node goes further: a recording cannot keep a stolen one
looking alive.

### Pairing a node

A node can pair with the hub instead: it finds the hub by itself and gets a key of its own, which no one listening to
the radio can learn, and nothing secret is typed in or printed. The hub then accepts only that key from it, so a stolen
node gives away its own key only. Each node has the fingerprint of its public key on a label, as `4F2A-91C7-03BD-5E77`. A node from before
shows and was labelled with only the first 12 characters, as `4F2A-91C7-03BD`; they are the start of the hub's longer
one, so check every character it has.

1. On the Nodes and pairing page, press **Allow new nodes to pair for 2 minutes**, or **Add a sensor** and choose a
   sensor node, which does the same.
2. Start the node. It searches the channels for the hub by itself.
3. The hub lists the node with its fingerprint. Approve it once the fingerprint matches the label: that check is what
   stops anything else from pairing in its place. The hub makes a folder for each of its inputs, and the page asks where
   each sensor is, such as "Back door", which alerts and notifications then use.
4. Check that the node starts reporting: one that paired with something else stays "Not heard yet" on the hub.

The hub checks the node, by its fingerprint, but a node without a screen cannot check the hub: while pairing, it takes
the first hub that approves it. Someone with a hub of their own in radio range during those minutes could pair the node
to theirs, and its alerts would go there. So pair a node only when no other hub may be in range, such as before
mounting it, and make sure it reports to yours afterwards, as step 4 says. A node with a screen shows the hub's
fingerprint once paired: compare it with the one on the Nodes and pairing page.

The hub's key pair is made once and kept by a settings reset and in backups; the page shows its fingerprint. The node's
key is in `pairing.txt` in its folder; a full backup leaves that file out and keeps the key in its sealed settings
instead, so the key is never in a backup unsealed. Deleting the node's folder unpairs it: **Forget this node**, at the
foot of the node's own page and under the node on the Sensors page, does that, for a node that is broken, given away or moved to another hub, after asking.
Its alerts then no longer reach the NVR, and its past events stay in the history. The node still has the hub's key, so
to use it again, hold BOOT while resetting it, so it forgets the hub, and pair it again. Nodes set
up with the shared ESP-NOW key keep working as before. How pairing works on the air is in
[docs/protocol.md](protocol.md#pairing-a-node).

## Sensor input over HTTP

**Add a sensor**, on the Nodes and pairing page, sets one up: say where it is, give its MAC address or keep the
made-up one offered, and it shows the exact address the device must call, with the hub's token in it, and a Copy
button; then it waits for the device's first report and says when it arrives.

Port 8899 is for ONVIF only. The web port, 80, also takes plain HTTP requests, which are useful for testing without a sensor.
The ports can be changed on the web page, under **Network > ONVIF**, **HTTP** and **RTSP**. The HTTP page also sets the hub's
`.local` name, the web password and the other names the hub answers to. These are saved on the board and replace
the values in `config.h` and `secrets.h`. A new port or name takes effect after the hub restarts by itself, as every
service listens on or announces them; a new password or other names apply at once, with no restart, and the page asks
you to log in again with a new password. After changing the ONVIF port, set the same port on the NVR
channel. The serial heartbeat always shows all three ports, and the address the hub has. A forgotten web password can only be cleared by erasing the board's
settings over USB, which also erases its Wi-Fi networks. Typing `swap-networks` and Enter in a serial terminal on the
board's USB port, at 115200 baud, swaps the main and backup networks and restarts the hub: for a hub that cannot be
reached on the network it is on. `python tools/hub_serial.py` reads the serial log without restarting the hub, as
most serial terminals do on opening the port, and `--send swap-networks` sends that command. `wifi-state` says what
the hub knows of its networks: the one it is on, whether the NVR's address is on each and whether the NVR listened
there, and whether it is looking for the NVR.

| Request | Effect |
|---|---|
| `GET /sensor?mac=AA-BB-CC-DD-EE-01&input=1` | That sensor is active for 10 s, or its own alert time. Another alert restarts it. `input` is 1 to 255 and defaults to 1; anything else is refused with 400. |
| `GET /sensor?mac=AA-BB-CC-DD-EE-01&state=clear` | Logged in the event history. The alert still lasts its hold. |
| `GET /sensor?mac=AA-BB-CC-DD-EE-01&direction=1&distance=250&age=100&battery=80` | Same as an ESP-NOW report. |
| `GET /status` | Active sensors, subscribers, streams and each sensor's last contact, as JSON. |
| `GET /events` | The last 64 events, newest first, with true event times. Kept across restarts. |

Sensor reports need `&token=<value>`, using the token shown on the HTTP page. `/status` and `/events` need the hub login,
in Digest.
Unknown sensors get a 404. The 200 reply is the confirmation and comes only once the report is saved; if it could
not be saved the reply is 507, and the sensor should send it again. A report for a paired node's sensor raises its
alert, but does not count as the node being heard and its battery reading is ignored: HTTP carries neither the node's
key nor the hub's number, so otherwise anyone with the token could keep a stolen node from being reported silent.
When several sensors are active, the picture alternates between them every 2 s.

## Adding it to the NVR

Search for it, or add it by address, with protocol ONVIF and port 8899. Enter the user `admin` and the hub
password on the channel. For motion records, turn on motion detection for that channel in the NVR,
with recording and logging enabled. The event comes from the camera, so the NVR's picture-based detection
has nothing to do.
