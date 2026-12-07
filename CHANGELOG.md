# Changelog

What changed in each release, newest first. Versions follow [semantic versioning](https://semver.org) from 1.0.0;
before that, a new minor version may change settings or the messages.

## [Unreleased]

### Added

- **A solar forecast for nodes on solar power**: a node wired to its solar charger's CHRG and DONE outputs, and if
  you like its panel's voltage, says its battery's voltage and whether it charges; the hub learns what each night uses
  and what sunshine gives, reads the sunshine forecast for its place from Open-Meteo, and shows on the Battery card how
  long the battery lasts without sun and its forecast for the coming days. **battery to run low** and **not charging**
  (no charge on sunny days: a panel covered, broken or stolen) are logged and sent. The place is set on the Nodes page;
  the charger's pins under the node's Hardware. Needs node firmware that reads the charger.
- **Buttons under each Telegram alert**, with commands on: **Disarm** (asks first, and only when allowed), **Mute 1 h**,
  which stops that sensor's messages while the NVR still records its alerts, and **It was me**, noted in the history.
  Muted sensors show on the Overview, the sensor's page, `/status` and the daily check, with Unmute, and `/unmute`.
- **Telegram commands** from the saved chat, once chosen: `/status`, `/away`, `/home`, `/disarm`, `/snap` for a camera's
  picture now, `/sensors` and `/help`, in the app's / menu. Disarming, and arming home from away, only when allowed as
  well, and always after a question with buttons; another chat is ignored, and a command held up while the hub was off
  is not acted on. The hub listens on a connection of its own, so the messages never wait for it.
- **Outside check**, on the Notifications page: the hub calls a check-in service such as healthchecks.io every few
  minutes, so the service tells you from outside when the hub is unplugged, stolen, broken or cut off. While the hub is
  not protecting, each call tells the service something is wrong. Shown on the Overview, in **Ready to protect?** and,
  when failing, in the daily check. The calls take the Telegram link's turn between its messages, http or https.
- A build's version reads as its release and build, "v0.10.2 build 69", in notifications, the event history, the
  pages, Home Assistant and the NVR; git's commit, as in "v0.10.2-69-ge70dd2a", is shown only on Device info.
- **A photo from the main stream or the sub-stream**, chosen in each sensor's Alert settings: the main stream unless the
  sub-stream is chosen. A camera's **Test** now tries every address it may give a picture at, ONVIF's for each profile
  and each make's usual ones (Hikvision's sub-stream, and HiSilicon's `/tmpfs/snap.jpg` and `/tmpfs/auto.jpg` among
  them), and keeps the largest picture as the main stream's and the smallest as the sub-stream's; the NVR page shows
  their sizes.
- **Clear the event history**, in Maintenance's Danger zone, asks first and deletes every event, on storage and in
  memory. The first event left, **history cleared**, says when and from where, and is sent as the hub's events are, so
  clearing it never goes unseen.
- Notifications go to a Telegram chat too, straight over https: the same messages, chosen the same way, from a queue of
  their own. **Find my chat** lists the chats that wrote to the bot. Alerts and problems come with a sound, news and the
  daily check without; Telegram's request to wait is kept. The hub sends from a task on its second core, so a slow or
  missing Telegram never holds up an alert, and checks Telegram's certificate against the root certificates in its
  firmware. The hub's minimum is now an ESP32-S3 N16R8, whose memory this needs.

- The NVR page brings the NVR's cameras in from the NVR, over NetIP, reading only: each camera's address, login and
  name. **Test** finds where a camera gives its picture, ONVIF's address or each make's usual one, and shows it. The
  logins are kept on the hub, never shown, and carried only in the sealed backup.
- A photo follows each alert in Telegram: a sensor whose **Camera to look at** is one of those cameras sends its picture
  after the alert's message, captioned with the alert. The message never waits for it; a camera sends at most one every
  10 seconds, and an alert from the past none. Cameras that answer ONVIF only with their login, and GoAhead cameras,
  which give their picture at `/snapshot.cgi` and end their answer's header with a bare line feed, are found too.
- **Alarm > Timeline** shows the path someone took on the floor plan: an incident's activations (less than 5 minutes
  apart), each sensor numbered in the order it fired, arrows from each to the next, and **Play** to go through it. Each
  is placed when it happened, so one a node sent later falls where it belongs. For a sensor with a camera, the hub asks
  the NVR, reading only, whether that camera was recording then and saw motion too, and whether the NVR had the alert,
  its clock matched to the hub's. **Show the path** by an alert on the Events page and the Overview opens it. Its
  arrows have a light edge, so they show on a photo from above as on a drawing.
- On the Timeline, a sensor that did not fire is a small grey dot, so the path stands out, ringed in amber and named
  under the plan when it was silent during the incident and so could not have seen anything (never one that fired in it). For that the hub logs
  a new event, **heard again**, when a sensor that had gone silent reports again.
- The daily check and the weekly summary say what the NVR itself knows, read from its log, disk and channels over
  NetIP, reading only. The daily check names only what is wrong over the day: a camera without video for 10 minutes or
  more, one covered, one not recording, a disk error, a restart or a cleared disk. The weekly summary also gives the
  disk's free space and how many days of recordings it holds, every camera that lost video, and the motion each camera
  logged. The NVR's StorageInfo and WorkState are read with message 1020, which only reads. Where the log has video
  lost twice with no "back" between, the camera's recordings between the two tell when it came back.
- **Save report** on the Timeline saves the incident as a page of its own, for the police or an insurer: the plan with
  the whole path, each step with what the NVR has then, the sensors silent during it, and the recordings to export from
  the NVR before it records over them. It needs nothing from the hub and prints to PDF from a browser.
- On the floor plan, the Timeline and the walk test, a sensor's label that would cover another shows its initials (on
  the Timeline, its step numbers) and moves aside until it is clear, its whole name in its title.

### Removed

- The builds for the plain ESP32 boards, `esp32_16mb` and `esp32dev`: the hub's least is now an ESP32-S3 with 16 MB
  of flash and 8 MB of PSRAM (N16R8), and releases, the install page and CI build for it alone. Its LED pins are the
  only ones offered, and `tools/update_hub.py` builds for it by default.

### Changed

- The encrypted connections, to Telegram, the outside check and others, keep their memory in the board's PSRAM: with
  Telegram commands on, the always-open listener took about 65 KB of the hub's main memory, and with a message and a
  check at once the hub fell to 49 KB free. Main memory still serves when PSRAM is short.
- The pages have a new look: the menu's open page a filled button, rounded cards with a soft shadow, and each section's
  title a coloured bar. **Look**, under Language, chooses Automatic, Light, Dark or Glass, frosted panels over a field
  of colour, kept on each device as its language is.
- The Overview lists the paired nodes in a card of their own, a line each with its signal in bars, what it is and how
  it is. Connections shows whether Telegram is sending, beside the web address. The summary since arming names each
  sensor once, with how often and when, rather than the same name again and again.
- Every password field has an eye at its end that shows what was typed, and hides it again.
- Every card's title is a coloured bar, on every page; the Danger zone's is red. Nodes and pairing lists each node in a
  block of its own, as the Overview's Nodes card, with every figure its wide table had; on the Sensors page each node's
  card has its names in its bar, its signal in bars beside its address, and each sensor framed.
- A photo for an alert is tried twice more, 4 seconds apart, when its camera cannot be reached or gives no picture, as
  cameras drop off the network for moments. A camera that failed every try is named in the next daily check, with how
  often and why (`photosFailed` in the JSON).
- `setup-test` over USB opens the WPA3 setup network beside the hub's Wi-Fi for 10 minutes, to try a phone on it with no
  time off the network.
- Notifications are written to be read on a phone: an icon and a short heading on the first line, such as "🚨 Alert:
  Gate", then what it means and what to do on the lines under it, without the node's address or the hub's name, which
  stay in the JSON. The daily check and the weekly summary come in sections, a line each, with the NVR's part last. A
  photo's caption names its camera and the sensor. Where the format has a title, it is the heading.
- A node's built-in hardware need not be chosen when it is what is wired: once its sensor fires on it the hub takes it
  as right, and **Keep this** on the Sensors page does so before then, sending nothing to the node.
- The count of ONVIF logins that repeat a nonce is kept across restarts and updates, with the logins counted and since
  when (`onvifLogins`, `onvifCountSince` in /api/info), so it can show over days whether the NVR ever repeats one before
  the hub refuses repeats. A repeat is saved at once, the logins each hour.
- The Overview lists sensor problems a line for each kind, as **Silent**, with its next step once, then the sensors by
  name, their node and input in the link's title: the first five, and **and N more** for the rest. Words in the
  Overview's and other tables no longer break part-way.
- The web pages log in with HTTP Digest, which browsers speak by themselves, instead of Basic, which sent the hub
  password readably with every request: anything on the Wi-Fi could read it, and with it every node's key. Each request
  carries a digest made for it alone, under a nonce the hub made, with a count the hub keeps, so a request recorded on
  the network cannot be sent again, nor its login with another body. A nonce lasts 30 minutes, or until a restart; the
  browser then takes a new one without asking. The hub refuses Basic on its web port; the video's Basic login for NVRs
  is unchanged. The tools log in the same way (`tools/hub_login.py`), and use Basic only with a hub from before this
  that offers nothing else, and never once the hub has offered Digest.
- `tools/watch_hub.py` sends its notification even when this computer looks off its own network, saying so: a router
  that ignores ping had kept it quiet for good. `tools/hub_reach.py` takes a router that ignores ping but takes a
  connection as reachable. The watcher keeps its state and log in `~/.sensors2onvif-watch`, apart from the signing key.
- CI runs the node project's mixed-versions check against each commit of the hub, for the node's two newest releases,
  so a hub that would leave released nodes unheard fails before it can be released.
- The hub prefers the Wi-Fi network its NVR is on. On each network it joins it sees whether the NVR's address is on
  it; on the main network without it, while the NVR does not listen, it looks for the backup after 5 minutes and tries
  it, and if the NVR's address is there, makes the backup the main network, saved, so every start and outage goes to
  it first, logged and sent as the new event **networks swapped**. Networks saved the wrong way round had kept a hub
  on the network without its NVR for days, every alert missing it. An NVR that has listened from the network the hub
  is on is across a router from it, and is not looked for elsewhere once switched off; what the hub learnt is
  forgotten when the NVR's address changes.
- The NVR counts as not listening a minute after the video it keeps open stops and does not start again, as when its
  power is cut, rather than once its subscription has been quiet for 10 minutes. A video connection stalls only while
  something waits to go to it, so frames the hub skips, short of network buffers, never count against the NVR.
- The serial command `wifi-state` says what the hub knows of its networks and its NVR.
- The top bar and the Overview say why the NVR does not listen when the hub can tell: its address is not on the Wi-Fi
  network joined. The bar also says when the fixed address is saved for another network than the one joined, as the
  NVR looks for the hub at that address.
- `tools/hub_serial.py` reads the hub's serial log over USB without restarting it, and sends it a command such as
  `swap-networks`.

- A notification of an alert or a problem is tried 8 times over about 37 minutes, each wait three times the last, so
  it outlasts a router or its server restarting; it had been dropped after 3 tries 10 seconds apart, so a router
  restart lost every alert's notification sent meanwhile. Nothing is tried while the hub is off its network. A message
  refused with an HTTP 4xx (not 408 or 429) is dropped at once rather than holding back those behind it. Notifications
  still waiting at a restart are counted through it, and the **hub started** event says how many were lost.

- A start on another firmware names it: **hub started** reads "Firmware update: v0.10.3" in the history, and its
  notification says what the hub ran before too. The hub keeps the version it last ran, so a firmware put on by cable,
  or an update undone, shows as well. An event's detail holds 39 characters, not 25, in the same 96-byte record.

- CI's hub job is skipped, with a warning, when the hub does not answer at all from its runner, as when that PC is away
  or the tunnel is down, rather than failing for something that says nothing of the commit. A hub that answers and then
  fails the update or its checks still fails it. An hourly run puts the newest pushed commit Checks passed on a hub
  left behind, and does nothing to one that runs it or a later one (`tools/update_hub.py --if-behind`). An alert on
  the hub is waited out, up to 15 minutes, rather than failing the job (`--wait-alert`).
- The events page shows the history newest first by time: the hub's events from before its clock was set are written
  after those logged meanwhile.

### Fixed

- While the setup network was open, every page request was sent to the setup page and its Wi-Fi could be saved without
  the login, from any network. That was harmless while it opened only with the hub off its Wi-Fi, but `setup-test` opens
  it beside the Wi-Fi: only devices on the setup network itself are treated so now.
- A camera with no recordings in the span asked for read as an answer that could not be read, as the real NVR then
  answers without its name. The Timeline said the NVR could not be asked, and the weekly summary that the NVR could not
  be read.
- A node that died, or was taken, while restarts kept coming, as updates bring, was never told silent and showed as
  well: a restart forgot each sensor's last report and counted its silence from the start. The hub keeps each
  sensor's last report and whether it was told silent, with the time it keeps every 10 minutes, and takes them back
  once its clock is set: silence counts from the last report, at most 10 minutes late and never early, and a sensor
  told silent is not told again at each restart. The Overview's nodes no longer count one not heard at all as well:
  it is "not heard yet", in yellow.
- With the Digest login, the browser asked for the password again and again on the first load, the right one
  included: a page loads more at once than the hub has connections for, the browser sends a request whose connection
  dropped again, login and all, and the hub took its count, which it had had, as a wrong password. It is refused still,
  but as stale, with a new nonce, which the browser takes without asking.
- A node's key could be read through the file API, `GET /api/file?path=<node>/pairing.txt`, by anyone with the hub's
  login, which crosses the network readably, and written over, which silenced the node. Keys leave the hub only
  sealed, in a full backup, as that backup already took for granted: the file API refuses to send one, and writes one
  only for a node with none, as an older backup restores it.
- **Fix** beside "A test alert sent, and its recording found on the NVR" in the Overview's list did nothing: it
  linked to the Overview, already open. It opens **Test everything**, as the Getting started button does.
- The hub's own events from its first seconds after a start, before the clock is set, such as **on backup network**,
  had no time in the history for good. They are kept back and logged with their times once the clock is set; their
  notifications still go at once.
- The update that changed what is kept through a restart read the layout before as foreign, so it forgot why the hub
  restarted, logged an unplanned "Software restart" that counted towards **restarting often**, and dropped the proof
  the new firmware owed the NVR. The layout before is read as the start of this one, and a software restart onto
  another firmware counts as an update.
- **NVR listening again** was never logged when the hub restarted while the NVR was not listening, as it does for new
  Wi-Fi settings: a start forgot it. The history's last word on the NVR is now where a start begins, so its listening
  again is logged, and its not listening is not logged a second time.
- `tools/watch_hub.py` no longer stops on a reply cut short or garbled, from the hub or the notification service:
  started again, it had counted from nought, so a hub always answering so was never told. Its "hub back" message now
  gives the hub's last restart, which it never found, and says the hub restarted whenever its uptime is less than it
  would be had it run on, not only when less than before. A reminder gives the whole silence, not the time since this
  computer last woke.

## [0.10.2] - 2026-11-29

Update the hub to this before any node set to Long Range goes to the node's v0.6.0.

### Fixed

- A node answered in Long Range, as its info said it sends in it, and then back on firmware from before its v0.6.0, as
  when its update is undone, was never heard again: such firmware cannot hear Long Range, and the hub kept answering in
  it. Its resends are now answered in turn in the usual mode and in Long Range, the usual first, so either kind of node
  hears every other one; its info then tells the hub what it runs. Found by the node's new check of mixed versions.

## [0.10.1] - 2026-11-29

Update the hub to this before any node to the node's v0.6.0: a node whose update to it is undone is heard only by this.

### Fixed

- A node back on firmware from before its v0.6.0, as when its update to it is undone, was never heard again: the hub
  still sent it the longer confirmation, which such a node cannot open, so it resent each report for good and its
  alerts were lost. A resend is now confirmed in the shorter form, which every node opens, and the info the node sends
  then tells the hub what it runs. Found when the release check put the test node back on v0.5.0.

### Added

- The hub restarts itself when its memory stays cut into pieces too small to use, no piece of 4 KB left for half an
  hour, once no alert is on: free in all, such memory looks fine, yet new connections and uploads are refused. Device
  info's last restart then says **Memory cut into small pieces**, and it counts as an unplanned start.
- `tools/watch_hub.py`, for a computer that stays on: it sends a notification when the hub has not answered for 5
  minutes, where the hub's Notifications send, then every hour while it stays silent and once when it is back. A hub
  that is unplugged, broken or taken cannot say so itself.
- `tools/hub_reach.py` says why a hub does not answer: this computer off its own network, the hub off Wi-Fi or only its
  web server down, and whether a board is on the computer's USB. `tools/update_hub.py` says it when the hub is silent,
  rather than only that it timed out.

## [0.10.0] - 2026-11-29

### Fixed

- Storage that refuses every write, as one that failed, no longer leaves the nodes unconfirmed for good: reports are
  confirmed only once saved, as before, but after a minute of failing saves they are confirmed unsaved. Each alert went
  to the NVR when it came; unconfirmed, every node would have resent each report until its battery ran out.
- ESP-NOW that did not start at boot is tried again every 30 seconds; before, the hub ran on without it, and every node
  went silent.
- A firmware file the hub refused from its first bytes, as one that is not firmware at all, now and then reset the
  connection instead of saying why: the hub read the clock again as it refused it, a moment later than the time the
  rest of its pass used, so the wait for the rest of the upload counted as some 49 days over, and the connection closed
  with the upload unread. It also made one of the end-to-end tests fail now and then.

### Added

- **Ask it for a test alert**, on a node's page: the node itself sends one at its next report, which tests its radio and
  its way to the hub from where it is mounted, as the hub's own test alert cannot. From the node's v0.6.0 on.
- A **second sensor** on a node, its input 3, such as a door contact beside a motion sensor, under its Hardware. From the
  node's v0.6.0 on, which says so in its info, and only such a node is sent the longer settings or a confirmation's
  second byte of flags.
- The Overview counts a node that lost alerts this week.
- **Place it**, on a node's own page: for 5 minutes the node reports every 2 seconds, and the page shows its signal in
  large type, as its light does, so it can be mounted where the hub hears it well. **Find this node** makes its light
  blink at its next report. Both need the node's firmware from v0.6.0 on.
- A node's page says how many of its restarts were for a fault in the last day, and what the fault usually means, such
  as a brownout from a failing battery or a loose wire. The Overview counts such a node, and one whose battery runs out
  within a month, which the node's page says to replace by a date.
- A node that loses power holding alerts the hub never got says so, from the node's firmware v0.6.0 on: its page counts
  them, and the hub logs and sends **node lost alerts** each time the count goes up.
- **Signal over the week**, on a node's page: each hour's average and weakest signal, kept in `signal.txt` in its
  folder, so a signal that drops at some hours shows.
- **Long Range**, under a node's Node settings: the node sends, and is answered, in ESP-NOW's Long Range mode, which
  reaches further at a quarter of the speed. **By itself, when needed** lets the node move to it while the usual mode
  struggles, and back once it is good again, and try it for any message the usual mode does not get through.
- **Signal dropped**, logged and sent once a node's signal has been 12 dB or more below its own usual over the week
  before for two hours in a row: something may be in the way, or it was moved. Its page and the Overview say so. The hub's radio test showed its Wi-Fi works as before with Long Range
  allowed; turning it on for the first node drops the Wi-Fi for a moment.
- A node's page says how many sends its last alert needed, from a node on v0.6.0 on, and the slowest alert of the past
  week; an alert that needed sending again was close to being missed, and the page says to move the node or the hub.

## [0.9.0] - 2026-11-29

### Added

- The Overview's **Right now** shows the radio nodes at a glance, such as "3 nodes: 2 well, 1 silent", coloured by the
  worst of them, with a link to the Nodes and pairing page.
- How a node's update ended is in the event history: **node updated**, **node update stopped** (once for each file) or
  **node update undone**. The last two are sent with node problems, and Home Assistant can trigger on them.
- **Forget this node**, on a node's own page, deletes its folder and key after asking, saying that its alerts stop and
  how to pair it again. The Sensors page's **Delete node** is now **Forget this node** too, and asks the same.
- A node update goes in parts of up to 1440 bytes to a node that says it takes them, as ESP-NOW from ESP-IDF 5.4 on
  carries, in place of 200: about twice as fast, 42 KB/s against 20 on the test node, so 1 MB takes about 25 seconds.
  A node that does not say so gets the parts it always had.

## [0.8.1] - 2026-11-28

### Added

- Each node's card on the Sensors page says how it is doing, under its name: when it was last heard, or that it went
  silent, its battery and its signal, in red when silent or low.
- A node's update shows its speed and about how long it has left, such as "updating, 45%, 17.2 KB/s, about 30 s
  left", or once it got no further for 15 seconds, "stalled for" how long, on the Nodes and pairing page and the
  node's own page.
- **Add a node** links to the nodes' new install page, https://sjfaustino.github.io/esp32_sensors2onvif_node/, which
  flashes a node from Chrome or Edge and prints its label; its hardware step opens that node's Hardware on the Sensors
  page.

- A node running its built-in hardware, never chosen on the hub, is a sensor problem, **hardware not chosen**: a
  radar on its default pin may be nothing like what is wired, and would report nothing, or wrongly. Approving a node
  now offers to choose its sensor and pins at once, and the Hardware section shows each sensor's own needs as it is
  chosen.
- The Walk test page says what a node's light means: its blinks for the signal after each report, and while pairing.

- **For production**, on the Overview: what only a person can check on the NVR, kept on the hub as they say. Its
  first item is the NVR's video-loss alarm for the hub's channel, which notices a hub that is unplugged, broken or
  taken. It never counts as a setup step left.

- **Test everything** ends by asking whether the NVR recorded the test alert, the one thing the hub cannot see, and
  keeps a yes; the Overview's steps now ask for a recording found in the last month, not only a test alert sent. A
  no lists what to set on the NVR, as the NVR page now does too, with the hub's own address and port.

- The hub says when it is on its backup Wi-Fi network: each move is logged and sent as **on backup network** and
  **back on main network**, the bar at the top of every page says so meanwhile, and so does the daily check. The NVR
  is usually on the main network, so on the backup the hub's alerts may not reach it.

### Fixes

- **Test everything** waits out the 12 seconds an alert has to be shown to the NVR before saying whether the NVR was
  told; it waited 7, from before.
- One outage of the main Wi-Fi network no longer moves the hub off it for good. Joining the backup made the backup the
  main network, so the hub stayed there after the main network was back, as the test hub did after its router stopped
  answering for a while. On the backup, the hub now looks for the main network every 2 minutes, in the background, and
  goes back once it is seen; a try that fails doubles the wait, up to 30 minutes.
- A router that stops answering no longer erases the fixed address. The hub could not tell it from a wrong address and
  forgot a right one; it now restarts and uses DHCP until its next start, keeping the setting.
- `swap-networks`, typed on the board's USB serial port, swaps the main and backup networks and restarts the hub, for
  one that cannot be reached on the network it is on.

- A release rebuilds the install page itself, once the release workflow has published it: a release published with
  that workflow's own token starts no other workflow, so v0.8.0's page was built by hand.
- A node that only asks what an update is, and finds it already runs it, is no longer shown as updating, at 0%, for two
  minutes.

## [0.8.0] - 2026-11-28

### Security

- Through an MQTT broker the hub does not log in to, anyone on the network could move it from armed away to armed home,
  which stops the interior sensors' alerts as a disarm would; only the disarm itself was refused. Now that is refused
  too. Arming home from disarmed is still taken.
- Guessing the hub password from many addresses no longer gets ten tries for each. The hub has room to count eight
  addresses, and a new one used to push out the one quiet longest, which then started again; now an address that has
  used up its tries keeps its place for the day, and once all eight are such, the others share one count. The NVR's
  address always keeps a count of its own: in the shared one, others' wrong passwords could have shut it out, and
  its alerts would have stopped.
- The Maintenance page follows a newer release's links only when they are GitHub's own.
- An ONVIF discovery probe's message number goes back in the answer only when it is plain, so a probe cannot put its
  own XML in the hub's answer.
- An NVR's event address follows the webhook's rule, so a line break written into it cannot add a line to the
  request the hub sends there.
- A video client that sends requests without reading the answers no longer piles them up in memory; it needed no
  login for that.
- Once its clock is set, the hub refuses an NTP reading that would move it by more than 5 minutes, and logs it as
  **time refused**, sent with node problems: NTP is not signed, and a faked time could move quiet hours over an alert.
  Saving the Time page takes the next reading, however far off.

### Added

- An [install page](https://sjfaustino.github.io/esp32_sensors2onvif/): a blank board gets the newest release from the browser, with one button for each board,
  in Chrome or Edge. It is rebuilt from each release's files, checked against its `SHA256SUMS`, as the release is
  published.

### Fixes

- Storage that will not mount is no longer erased. The hub formatted it after any failure to mount, as after a fault
  from a power cut, which would have erased the nodes' keys, the sensors, the history and the alerts waiting for the
  NVR, and left the nodes' alerts ignored as from unknown senders. It now sets up only a blank storage; otherwise it
  leaves it as it is, runs on its built-in pictures, and every page says it is not protecting.
- An event push that finds no socket left, as when a browser holds six of the board's 16 and the NVR and a viewer
  watch the video, makes room by closing the oldest web connection that is not the NVR's or an upload. It used to wait
  for one to close by itself, up to 10 seconds, long enough to count its alert as missed.
- A node firmware file is checked through one open file rather than a fresh open for each kilobyte: one of 3 MB took
  thousands of opens on the loop that takes alerts, close to its watchdog's 5 seconds.
- The end-to-end test runs on CI across the millisecond count's wrap, which the board reaches after 49.7 days.
- A page left open no longer goes on saying all is well once the hub stops answering, as when it is unplugged: after
  15 seconds without an answer, the bar at the top says so, in red, with the time it last answered. Its requests are
  given up after 10 seconds, so one left hanging cannot put that off.
- The main loop has a 16 KB stack. Its 8 KB came within 1.1 KB of running out on the ESP32-S3, as Device info's new
  figure showed, and running out restarts the hub. Device info shows the least free with the size.
- A node firmware tried on one node first reaches the others only while that node is well: still on the hub, still
  running it, not undone, and heard, not silent. A day on it was enough before, so one the firmware broke would have
  let it out to every node. The Nodes and pairing page says why it waits.
- A release is signed only from a commit on main whose Checks passed, so a tag pushed by mistake on a working branch
  publishes nothing. The release runs in the release environment, which only a v* tag may use.
- After a start, as after a power cut, the hub refuses an NTP reading earlier than the last time it knew it was running,
  and logs it as **time refused**: someone answering its NTP could otherwise move its quiet hours over the alerts that
  follow. A later time is still taken, as how long the hub was off is not known.
- Device info shows the least free stack the main loop has had, and the daily check says when it came within 1 KB of
  running out, which would restart the hub. Only the board can tell: the PC tests' stack is far larger.
- An ESP-NOW message too long for the hub to read is counted with those dropped, so a node sending one shows.
- While a firmware just put on is on trial, an update is refused, saying why. Starting one used to end the trial, before
  the update's signature was checked, so even a file then refused left the hub with no way back to the firmware before.
- A full webhook queue makes room for an alert by dropping its oldest message of lower priority, such as "armed". It
  used to drop the new message, so the alerts from while the webhook's server was away were the ones lost.
- An alert shorter than the wait for the push before it is still pushed to the NVR as an alert, and its end follows;
  its push used to go out once it was over, saying there was none.
- Show it, on the Sensors page, plays a moving picture as the hub does, 2 frames a second; it showed only the first.
  A picture's thumbnail opens it too.
- The hub's label prints on one sheet. The rest of Device info was hidden from the print but still took its room, so
  the label came with a blank second page.
- tools/update_hub.py takes --port, for a hub whose web page is not on port 80.
- The hub's refusals of a request before reading it, such as a firmware of the wrong size or a request from another
  site, are in Portuguese on a Portuguese page; the check of the translations never looked at them.
- An alert counts as delivered only once the NVR has been shown it: a push saying an alert is on that got there after
  the alert began, or a pull answered while it was on. It used to count whenever the NVR seemed to be listening at
  the check, which trusted the push before this alert's own, still on its way, for an alert with a short hold, and an
  NVR that pulls for a whole minute after it last asked. Not shown within 12 seconds, the alert is logged as **alert
  not delivered** and plays again as a past event once the NVR listens.
- An alert raised while memory has run out and storage refuses the history is still logged: the oldest event waiting
  to be saved gives way instead, so the alert's own handling always finishes.
- The history's CSV says how long the hub was off in English, as its other columns are, in any language.
- In the history's CSV, a name that starts with a tab or a carriage return is kept from being read as a formula.
- A hub that could not reserve the room for moving pictures as it started still said it took 20 frames, and let in
  pictures that size, which then had to grow its picture buffer. Every limit now follows the room it got: one frame.
- A picture cut into several slices is refused, rather than taken as several frames, each a strip of it.
- A picture that only just fits is measured as it is stored, with the hub's own SPS, so it is never stored too large
  to play.
- On a hub of still pictures, the page says a moving image keeps its first frame; that note never showed.
- Clearing alerts waiting for the NVR counts only the alerts, and the Overview says "1 alert", not "1 alerts".
- The video login's nonce comes from the chip's random source, not from the time and the serial number.
- A reply to an event push or a notification is read from its whole status line, even when that comes in pieces; it
  used to be judged by one character of the first piece.
- Base64 with anything in it that is not base64, as in a login, is refused rather than read with the odd characters
  left out. Comparing a secret no longer takes longer for a longer guess.
- A refused time reading is passed from the network task to the loop under a lock, and the count of Wi-Fi drops is
  kept as an atomic, as each is written on one core and read on the other.
- A pin for an LED larger than the pins go is refused, rather than read as a smaller number that may be allowed.
- An NVR whose first event push did not get through was sent the next as Changed, never as Initialized, which ONVIF
  says comes first. A subscription's first push now counts only once it gets there. A Subscribe that takes the place of
  another while a push to it is under way is no longer marked by that push's result.
- tools/update_hub.py refused to update a hub while alerts waited for the NVR, so an NVR out of reach blocked every
  update. The hub keeps those alerts in flash and replays them after a restart, so now only an active alert stops it.
- A hub on a network without a fixed address was never given one: it asked for 255.255.255.255 as a fixed address in
  place of DHCP. It joined, so it opened no setup network and tried no backup, yet could reach nothing, the NVR
  included. Hubs with a fixed address, as most are set up for the NVR, were not affected on that network.
- A hub that joins a network but has no address counts as off it, so it tries its backup network and then opens the
  setup network, as when a network cannot be joined.
- A paired node's key is forgotten only when its pairing file is deleted. One that could not be read for a moment, as
  while memory was short, or was damaged, used to unpair the node until the next rescan, so its signed alerts were
  refused meanwhile.
- The Events page explains a refused time, and lists it among the problems; it had no words for it.
- An event's explanation on the Events page stays open until tapped again; the refresh every few seconds closed it.
- The Sensors page reads the nodes again each time it is opened, so one paired from another device shows without
  reloading the page.
- Device info's smallest largest free block no longer shows a made-up size in the hub's first second.
- A language name kept on the device that is not one of the pages' own, such as one changed by hand, falls back to
  the browser's language instead of leaving the pages without words.
- A notification its server did not take, as while Home Assistant restarts, is sent again 10 seconds later, three
  tries in all, before it is dropped. It used to be sent once, whatever happened to it.
- An event push the listener answers with an HTTP error now counts as not delivered, so the hub sends it again and,
  until one is taken, treats the NVR as not listening, keeping its alerts to replay. It used to count any push it had
  sent. A listener that closes without a reply, as NVRs do, is unchanged.
- A router that still holds the hub's connection from before a restart, and so turns it away for a moment, gets the
  hub back two seconds later, up to three times, before the hub moves on to its backup network and the setup network.
  Back in a few seconds after a restart, not a minute.

### Changes

- **Moving pictures.** On a hub with PSRAM, such as the ESP32-S3 N16R8, a sensor state's picture can be a GIF, an
  animated WebP or PNG, or a short video: up to 20 frames, 2 a second, each made and sent as a still picture is, so the
  NVR gets the same video as before, only changing. **Make it from an image** takes them, adds the text to each frame
  and previews them playing. A picture file is now the SPS, then each frame's PPS and keyframe; a still picture is the
  one-frame case, so pictures from before work as they are. A hub without PSRAM keeps still pictures only.
- Alerts waiting for the NVR, such as test alerts it was away for, can be cleared from the Overview, which shows them while they wait, or with `POST /api/waiting/clear`.
  It is refused while an alert is on, and logged as waiting alerts cleared, so a cleared queue cannot pass unseen.
- A settings backup writes letters, digits and `.-_` as they are, and only other characters as `%XX`, so it is about a
  third the size and can be read. Backups written before, with every character as `%XX`, still restore.
- Up to three NTP servers, tried in turn. A new hub uses Portugal's legal time from the ObservatÃ³rio AstronÃ³mico de
  Lisboa, `ntp04.oal.ul.pt` and `ntp02.oal.ul.pt`, then `pt.pool.ntp.org`.
- Device info and the week of health take the least free memory as the memory itself keeps it, at every allocation,
  so a fall that lasts a moment, as a web request's, is seen. The row that said "today" says since the daily check,
  or, on a hub without one, since the start.
- The week of health is asked for on its own, once a minute, not with Device info every few seconds.
- The ESP32-S3 build is for boards with 16 MB of flash and 8 MB of octal PSRAM (N16R8): the same layout as the 16 MB
  ESP32, and the PSRAM in use. On one, the hub starts with some 245 KB of free memory, against some 130 KB on an
  ESP32, and the PSRAM takes allocations of 4 KB and more. An S3 with less flash no longer fits, and one without PSRAM is
  untested. Device info's largest free block and memory pieces are of the chip's own memory, as the PSRAM's 8 MB in
  one piece would hide how cut up it is; the PSRAM row says how much of it is free.

- Two status LEDs, green and red, can say whether the hub is armed and protecting, and when a sensor is firing, to
  someone standing by it. They are a choice: their pins are set under Device info > Status lights, from a list of the
  pins the board can spare, with a test for each. See Status lights in the user guide. An RGB LED, as many ESP32-S3
  boards have on GPIO 48 or 38, can show the same in one light. It shows red, green and blue as the hub starts, 0.4
  seconds each, as a test of itself.

- Device info draws the last week of the hub's health, an hour to a bar: the least free memory, the weakest Wi-Fi
  signal, and how much of each hour the NVR was listening. Kept across restarts.
- The Maintenance page says when a newer release is out, and links its file for this hub's board. The browser asks
  GitHub at most once a day; the hub does not reach the internet.

## [0.7.0] - 2026-11-23

Update from 0.6.0. The pages and the notifications can be in Portuguese, from translation files any gettext tool edits;
Home Assistant can disarm the hub only through a broker it logs in to; and the hub keeps an eye on itself: a monthly
test reminder, a backup reminder, and its least free memory each day.

### Security

- The hub takes a disarm from Home Assistant only when it logs in to the MQTT broker with a user. A broker that lets
  anyone in, as Mosquitto can, let anyone on the network disarm the hub; arming and test alerts are still taken. The
  Home Assistant page says which applies.

### Languages

- The pages are in Portuguese (European) on a device whose browser prefers it, with a switch at the foot of the menu
  for each device; the hub's messages are shown in the same language.
- Notifications can be in Portuguese: **Language of the messages**, under Notifications, words every alert, problem,
  daily check and weekly summary, and Home Assistant's message. The event names stay English, for automations.
- Each language is a gettext file, `i18n/<code>.po`, for translators' tools such as Poedit or Weblate: one file for the
  pages and the hub's messages, with contexts for a word said two ways and each language's own plural rule. The build
  makes from it what the pages fetch and the firmware holds, and offers a language once its file is marked complete.
  CONTRIBUTING.md says how to add one.
- The pages fetch only the language they show, once, instead of carrying every language: 78 KB gzipped in English,
  from 103. The setup page fetches only its own few phrases, so it stays at 5 KB over the hub's open setup network.
- The hub gives a refusal that holds values as a phrase and its values, so the pages translate it whole.
- `tools/check_translations.py`, one of the quick checks, keeps every phrase translated: the pages', the messages the
  hub sends them, and the hub's own notifications.

### The pages

- The Overview asks for a sealed backup when there is none from the last month, or a node was paired since.
- The daily check asks for a test alert once the last is over a month old, by the time the hub keeps.
- The daily check and Device info give the least free memory since the last daily check, when it was, and how many
  web and video connections were open then; the daily check says so in words when it fell below 40 KB. A fall that
  recovered left nothing to see before.
- Device info prints a label for the hub: a QR code of its page, its setup network, the fingerprint nodes are paired
  against, and its serial number. The QR code is made in the page, and checked against segno module by module.
- The pages carry an ETag, so a browser opening them again is told in a few bytes that it has them, instead of being
  sent the whole page from the hub's flash each time.
- The Sensors page no longer shows for a moment before the page asked for, as it was the one page not hidden at first.
- A full backup keeps each node's battery readings and its first hour's checks; the hub takes a battery log of up to
  8 KB back.

### Tools

- `tools/update_hub.py` updates a hub over the network: it builds, signs and sends the firmware, and watches until the
  hub keeps it or says it went back, by the hub's own uptime, so a PC that sleeps meanwhile does not misjudge it. With
  `--release v0.7.0` it sends a published release, as CI built it. It refuses a commit CI has not passed, changes not
  committed, and a hub with an alert active.
- `tools/precheck.py` runs CI's quick checks in seconds, and the pre-push hook in `tools/hooks` runs it before each
  push; CI runs the same script. The sensor node project runs it too, from its `hub/` folder.
- `tools/check_platform.py` checks, in CI and before a release is built, that the PlatformIO platform fetched by URL
  is byte for byte the one recorded, and with it the versions and addresses of the compiler and framework it installs.

## [0.6.0] - 2026-11-22

Update from 0.5.0 before updating any node to its 0.2.0, which seals its messages in a way only this hub reads; this hub
still reads nodes on 0.1.0. A backup is now sealed with a passphrase, and a blank hub's setup network waits for its BOOT
button.

### Security

- Backups are sealed with a passphrase you choose (600,000 rounds of PBKDF2-HMAC-SHA256, worked out by the browser, then XChaCha20-Poly1305 on the hub), so the file holds no readable
  password or key. The nodes' keys go only in the sealed settings, not in the full backup's files. A backup from before
  still restores.
- A restored hub password must be 8 to 63 characters, as on the page; a backup without one keeps the hub's.
- A blank hub's setup network, which has no password, opens only for 15 minutes after the board's BOOT button is
  pressed, so nobody in range can set the hub up as theirs first. `SETUP_BUTTON_PIN` -1 for a board without one.
- A node's info carries the number from the hub's last confirmation, and once a node has sent it the hub ignores its
  info without it. Played back, a recording of a node saying it reports only every few hours could otherwise have
  given a thief that long before the node was missed. Needs node firmware newer than 0.1.0.
- A sealed message is never sealed with a number used before. The node sealed an alert it was still resending with
  the alert's own number, while what it said changed, and the hub went on sealing when it could not save its
  reserved numbers; it now sends signed confirmations until it can. Fresh numbers come from the chip's random source.
- The threat model says what someone watching the home network can read, and what to do about it.

- Sealed messages between the hub and the nodes are XChaCha20-Poly1305 (Monocypher), with a 16-byte tag that also binds
  the node's address and the direction, in place of a key stream and an 8-byte signature built from HMAC-SHA1. The hub
  still reads the old form from nodes on older firmware, and answers each in the form it used. X25519, for pairing, is
  Monocypher's too, in place of a port of TweetNaCl; keys made before still work.

### The pages

- The switch that makes node problems raise the alarm, and a name given while pairing, say so when the hub refuses
  them; the switch goes back to what the hub has.
- The pages ask the hub far less: nothing while the tab is hidden, the Overview its summary every 3 s and the rest only
  when it changes, and the status line not twice. Open on the Overview, a browser asks 12 times in 30 s, from 33; on Nodes
  and pairing 29, from 47.

### Storage

- Each node keeps one `node.txt`, its settings and what it last said, and each sensor one `sensor.txt`, its name and
  settings, in place of four files; every file of lines is read by one reader. A backup or a folder with the old
  `settings.txt`, `about.txt` or `name.txt` is taken in and the old files removed.
- Saving a node's times on the Sensors page no longer loses the hardware set for it, and a full backup keeps the
  camera of a sensor that has only that setting.

### Tests

- Each end-to-end test stands on its own: it starts from a quiet hub, sets up what it needs, and puts back what it
  changed, so any of them runs alone (`python tools/e2e_test.py pairing`) and one that fails does not take the next
  with it. A test that needs a paired node pairs its own, which numbers its own reports. The browser tests each get a
  fresh page.
- Running them alone found a fault in the Sensors page: a picture slot showing the Seen picture in its place faded its
  words too far to read. They keep their contrast now.

### The nodes

- **Add a node**, on the Nodes and pairing page, takes a node through its setting up a step at a time, each ticked as
  the hub sees it done.
- Each node has a page of its own: its board, firmware and hardware, its battery over time, its signal and restarts,
  each sensor's week, and its events.
- A node firmware can be tried on one node first; the others get it a day after that node runs it, and never if it
  had it undone. Each file says how many nodes of its chip run it.
- A node's page checks its first hour: heard at a good signal, a test alert that reached the NVR, and a walk past each
  of its sensors, each ticked as the hub sees it, and kept as `checked.txt` once all three are.
- The floor plan can colour each sensor by how well the hub hears its node, with a key, to show where the signal is weak.

## [0.5.0] - 2026-11-22

Update from 0.4.0: the hub then refuses older firmware, and node firmware that is not signed. Nodes take their sensor
and pins from the Sensors page once they run the sensor node's 0.1.0; earlier nodes keep what they were built with.

### Security

- The hub refuses an update older than its own release, which may have faults since fixed. Each signed update carries
  its release number, signed with it; an older one goes on only over the board's cable.
- Node firmware is signed too, with the project's key in a context of its own. The hub refuses an unsigned node file
  when it is put on it, and a node with this signing checks every update again, and its release number, before it
  runs it. The signature code is in `lib/s2o_proto`, which the node project shares.
- **Log out**, at the top of every page, makes the browser forget the hub password. The hub refuses its logout route
  always, and never counts it as a wrong password.

### The nodes

- Each node's hardware, its sensor and the pins of its sensor, a tamper switch and its battery, is set on the Sensors
  page and fetched by the node, so one firmware serves every node of a chip. The hub and the node check the pins against
  the node's chip. A node says what it runs in its info, and fetches other settings when a confirmation says the hub has
  them (protocol: confirmation flag 4, messages 10 and 11, and the settings at the end of the node info).

### The pages

- Each menu group has an icon, the tab shows the hub's shield, and a phone's "Add to home screen" gives the hub's name
  and the shield.
- Every page works from the keyboard: the menu is made of buttons and links, a skip link leads past it, and the
  keyboard's place is ringed. The browser tests check every page, light and dark, with axe-core.

### The project

- CI compares the pictures of the pages it takes with those in `docs/images`, and fails when a page changed without
  them (`tools/compare_pictures.py`).

## [0.4.0] - 2026-11-22

Update from 0.3.0: from this version the hub takes only signed firmware over the network, and its pages are redesigned.
Settings, sensors and history are kept.

### Security

- The hub takes only firmware signed with the project's key. Before, anyone with the hub password could put any firmware
  on it over the network. Each release's update files are signed; a hub on 0.3.0 or earlier takes them too, and from
  then on takes no other. A cable to the board still takes any firmware.
- Each release lists the SHA-256 of its files in `SHA256SUMS`, carries a software bill of materials (`.spdx.json`), and
  has GitHub's build attestation, so anyone can check a file was built from the tagged commit.
- `docs/threat-model.md` lists who might attack the hub, from where, and what it does and cannot do about each.

### The pages

- The Overview opens with the alarm's state in large type and its colour, red for armed away, amber for armed home and
  green for disarmed, with an icon and large buttons; the bar across the top of every page shows the hub's name and the
  same state.
- The pages ask in the page, never in the browser's own boxes, with a red button for what cannot be undone, and confirm
  a change in a notice at the foot of the page. A change of mode can be undone from it.
- The settings pages group their fields in cards, with the help under each field and the main button filled. A bar
  at the foot says when changes are not saved, with Save and Discard, and leaving the page asks first.
- A file is dropped on the page or chosen, and shows its name and size; the firmware upload shows its progress.
  Restarting, new keys and a reset are together under Danger zone on Maintenance.
- The Sensors page names each picture by what it is shown for, with a small preview of it or of what is shown in its
  place, and each node by its sensors' names; the file names show only when asked for.
- The Events page labels each event in the colour of what it is, shows 25 at a time, and leaves empty cells blank.
- Lists show grey bars while they load, and an empty one says what to do, with a button that does it. The status line
  leads to what it is about. The Overview no longer shows work dropped for lack of memory, which Device info has.
- The menu's groups are Alarm, Sensors, Network, Recording and System, and the Overview groups what is happening now
  and what the hub is connected to in two cards.

### Fixed

- A stored file whose reading failed part way was taken as whole, cut short.

### The project

- CI also runs CodeQL, clang-tidy's bug-finding checks and OpenSSF Scorecard, and measures how much of the library the
  tests run: 93% of its lines. The GitHub Actions it uses are pinned to commits, and Dependabot proposes their updates.
- The parser fuzzer also runs on Windows, with LLVM's libFuzzer: `tools/fuzz.ps1`.

## [0.3.0] - 2026-11-21

Update from 0.2.0: it closes ways to defeat the hub from nearby, below. None needs the hub password.

### Security

- Someone on the network could keep the NVR out by holding the hub's few connections, trickling the body of a refused
  request. Kept out for 10 minutes, the NVR's subscription lapsed and alerts stopped reaching it. A refused body is now
  read for at most a minute, and the NVR always gets a connection, in place of the oldest that is not its own.
- Likewise its video: a video connection kept itself open with any request, even without the password, and the NVR,
  without its video, records nothing at an alert. One that is not playing is now closed two minutes after it opened,
  and the NVR always gets one.
- While pairing was open, a hello from a node's address with another key replaced the key waiting, and approving the
  node paired that key: anyone in radio range could pair their own in the node's place. Approval now names the
  fingerprint that was checked.
- Another site could show the hub's pages in a hidden frame, with the browser's saved login, and lead someone to
  click Disarm unseen. Pages may now be framed only by the hub itself.
- The setup network uses WPA3: under WPA2 its password, usually the hub password, could be guessed offline from a
  recording of someone joining it.
- A blank hub's first password guards it as soon as it is chosen, not only after the restart that follows.
- Sealed messages are numbered on from where the last start left off, so after a power cut no number seals two
  messages, on the hub or, with their next firmware, on the nodes.
- The hub shows 16-character fingerprints, beyond what a made-up key can match; a node's 12-character label is their
  start, and still matches.
- The video's login is checked in the same time, right or wrong; the settings backup, with its passwords, is never
  cached.
- ONVIF logins that repeat a nonce are counted (onvifRepeats in /api/info), to learn whether the NVR ever repeats one
  before such replays are refused.

### The hub

- Notifications go to ntfy or Gotify as those servers take them, with a title and a priority for the phone (alerts
  urgent, problems high, news low), and an access token. The Notifications page explains what each needs.
- A weekly summary, on the day and time chosen: the week's alerts and whether they reached the NVR, the sensor that
  fired most, the problems, the batteries running low and the last test alert. It can also be sent at once. It reads
  the history a little at a time, so the hub stays responsive meanwhile.
- Each sensor can name the NVR camera that covers it. Its alert notifications and the Events page say which camera to
  look at.
- **Getting started** on the Overview takes a new hub through its setup a step at a time, saying what to do and why.
- The pages follow the device's dark setting, and fit a phone: forms wrap and wide tables scroll.
- A new hub password, or other names for the hub, apply at once. Only a new port or hub name restarts the hub.

### The project

- Every saved setting, API route and page colour is described once, in a table, and CI checks the rest follows it.
- The board's decisions (which network to try, the setup network's password, what is kept through a restart) are in
  the library with unit tests, and src/main.cpp is split into the parts of the board.

## [0.2.0] - 2026-11-21

### The hub

- A hub can be set up from a release, with no PC: each release has a `-full.bin` for every board to write to a blank
  one. A new hub opens its setup network, and its setup page asks for the hub password along with the Wi-Fi network.
  The setup network then uses the hub password, unless the firmware was built with one of its own.
- A folder listing that could not look at one of its entries, as when memory runs out, no longer counts as complete.
  The sensor table rebuilt from it forgot those sensors, and refused their alerts as from unknown senders.

### The project

- A user guide, `docs/user-guide.md`, with pictures of the pages, takes the details out of the README.
- Third-party notices, with the licence texts, in the repository and with every release.

## [0.1.0] - 2026-11-18

The first numbered release.

### The hub

- Presents itself to any ONVIF NVR as a camera, on a free channel. Each alert becomes a motion record, and the picture
  names the sensor that fired, live or as a past event.
- Takes sensor reports over ESP-NOW from nodes, and over HTTP. A report is confirmed only once it is saved, so a node
  keeps sending until the hub has it, through power cuts and full memory.
- Checks that the NVR got each alert, and plays the ones it missed as past events once it listens again.
- Arms away or home, or disarms until armed again or for a time. Interior sensors, quiet hours, alert times and
  past-event times are set per sensor or node.
- Pairs nodes with public keys and a fingerprint check, so each node has its own key; sealed messages hide what a node
  says. Replays make a false alert, never a false all-clear, and cannot keep a stolen node looking alive.
- Notices silent nodes, low batteries, weak signals, nodes going quiet together and sensors firing far too often, and can
  raise an NVR alarm for them. Forecasts each battery's life.
- Notifications by webhook, with a daily check. Home Assistant over MQTT, with discovery and an alarm panel.
- Updates its own firmware from its page, and keeps it only once it has proved itself; updates the nodes' firmware over
  ESP-NOW.
- A page for every part: the overview and its setup checklist, sensors and their pictures, a floor plan, a walk test,
  the event history with a CSV download, nodes and pairing, the NVR, Wi-Fi with a backup network, and maintenance.
- Restarts itself only when it must, and never on its schedule while an alert is on.
- Always has a password, which can be changed but not turned off.

### Tests

- 111 unit tests, an end-to-end test of 617 checks playing the NVR's part, and the pages in a real browser, all run on
  every push.

[Unreleased]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.10.2...HEAD
[0.10.2]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.10.1...v0.10.2
[0.10.1]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.10.0...v0.10.1
[0.10.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.9.0...v0.10.0
[0.9.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.8.1...v0.9.0
[0.8.1]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.8.0...v0.8.1
[0.8.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.7.0...v0.8.0
[0.7.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.5.0...v0.6.0
[0.5.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.4.0...v0.5.0
[0.4.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/sjfaustino/esp32_sensors2onvif/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/sjfaustino/esp32_sensors2onvif/releases/tag/v0.1.0
