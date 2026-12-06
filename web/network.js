// The network and NVR pages: Wi-Fi, the address, the ONVIF, HTTP and RTSP ports, the NVR, and the live video.
(() => {
  const { fill, send } = window.hub;
  async function info(view) {
    try {
      const r = await fetch("/api/info");
      const i = await r.json();
      const at = i.webPort == 80 ? "" : ":" + i.webPort;
      $("onvifPort").value = i.onvifPort;
      $("webPort").value = i.webPort;
      $("rtspPort").value = i.rtspPort;
      if (view == "rtsp")
        fill("rtspInfo", [
          [tr("Video address"), "rtsp://" + i.ip + ":" + i.rtspPort + "/stream"],
          [tr("Video streams open"), i.streams],
        ]);
      $("hubName").value = i.name.replace(/\.local$/, "");
      $("hubHosts").value = i.hosts || "";
      $("webPw").placeholder = i.password ? tr("Leave empty to keep it") : tr("8 to 63 characters");
      if (view == "onvif")
        fill("onvifInfo", [
          [tr("Login"), i.onvifLogin ? tr("Required: user admin and the hub password") : tr("None")],
          [tr("Device address"), "http://" + i.ip + ":" + i.onvifPort + "/onvif/device_service"],
          [tr("Event subscribers"), i.subscribers],
          [tr("Serial number"), i.serial],
          [tr("Requests not supported"), i.unsupported.join(", ") || tr("None")],
        ]);
      if (view == "http")
        fill("httpInfo", [
          [tr("Address"), "http://" + i.ip + at + "/"],
          [tr("Name"), "http://" + i.name + at + "/"],
          [tr("Sensor token"), tr("add {token} to /sensor requests", { token: "&token=" + i.token })],
        ]);
    } catch (e) {}
  }
  // Asks once a second which picture is being sent, and fetches and decodes one only when it changes.
  let liveRun = 0,
    liveSeq = null,
    liveUrl = null;
  async function livePoll(run) {
    if (run != liveRun) return;
    let wait = 1000;
    const m = $("liveMsg");
    const get = (u) =>
      fetch(u, { cache: "no-store" }).catch(() => {
        throw new Error(tr("Could not reach the hub. Trying again."));
      });
    try {
      const j = await (await get("/api/live")).json();
      if (run != liveRun) return;
      $("liveFile").textContent = j.file;
      if (j.seq !== liveSeq) {
        if (liveSeq === null)
          m.textContent = tr("Getting the decoder ready. The first time, this downloads about 30 MB.");
        const r = await get("/api/live/frame");
        if (!r.ok)
          throw new Error(
            r.status == 507
              ? tr("The hub is short of memory. Trying again.")
              : tr("The hub could not send the picture."),
          );
        const seq = Number(r.headers.get("X-Frame-Seq"));
        // The hub stops sending a picture that is replaced meanwhile, so the next one can be asked for.
        const data = new Uint8Array(
          await r.arrayBuffer().catch(() => {
            const e = new Error(tr("The picture changed while it was being sent. Trying again."));
            e.soon = true;
            throw e;
          }),
        );
        let url;
        try {
          url = await decoded(data);
        } catch (e) {
          throw new Error(
            tr("Could not show the picture. The decoder needs internet access the first time.") +
              " " +
              (e.message || ""),
          );
        }
        if (run != liveRun) {
          URL.revokeObjectURL(url);
          return;
        }
        if (liveUrl) URL.revokeObjectURL(liveUrl);
        liveUrl = url;
        const img = $("liveImg");
        img.src = url;
        img.classList.remove("off");
        liveSeq = seq;
        showMsg(m, "");
      }
    } catch (e) {
      wait = e.soon ? 500 : 5000;
      m.className = e.soon ? "portMsg" : "portMsg err";
      m.textContent = e.message || tr("Could not show the picture.");
    }
    setTimeout(() => livePoll(run), wait);
  }
  function setLive(on) {
    liveRun++;
    if (on) {
      liveSeq = null;
      livePoll(liveRun);
    }
  }
  function netState() {
    const off = $("netMode").value == "dhcp";
    ["netIp", "netMask", "netGw", "netDns"].forEach((i) => ($(i).disabled = off));
  }
  async function loadNvr() {
    try {
      const n = await call("GET", "/api/nvr");
      $("nvrIp").value = n.ip;
      $("nvrWarn").hidden = !!n.ip;
      const state = (on) => (!n.ip ? tr("Enter the NVR's IP address") : on ? tr("Connected") : tr("Not connected"));
      fill("nvrInfo", [
        [tr("Video"), state(n.video)],
        [tr("Motion events"), state(n.events)],
        [tr("Viewers connected now"), n.viewers.join(", ") || tr("None")],
      ]);
    } catch (e) {}
  }
  // The NVR's cameras: brought in from the NVR, then each tested for its picture.
  const wait = (ms) => new Promise((r) => setTimeout(r, ms));
  async function loadCams() {
    try {
      const k = await call("GET", "/api/cameras");
      if (!$("camNvrUser").value) $("camNvrUser").value = k.nvrUser;
      $("camNvrPw").placeholder = k.nvrPassword ? tr("saved; leave blank to keep it") : "";
      const said = (r) =>
        r == "found" ? tr("Picture found") : r == "testing" ? tr("Testing…") : r ? hubText(r) : tr("Not tested yet");
      const px = (s) => s.replace("x", "×");
      // The sizes its test found: the main stream's, and the sub-stream's when it gives a second, smaller one.
      const sizes = (c) =>
        !c.picture || !c.mainSize
          ? ""
          : c.subStream && c.subSize
            ? tr("main stream {main}, sub-stream {sub}", { main: px(c.mainSize), sub: px(c.subSize) })
            : tr("one size, {size}", { size: px(c.mainSize) });
      $("camList").replaceChildren(
        ...k.cameras.map((c) =>
          el(
            "tr",
            {},
            el("td", { textContent: c.name + " (" + c.channel + ")" }),
            el("td", { textContent: c.ip + ":" + c.port + " " + c.protocol }),
            el(
              "td",
              { className: c.result == "found" ? "" : c.result && c.result != "testing" ? "err" : "" },
              said(c.result),
              sizes(c) ? el("br") : "",
              sizes(c),
            ),
            el(
              "td",
              {},
              el("button", { textContent: tr("Test"), disabled: k.busy, onclick: () => testCam(c.channel) }),
            ),
          ),
        ),
      );
      if (k.pictureChannel) {
        const p = $("camPic"),
          src = "/api/cameras/picture?channel=" + k.pictureChannel + "&size=" + k.pictureSize;
        if (p.getAttribute("src") != src) p.src = src;
        p.hidden = false;
      }
      return k;
    } catch (e) {
      return null;
    }
  }
  async function testCam(channel) {
    const m = $("camMsg");
    if (!(await send(m, "/api/cameras/test", "channel=" + channel, tr("Testing…")))) return;
    for (let i = 0; i < 300; i++) {
      // it tries every address a camera may give a picture at
      await wait(1000);
      const k = await loadCams();
      const c = k && k.cameras.find((x) => x.channel == channel);
      if (!c || c.result == "testing") continue;
      showMsg(m, c.result == "found" ? tr("Picture found") : hubText(c.result), c.result != "found");
      return;
    }
  }
  $("camImport").onclick = async () => {
    const m = $("camMsg");
    const body =
      "user=" +
      encodeURIComponent($("camNvrUser").value.trim()) +
      "&password=" +
      encodeURIComponent($("camNvrPw").value);
    if (!(await send(m, "/api/cameras/import", body, tr("Asking the NVR…")))) return;
    $("camNvrPw").value = "";
    for (let i = 0; i < 30; i++) {
      await wait(1000);
      const k = await loadCams();
      if (!k || k.import == "looking") continue;
      if (k.import == "found") showMsg(m, tr("Found {n} cameras", { n: k.found }), false);
      else showMsg(m, hubText(k.import), true);
      return;
    }
    showMsg(m, tr("The NVR did not answer; try again."), true);
  };
  $("saveNvr").onclick = async () => {
    if (await send($("nvrMsg"), "/api/nvr", "ip=" + encodeURIComponent($("nvrIp").value), tr("Saved."))) loadNvr();
  };
  async function loadNet() {
    try {
      const n = await call("GET", "/api/network");
      $("netType").value = n.type;
      $("netMode").value = n.dhcp ? "dhcp" : "static";
      $("netIp").value = n.ip;
      $("netMask").value = n.mask;
      $("netGw").value = n.gateway;
      $("netDns").value = n.dns;
      $("netMac").value = n.mac;
      netState();
      $("netMsg").className = "portMsg";
      $("netMsg").textContent = n.dhcp
        ? ""
        : tr("This fixed address is used only on {network}. Other WiFi networks use DHCP.", { network: n.staticFor });
    } catch (e) {}
  }
  $("netMode").onchange = netState;
  $("saveNet").onclick = async () => {
    const m = $("netMsg"),
      mode = $("netMode").value,
      ip = $("netIp").value;
    if (
      !(await ask(tr("A fixed address is used only on the Wi-Fi network it is connected to now."), {
        title: tr("Restart the hub to use this address?"),
        ok: tr("Save and restart"),
      }))
    )
      return;
    if (
      !(await send(
        m,
        "/api/network",
        "mode=" +
          mode +
          "&ip=" +
          encodeURIComponent(ip) +
          "&mask=" +
          encodeURIComponent($("netMask").value) +
          "&gateway=" +
          encodeURIComponent($("netGw").value) +
          "&dns=" +
          encodeURIComponent($("netDns").value),
      ))
    )
      return;
    const named = location.hostname.endsWith(".local");
    m.textContent =
      mode == "static" || named
        ? tr("Saved. The hub is restarting.")
        : tr(
            "Saved. The hub is restarting and will get its address from the router. Open it by name, or find the new address in the router.",
          );
    if (mode == "static" || named)
      setTimeout(() => {
        location.href =
          location.protocol +
          "//" +
          (named ? location.hostname : ip) +
          (location.port ? ":" + location.port : "") +
          "/" +
          location.hash;
      }, 12000);
  };
  async function savePort(field, input, msg, warning) {
    const v = $(input).value,
      m = $(msg);
    if (!(await ask(warning, { title: tr("Restart the hub to use this port?"), ok: tr("Save and restart") }))) return;
    const j = await send(m, "/api/settings", field + "=" + encodeURIComponent(v), (j) =>
      j.restart ? tr("Saved. The hub is restarting.") : tr("Saved."),
    );
    if (j && j.restart) setTimeout(() => location.reload(), 10000);
  }
  $("saveRtsp").onclick = () =>
    savePort(
      "rtsp",
      "rtspPort",
      "rtspMsg",
      tr("The video stops briefly. A viewer such as VLC will need the new address."),
    );
  $("saveOnvif").onclick = () =>
    savePort(
      "onvif",
      "onvifPort",
      "onvifMsg",
      tr("The NVR will lose this camera until its channel is set to the new port."),
    );
  $("saveWeb").onclick = async () => {
    const m = $("webMsg"),
      port = $("webPort").value,
      name = $("hubName").value;
    if (
      !(await ask(tr("A new port or name restarts the hub; a new password or other names apply at once."), {
        title: tr("Save these settings?"),
        ok: tr("Save"),
      }))
    )
      return;
    const j = await send(
      m,
      "/api/settings",
      "web=" +
        encodeURIComponent(port) +
        "&name=" +
        encodeURIComponent(name) +
        "&password=" +
        encodeURIComponent($("webPw").value) +
        "&hosts=" +
        encodeURIComponent($("hubHosts").value),
      (j) =>
        j.restart
          ? tr("Saved. The hub is restarting.")
          : tr("Saved. A new password applies now: log in again with it."),
    );
    if (!j || !j.restart) return;
    const host = location.hostname.endsWith(".local") ? name + ".local" : location.hostname;
    setTimeout(() => {
      location.href = location.protocol + "//" + host + ":" + port + "/" + location.hash;
    }, 10000);
  };
  // The Wi-Fi networks: as the setup page asks them, in the pages' own look. The networks it sees, asked again while it
  // looks; then which to join, as the main network or the backup, and the hub's password if it has none yet.
  const onWifi = () => location.hash.slice(1).split(":")[0] == "wifi";
  let wifiHub = "",
    wifiNeedPw = false,
    wifiTimer = 0;
  async function scanWifi() {
    clearTimeout(wifiTimer);
    try {
      const j = await call("GET", "/api/wifi/scan");
      wifiHub = j.name || "";
      wifiNeedPw = !!j.needPassword;
      $("wfPwBox").hidden = !wifiNeedPw;
      if (j.scanning) {
        if (onWifi()) wifiTimer = setTimeout(scanWifi, 1500);
        return;
      }
      const seen = new Set(),
        keep = $("wfList").value;
      $("wfList").replaceChildren(
        ...j.networks
          .filter((n) => n.ssid && !seen.has(n.ssid) && seen.add(n.ssid))
          .map((n) =>
            el("option", {
              value: n.ssid,
              textContent: n.ssid + (n.open ? tr(" (open)") : "") + "  " + n.rssi + " dBm",
            }),
          ),
      );
      $("wfState").textContent = j.current
        ? tr("Main network: {main}. Backup: {backup}.", { main: j.current, backup: j.backup || tr("none") })
        : tr("No network saved yet.");
      $("wfList").value = keep && seen.has(keep) ? keep : j.current || $("wfList").value;
    } catch (e) {
      if (onWifi()) wifiTimer = setTimeout(scanWifi, 3000);
    }
  }
  $("wfSave").onclick = async () => {
    const ssid = $("wfName").value || $("wfList").value,
      m = $("wfMsg"),
      hubpw = $("wfHubpw").value,
      role = $("wfRole").value;
    if (!ssid) return showMsg(m, tr("Choose or type a network."), true);
    if (wifiNeedPw && (hubpw.length < 8 || hubpw.length > 63))
      return showMsg(m, tr("Choose a hub password of 8 to 63 characters."), true);
    if (wifiNeedPw && hubpw != $("wfHubpw2").value) return showMsg(m, tr("The two hub passwords differ."), true);
    try {
      await call(
        "POST",
        "/api/wifi",
        "ssid=" +
          encodeURIComponent(ssid) +
          "&password=" +
          encodeURIComponent($("wfPass").value) +
          "&role=" +
          role +
          (wifiNeedPw ? "&hubpw=" + encodeURIComponent(hubpw) : ""),
      );
    } catch (e) {
      return showMsg(m, e instanceof TypeError ? tr("The hub did not answer. Try again.") : e.message, true);
    }
    showMsg(
      m,
      role == "backup"
        ? tr("Saved as the backup network.")
        : tr("Saved. The hub is restarting to join {network}.", { network: ssid }) +
            " " +
            (wifiHub
              ? tr("Reconnect this device to that network, then open {address}.", { address: "http://" + wifiHub })
              : tr("Reconnect this device to that network.")) +
            " " +
            (wifiNeedPw
              ? tr(
                  "If neither saved network works, the setup network comes back in about a minute, with the hub password as its password.",
                )
              : tr("If neither saved network works, the setup network comes back in about a minute.")),
    );
    $("wfPass").value = $("wfHubpw").value = $("wfHubpw2").value = "";
    if (wifiNeedPw) {
      wifiNeedPw = false;
      $("wfPwBox").hidden = true;
    }
    if (role == "backup") scanWifi();
  };
  (window.viewHooks = window.viewHooks || []).push((view) => {
    if (view == "wifi") scanWifi();
    else clearTimeout(wifiTimer);
    if (view == "network") loadNet();
    if (view == "nvr") {
      loadNvr();
      loadCams();
    }
    setLive(view == "live");
    if (view != "sensors") info(view);
  });
})();
