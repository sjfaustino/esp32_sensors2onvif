// The Nodes and pairing page: the nodes and their signal, pairing, and the nodes' firmware.
(() => {
  const { batteryLeft, fill, headRow, heardAgo, send, sensorLink, signal, updateText } = window.hub;
  let espTimer = 0;
  async function loadEsp() {
    try {
      const j = await call("GET", "/api/espnow");
      fill("espInfo", [
        [tr("Hub MAC address"), j.mac],
        [tr("WiFi channel"), j.channel],
        [tr("ESP-NOW key"), j.key],
      ]);
      showNodes(j);
      showNodeFirmware(j);
      showUnknown(j);
      loadPairing();
    } catch (e) {}
  }
  // The nodes and their sensors, or how to add the first.
  function showNodes(j) {
    const STATES = {
      active: tr("Active"),
      idle: tr("Idle"),
      silent: tr("Silent"),
      never: tr("Not heard yet"),
    };
    // A block for each node, as on the Overview: its signal in bars, its sensors' names, its address and chip, and a chip
    // for how it is; under it each sensor a line, then what the node says of itself. Every figure the table had is here.
    const byNode = new Map();
    for (const n of j.nodes) {
      if (!byNode.has(n.node)) byNode.set(n.node, []);
      byNode.get(n.node).push(n);
    }
    const fact = (label, value) => el("tr", null, el("td", { textContent: label }), el("td", null, value));
    $("espNodes").replaceChildren(
      ...[...byNode].map(([mac, rows]) => {
        const n = rows[0],
          names = rows.map((r) => r.name).filter(Boolean),
          bars = n.rssi == null ? 0 : n.rssi >= -67 ? 4 : n.rssi >= -75 ? 3 : n.rssi >= -80 ? 2 : 1,
          [words, kind] = rows.some((r) => r.state == "never")
            ? [STATES.never, "none"]
            : rows.some((r) => r.state == "silent")
              ? [STATES.silent, "bad"]
              : rows.some((r) => r.refused)
                ? [tr("Messages refused"), "bad"]
                : rows.some((r) => r.low)
                  ? [tr("Low battery"), "warn"]
                  : n.weak
                    ? [tr("Weak signal"), "warn"]
                    : rows.some((r) => r.state == "active")
                      ? [STATES.active, "bad"]
                      : [tr("Well"), "ok"];
        return el(
          "div",
          { className: "nodeBlock" },
          el(
            "div",
            { className: "ovNode" },
            el(
              "span",
              { className: "signal" + (n.weak ? " weak" : ""), ariaHidden: "true" },
              ...[1, 2, 3, 4].map((k) => el("i", { className: k <= bars ? "on" : "" })),
            ),
            el(
              "span",
              { className: "ovNodeText" },
              el("b", { textContent: names.join(", ") || tr("(no name)") }),
              el("small", null, el("a", { href: "#node:" + mac, textContent: mac }), n.chip ? " · " + n.chip : ""),
            ),
            window.hub.chip(words, kind),
          ),
          el(
            "table",
            { className: "info nodeFacts" },
            // Each sensor: its name, input, state, when heard, its last report's number and any refused.
            ...rows.map((r) =>
              fact(
                tr("Sensor {n}", { n: r.input }),
                el(
                  "span",
                  null,
                  Object.assign(sensorLink(r.node + "/" + r.input, r.name || tr("(no name)")), { className: "inText" }),
                  ": " +
                    STATES[r.state] +
                    (r.state == "silent"
                      ? " " + tr("(no report for {n} minutes)", { n: Math.round(r.silentAfter / 60) })
                      : "") +
                    ", " +
                    heardAgo(r.ago) +
                    (r.counter == null ? "" : ", " + tr("report {n}", { n: r.counter })) +
                    (r.refused ? ", " + tr("{n} refused ({why})", { n: r.refused, why: hubText(r.refusal) }) : ""),
                ),
              ),
            ),
            fact(
              tr("Battery"),
              (n.battery == null ? "-" : n.battery + "%" + (n.low ? tr(" (low)") : "")) +
                (n.saving ? tr(", saving it") : "") +
                (n.daysLeft == null ? "" : ", " + batteryLeft(n.daysLeft)),
            ),
            fact(
              tr("Signal"),
              signal(n.rssi) + (n.weak ? tr(", weak on average") : "") + (n.inLongRange ? ", " + tr("Long Range") : ""),
            ),
            fact(tr("Sensor type"), n.sensor || "-"),
            fact(tr("Key"), (n.paired ? tr("its own") : tr("shared")) + (n.sealed ? tr(", sealed") : "")),
            fact(tr("Firmware"), (versionText(n.version) || "-") + (n.update ? ", " + updateText(n) : "")),
            fact(
              tr("Restarts"),
              n.restarts == null
                ? "-"
                : tr("{n}, last: {why}", { n: n.restarts, why: hubText(n.restart) }) +
                    (n.restartFault ? tr(" (a fault)") : ""),
            ),
            fact(tr("Last alert took"), n.responseMs == null ? "-" : n.responseMs + " ms"),
          ),
        );
      }),
    );
    if (j.nodes.length) $("espEmpty").replaceChildren();
    else if (!$("espEmpty").childElementCount)
      // refreshed every 3 s; the buttons stay put
      window.hub.empty(
        $("espEmpty"),
        tr("No sensor nodes yet"),
        tr("Allow pairing and start a node in pairing mode, or add a device that calls a web address."),
        el("button", {
          className: "primary",
          textContent: tr("Allow pairing"),
          onclick: () => $("pairOpen").click(),
        }),
        el("button", { textContent: tr("Add a sensor"), onclick: () => $("addSensor").click() }),
      );
  }
  // The node firmware files on the hub, and how far each has got.
  function showNodeFirmware(j) {
    // Each file: how many nodes of its chip run it, and whether it is tried on one node first. Redrawn only when that
    // changes, so a choice being made is not cut short by the refresh.
    const nodesOf = (f) => {
      const seen = new Map();
      for (const n of j.nodes) if (n.chip == f.name && !seen.has(n.node)) seen.set(n.node, n);
      return [...seen.values()];
    };
    const nameOf = (mac) =>
      j.nodes
        .filter((n) => n.node == mac)
        .map((n) => n.name)
        .filter(Boolean)
        .join(", ") || mac;
    const rollout = (f, nodes) => {
      const on = nodes.filter((n) => n.version == f.version).length;
      const counted = tr("{on} of {all} nodes run it.", { on, all: nodes.length });
      if (!f.pilot) return counted + " " + tr("Offered to every node of this chip.");
      const pilot = nodes.find((n) => n.node == f.pilot) || {},
        name = nameOf(f.pilot);
      // Why the hub holds it from the others, by the word it says, whatever the pilot's day says.
      const held = {
        undone: () => tr("{name} had it undone, so it is not offered to the others.", { name }),
        gone: () =>
          tr("{name} is no longer on the hub, so it is not offered to the others. Choose another node to try it on.", {
            name,
          }),
        "not-running": () => tr("{name} no longer runs it, so it is not offered to the others.", { name }),
        silent: () => tr("{name} has gone silent since it took it, so it is not offered to the others.", { name }),
        // Shown once its day is over: until then, how long is left says more.
        "not-heard": () =>
          f.pilotLeft
            ? ""
            : tr("{name} has not been heard since the hub started, so the others wait until it is.", { name }),
      };
      const reason = (held[pilot.update == "update undone" ? "undone" : f.pilotHeld] || (() => ""))(); // not words: as the hub says it
      return (
        counted +
        " " +
        (reason ||
          (!f.pilotRuns
            ? tr("Tried on {name} first; the others get it a day after it runs it.", { name })
            : f.pilotLeft
              ? tr("{name} runs it; the others get it in {n} h.", { name, n: Math.ceil(f.pilotLeft / 3600) })
              : tr("{name} ran it for a day, so the others get it too.", { name })))
      );
    };
    const key = JSON.stringify([j.nodeFirmware, j.nodes.map((n) => [n.node, n.chip, n.version, n.update, n.name])]);
    if ($("nfList").dataset.key != key) {
      $("nfList").dataset.key = key;
      $("nfList").replaceChildren(
        ...(j.nodeFirmware.length
          ? [headRow([tr("Chip"), tr("Version"), tr("Size"), tr("Nodes"), tr("Try it first on"), ""])]
          : [el("tr", null, el("td", { textContent: tr("None on the hub.") }))]),
        ...j.nodeFirmware.map((f) => {
          const nodes = nodesOf(f);
          const pilot = el(
            "select",
            {
              ariaLabel: tr("The node to try it on first"),
              onchange: async () => {
                try {
                  await call("POST", "/api/node-firmware/pilot", "chip=" + f.chip + "&mac=" + pilot.value);
                  notice(
                    pilot.value
                      ? tr("It is tried on {name} first", { name: nameOf(pilot.value) })
                      : tr("Offered to every node"),
                  );
                  loadEsp();
                } catch (e) {
                  $("nfMsg").textContent = e.message;
                }
              },
            },
            el("option", { value: "", textContent: tr("No node: every node at once") }),
            ...nodes.map((n) =>
              el("option", { value: n.node, textContent: nameOf(n.node), selected: n.node == f.pilot }),
            ),
          );
          return el(
            "tr",
            null,
            ...[f.name, versionText(f.version), Math.round(f.size / 1024) + " KB", rollout(f, nodes)].map((v) =>
              el("td", { textContent: v }),
            ),
            el("td", null, pilot),
            el(
              "td",
              null,
              el("button", {
                textContent: tr("Delete"),
                onclick: async () => {
                  try {
                    await call("POST", "/api/node-firmware/delete", "chip=" + f.chip);
                    loadEsp();
                  } catch (e) {
                    $("nfMsg").textContent = e.message;
                  }
                },
              }),
            ),
          );
        }),
      );
    }
  }
  // Senders heard that the hub does not know, each with a button to add it.
  function showUnknown(j) {
    $("espUnknown").replaceChildren(
      ...(j.unknown.length
        ? [headRow([tr("Node"), tr("Sensor"), tr("Last heard"), tr("Signal"), tr("Messages"), ""])]
        : []),
      ...j.unknown.map((n) =>
        el(
          "tr",
          null,
          ...[n.mac, n.input, heardAgo(n.ago), signal(n.rssi), n.messages].map((v) => el("td", { textContent: v })),
          el(
            "td",
            null,
            el("button", {
              textContent: tr("Add node"),
              onclick: async () => {
                try {
                  await call("POST", "/api/mkdir?path=" + n.mac + "/" + n.input);
                  loadEsp();
                  load();
                } catch (e) {
                  $("espNone").textContent = e.message;
                }
              },
            }),
          ),
        ),
      ),
    );
    $("espNone").textContent = j.unknown.length
      ? tr("These are ignored until added under Sensors > Sensors.")
      : tr("None since the hub last started.");
  }
  // Nodes waiting for approval, each with its key's fingerprint to compare with the node's label.
  async function loadPairing() {
    try {
      const p = await call("GET", "/api/pairing");
      $("pairOpen").disabled = !p.ready;
      $("pairState").textContent = !p.ready
        ? tr("Not available on this hub.")
        : (p.open ? tr("Open for {n} s more.", { n: p.open }) : tr("Closed.")) +
          " " +
          tr("The hub's fingerprint is {fingerprint}.", { fingerprint: p.hub });
      $("pairWaiting").replaceChildren(
        ...(p.waiting.length
          ? [headRow([tr("Node"), tr("Sensors"), tr("Fingerprint"), tr("Last heard"), tr("Signal"), ""])]
          : []),
        ...p.waiting.map((n) =>
          el(
            "tr",
            null,
            ...[
              n.mac +
                (n.paired
                  ? tr(" (paired before, with another key)")
                  : n.known
                    ? tr(" (added before, without pairing)")
                    : ""),
              n.inputs,
              n.fingerprint,
              heardAgo(n.ago),
              signal(n.rssi),
            ].map((v) => el("td", { textContent: v })),
            el(
              "td",
              null,
              el("button", {
                textContent: tr("Approve"),
                onclick: async () => {
                  if (
                    !(await ask(
                      tr("Only if its label shows the fingerprint {fingerprint}.", { fingerprint: n.fingerprint }),
                      {
                        title: tr("Approve {mac}?", { mac: n.mac }),
                        ok: tr("Approve"),
                      },
                    ))
                  )
                    return;
                  try {
                    await call(
                      "POST",
                      "/api/pairing/approve",
                      "mac=" + n.mac + "&fingerprint=" + encodeURIComponent(n.fingerprint),
                    );
                    // Named now, so no sensor goes into service as a MAC address in every alert and notification.
                    for (let i = 1; i <= n.inputs; i++) {
                      const where = await ask(
                        tr("For example: Back door. Alerts and notifications will use this name."),
                        {
                          title:
                            n.inputs > 1
                              ? tr("Where is sensor {n} of this node?", { n: i })
                              : tr("Where is this sensor?"),
                          input: "",
                          ok: tr("Save name"),
                          cancel: tr("Skip"),
                        },
                      );
                      if (where && where.trim())
                        await call(
                          "POST",
                          "/api/sensor-settings?path=" + n.mac + "/" + i,
                          "name=" + encodeURIComponent(where.trim()),
                        ).catch((e) =>
                          notice(
                            tr("The name was not saved: {why}. Name it on the Sensors page.", { why: e.message }),
                            {
                              err: true,
                            },
                          ),
                        );
                    }
                    $("pairMsg").textContent = tr("Paired {mac}. It starts reporting once it hears the hub again.", {
                      mac: n.mac,
                    });
                    loadEsp();
                    load();
                    // Until its hardware is chosen, a node runs a radar on its default pin, whatever is wired to it.
                    if (
                      await ask(
                        tr(
                          "Until you do, it runs its built-in settings, which may not be what is wired to it, and would then report nothing, or wrongly.",
                        ),
                        { title: tr("Now choose its sensor and pins"), ok: tr("Choose them now"), cancel: tr("Later") },
                      )
                    ) {
                      window.openHardwareFor = n.mac;
                      location.hash = "sensors";
                    }
                  } catch (e) {
                    $("pairMsg").textContent = e.message;
                  }
                },
              }),
              " ",
              el("button", {
                className: "del",
                textContent: tr("Reject"),
                onclick: async () => {
                  try {
                    await call("POST", "/api/pairing/reject", "mac=" + n.mac);
                    loadPairing();
                  } catch (e) {
                    $("pairMsg").textContent = e.message;
                  }
                },
              }),
            ),
          ),
        ),
      );
    } catch (e) {}
  }
  $("pairOpen").onclick = async () => {
    try {
      await call("POST", "/api/pairing/open", "x=1");
      loadPairing();
    } catch (e) {
      $("pairMsg").textContent = e.message;
    }
  };
  // The hub's place, for the solar nodes' sunshine forecast, and how reading the weather last went.
  async function loadWeather(all) {
    try {
      const w = await call("GET", "/api/weather");
      if (all) $("wxPlace").value = w.place;
      const today = w.days.find((d) => d.date == w.today),
        mj = (d) => (d && d.centiMj != null ? (d.centiMj / 100).toFixed(1) + " MJ/m²" : "-");
      fill(
        "wxInfo",
        !w.on
          ? [[tr("Weather"), tr("No place saved")]]
          : [
              [
                tr("Last read"),
                w.last
                  ? hubText(w.last) + (w.lastAt ? ", " + new Date(w.lastAt).toLocaleString() : "")
                  : tr("None yet"),
              ],
              [tr("Sunshine today"), mj(today)],
              [tr("Days known"), w.days.length ? String(w.days.length) : "-"],
            ],
      );
    } catch (e) {}
  }
  $("savePlace").onclick = async () => {
    const place = $("wxPlace").value.replace(/\s+/g, "");
    if (
      await send(
        $("wxMsg"),
        "/api/weather",
        "place=" + encodeURIComponent(place) + "&forget=" + (place ? 0 : 1),
        place ? tr("Saved. The weather is read now.") : tr("Saved: no place, so no weather."),
      )
    )
      loadWeather(true);
  };
  $("testPlace").onclick = async () => {
    if (await send($("wxMsg"), "/api/weather/test", "x=1", tr("Reading the weather…")))
      for (let i = 0; i < 10; i++) {
        await new Promise((r) => setTimeout(r, 1000));
        await loadWeather(false);
      }
  };
  function setEsp(on) {
    clearInterval(espTimer);
    if (on) {
      loadEsp();
      loadWeather(true);
      call("GET", "/api/alerts")
        .then((a) => ($("espAlarm").checked = a.alarm))
        .catch(() => {});
      espTimer = setInterval(() => document.hidden || loadEsp(), 3000);
    }
  }
  // Refused, the switch goes back to what the hub has, and says why: it must never show an alarm the hub will not raise.
  $("espAlarm").onchange = (e) => {
    const box = e.target,
      on = box.checked;
    call("POST", "/api/alerts", "alarm=" + (on ? 1 : 0))
      .then(() => notice(on ? tr("Node problems now raise the alarm") : tr("Node problems no longer raise the alarm")))
      .catch((err) => {
        box.checked = !on;
        notice(tr("Not changed: {why}", { why: err.message }), { err: true });
      });
  };
  $("nfSend").onclick = async () => {
    const m = $("nfMsg"),
      f = $("nfFile").files[0];
    m.className = "portMsg";
    if (!f) {
      showMsg(m, tr("Choose a node's firmware .bin file first."), true);
      return;
    }
    m.textContent = tr("Uploading. Keep this page open.");
    if (
      await send(
        m,
        "/api/node-firmware",
        f,
        tr("Done. The nodes of that chip update after their next report."),
        "PUT",
        tr("The upload failed."),
      )
    )
      loadEsp();
  };
  (window.viewHooks = window.viewHooks || []).push((view) => {
    setEsp(view == "espnow");
  });
})();
