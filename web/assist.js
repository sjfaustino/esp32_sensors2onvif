// Two guides in dialogs: Test everything, on the Overview, which runs the whole path an alert takes and says how each
// step went; and Add a sensor, on the Nodes and pairing page, which pairs a node or sets up a device that calls a web
// address, and waits for its first report.
(() => {
  const wait = (ms) => new Promise((done) => setTimeout(done, ms));
  const eventKey = (e) => e.received + " " + e.sensor + " " + e.event;

  function dialog(title, ...body) {
    const d = el("dialog", { className: "guide" }, el("h2", { textContent: title }), ...body);
    d.onclose = () => d.remove();
    document.body.append(d);
    d.showModal();
    return d;
  }
  const closeButton = (d) => el("button", { textContent: tr("Close"), onclick: () => d.close() });

  // A copy button that works without HTTPS, which the browser's clipboard API needs.
  function copyField(value) {
    const input = el("input", { value, readOnly: true, className: "copyField" });
    const button = el("button", {
      textContent: tr("Copy"),
      onclick: () => {
        input.select();
        let ok = false;
        try {
          ok = document.execCommand("copy");
        } catch (e) {}
        button.textContent = ok ? tr("Copied") : tr("Select and copy it");
        setTimeout(() => (button.textContent = tr("Copy")), 2000);
      },
    });
    return el("div", { className: "copyRow" }, input, button);
  }

  // ---- Setting up the NVR ----

  // What the NVR needs, with this hub's own address and port: for any ONVIF NVR, whatever its menus call them. Shown on
  // the NVR page, and in Test everything when no recording was found.
  function nvrChecklist(info) {
    return el(
      "ol",
      { className: "nvrSteps" },
      el("li", {
        textContent: tr(
          "Add the hub to the NVR as an ONVIF camera on a free channel: address {ip}, port {port}, user admin, and the hub password.",
          { ip: info.ip, port: info.onvifPort },
        ),
      }),
      el("li", { textContent: tr("Turn on motion detection for that channel: each alert reaches the NVR as motion.") }),
      el("li", {
        textContent: tr("Set that channel to record on motion, and to log it, with a schedule that covers every hour."),
      }),
      el("li", { textContent: tr("Check that recording is on and the NVR's disk has room.") }),
    );
  }

  // ---- Test everything ----

  async function testEverything() {
    const esp = await call("GET", "/api/espnow");
    if (!esp.nodes.length) {
      tell(tr("Add a sensor first: there is nothing to test with."), tr("No sensor yet"));
      return;
    }
    const choose = el(
      "select",
      null,
      ...esp.nodes.map((n) =>
        el("option", { value: n.node + "/" + n.input, textContent: n.name || n.node + "/" + n.input }),
      ),
    );
    const steps = el("ul", { className: "ready" }),
      start = el("button", { textContent: tr("Start") });
    const d = dialog(
      tr("Test everything"),
      el(
        "p",
        { className: "note" },
        tr(
          "Sends a real test alert, from the sensor you choose, along the whole path: the NVR, Notifications and Home Assistant. It records on the NVR like a real alert, and is logged as a test.",
        ),
      ),
      el("p", null, ...trParts("Test with {sensor} {start}", { sensor: choose, start })),
      steps,
    );
    d.append(el("p", null, closeButton(d)));
    const step = (text) => {
      const li = el("li", { textContent: "… " + text });
      steps.append(li);
      return (ok, result) =>
        (li.textContent = (ok == null ? "– " : ok ? "✓ " : "✗ ") + text + (result ? ": " + result : ""));
    };
    start.onclick = async () => {
      start.disabled = true;
      steps.replaceChildren();
      const key = choose.value,
        name = choose.selectedOptions[0].textContent;
      const before = new Set((await call("GET", "/api/events")).map(eventKey));
      const hook0 = await call("GET", "/api/webhook").catch(() => null);
      const sent = step(tr("Test alert from {name}", { name }));
      try {
        await call("POST", "/api/test-alert?path=" + key, "x=1");
        sent(true);
      } catch (e) {
        sent(false, e.message);
        start.disabled = false;
        return;
      }
      const at = new Date();
      const nvr = step(tr("The NVR was told"));
      await wait(13000); // an alert not shown to the NVR within 12 s counts as missed (CAM_DELIVERY_PROOF_MS)
      const [events, o] = await Promise.all([call("GET", "/api/events"), call("GET", "/api/overview")]);
      const missed = events.some((e) => !before.has(eventKey(e)) && e.kind == 5 && e.sensor == key);
      if (!o.nvr.set) nvr(null, tr("no NVR address is set, so the hub cannot tell (Recording > NVR)"));
      else if (missed || !o.nvr.listening)
        nvr(false, tr("the NVR is not listening; the hub keeps the alert and plays it once it does"));
      else nvr(true);
      const hook = step(tr("Notifications"));
      if (!hook0 || !hook0.url) hook(null, tr("not set up"));
      else {
        let h = hook0;
        for (let i = 0; i < 20 && (h.lastAt == hook0.lastAt || h.waiting); i++) {
          await wait(500);
          h = await call("GET", "/api/webhook").catch(() => h);
        }
        hook(h.lastAt != hook0.lastAt && /^HTTP 2/.test(h.last), hubText(h.last) || tr("no answer"));
      }
      const ha = step("Home Assistant"); // not words: a name
      ha(
        o.mqtt == "not set up" ? null : o.mqtt == "connected", // not words: what the hub says
        o.mqtt == "connected" ? tr("connected, so it got the test") : hubText(o.mqtt),
      );
      // The one step the hub cannot see: whether the NVR kept it. Asked, and the answer kept, so the Overview can
      // say when a recording was last found.
      const time = at.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
      const found = step(tr("A recording on the NVR"));
      const ask = el(
        "li",
        { className: "askRecorded" },
        el("p", {
          textContent: tr(
            "Now open the NVR's playback for the hub's channel: is there a recording at {time}, with {name}'s picture?",
            { time, name },
          ),
        }),
      );
      const yes = el("button", { className: "primary", textContent: tr("Yes, it recorded") }),
        no = el("button", { textContent: tr("No recording") });
      ask.append(el("p", null, yes, " ", no));
      steps.append(ask);
      yes.onclick = async () => {
        try {
          await call("POST", "/api/nvr/recorded", "x=1");
          found(true, tr("found at {time}", { time }));
        } catch (e) {
          found(true, e.message);
        }
        ask.remove();
        hub.loadOverview();
      };
      no.onclick = async () => {
        found(false, tr("not found"));
        const info = await call("GET", "/api/info").catch(() => null);
        ask.replaceChildren(
          el("p", { textContent: tr("Check these on the NVR, then test again:") }),
          info ? nvrChecklist(info) : "",
        );
      };
      start.disabled = false;
      hub.loadOverview();
    };
  }
  $("testAll").onclick = () => testEverything().catch((e) => notice(e.message, { err: true }));
  // The NVR page's own copy of the checklist, and its way into the test.
  (window.viewHooks = window.viewHooks || []).push(async (view) => {
    if (view != "nvr") return;
    const info = await call("GET", "/api/info").catch(() => null);
    if (info) $("nvrSetup").replaceChildren(nvrChecklist(info));
  });
  $("nvrTest").onclick = () => testEverything().catch((e) => notice(e.message, { err: true }));

  // ---- Add a sensor ----

  // A made-up, locally administered MAC address, for a device that has none to give.
  function madeUpMac() {
    const b = crypto.getRandomValues(new Uint8Array(6));
    b[0] = (b[0] & 0xfc) | 0x02;
    return [...b].map((x) => x.toString(16).padStart(2, "0").toUpperCase()).join("-");
  }

  function addSensor() {
    const body = el("div");
    const d = dialog(tr("Add a sensor"), body);
    const choice = (label, note, onclick) =>
      el(
        "p",
        null,
        el("button", { textContent: label, onclick }),
        el("span", { className: "note", textContent: " " + note }),
      );
    body.replaceChildren(
      el("p", { textContent: tr("What kind of sensor is it?") }),
      choice(tr("A sensor node"), tr("one of these nodes, which talks to the hub over its own radio"), () =>
        node(d, body),
      ),
      choice(tr("A device that calls a web address"), tr("such as a Shelly, a Tasmota plug or a script"), () =>
        web(d, body),
      ),
      el("p", null, closeButton(d)),
    );
  }

  async function node(d, body) {
    try {
      await call("POST", "/api/pairing/open", "x=1");
    } catch (e) {
      body.replaceChildren(
        el("p", { className: "portMsg err", textContent: e.message }),
        el("p", null, closeButton(d)),
      );
      return;
    }
    body.replaceChildren(
      el("p", {
        textContent: tr(
          "Pairing is open for 2 minutes. Power the node on, or reset it while holding its forget button. It appears on this page under Pairing with its fingerprint: check that it matches the node's, approve it, and say where each of its sensors is.",
        ),
      }),
      el("p", null, closeButton(d)),
    );
    location.hash = "espnow";
  }

  async function web(d, body) {
    const info = await call("GET", "/api/info");
    const name = el("input", { placeholder: tr("Back door"), maxLength: 40 }),
      mac = el("input", { value: madeUpMac(), size: 20 }),
      input = el("input", { type: "number", value: 1, min: 1, max: 255, className: "tiny" }),
      msg = el("p", { className: "portMsg" }),
      create = el("button", { textContent: tr("Add it") });
    body.replaceChildren(
      el("label", { className: "netRow" }, el("span", { textContent: tr("Where is it") }), name),
      el("label", { className: "netRow" }, el("span", { textContent: tr("Its MAC address") }), mac),
      el("p", {
        className: "note",
        textContent: tr("The device's own, if it shows one, or the made-up one here. Input 1 unless it has several."),
      }),
      el("label", { className: "netRow" }, el("span", { textContent: tr("Input") }), input),
      el("p", null, create, " ", closeButton(d)),
      msg,
    );
    create.onclick = async () => {
      const id = mac.value.trim().toUpperCase().replace(/:/g, "-"),
        path = id + "/" + input.value;
      let existed = false;
      const asked = Date.now();
      try {
        existed = (await call("GET", "/api/espnow")).nodes.some((n) => n.node + "/" + n.input == path);
        if (!existed) await call("POST", "/api/mkdir?path=" + path);
        if (name.value.trim())
          await call("POST", "/api/sensor-settings?path=" + path, "name=" + encodeURIComponent(name.value.trim()));
      } catch (e) {
        msg.className = "portMsg err";
        msg.textContent = e.message;
        return;
      }
      const base =
        "http://" +
        info.ip +
        (info.webPort == 80 ? "" : ":" + info.webPort) +
        "/sensor?mac=" +
        id +
        "&input=" +
        input.value +
        (info.token ? "&token=" + info.token : "");
      const heard = el("p", { className: "note", textContent: tr("Waiting for its first report...") });
      body.replaceChildren(
        existed
          ? el("p", {
              className: "note",
              textContent: name.value.trim()
                ? tr("That sensor already existed, so it was kept as it was, with the new name.")
                : tr("That sensor already existed, so it was kept as it was."),
            })
          : "",
        el("p", { textContent: tr("Set the device to call this address when it detects something:") }),
        copyField(base),
        el("p", {
          className: "note",
          textContent: tr("and, if it can, this one when it stops (optional: the alert ends by itself):"),
        }),
        copyField(base + "&state=clear"),
        heard,
        el("p", null, closeButton(d)),
      );
      for (let i = 0; i < 300 && d.open; i++) {
        await wait(2000);
        const esp = await call("GET", "/api/espnow").catch(() => null);
        const row = esp && esp.nodes.find((n) => n.node + "/" + n.input == path);
        // A report since this was set up, not one a sensor that already existed sent before.
        if (row && row.ago != null && Date.now() - row.ago * 1000 > asked - 2000) {
          heard.className = "portMsg";
          heard.textContent =
            "✓ " +
            (existed
              ? tr("A report arrived. It is ready; try a test alert from its page.")
              : tr("Its first report arrived. It is ready; try a test alert from its page."));
          heard.append(" ", hub.sensorLink(path, tr("Open its page")));
          return;
        }
      }
    };
  }
  $("addSensor").onclick = addSensor;
})();
