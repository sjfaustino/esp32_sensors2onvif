// The Overview: arming, what happened since, the hub at a glance, and Getting started.
(() => {
  const { fill, chip, readyItems, sensorLink, showStatus, statusLost, showMode, MODE_WORDS, repeat } = window.hub;
  // The panel's icon for each mode: a closed lock, a house, an open lock. Fixed markup, never from the hub.
  const ICONS = {
    away: '<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 8 0v4"/>',
    home: '<path d="M3 11l9-7 9 7"/><path d="M5 10v10h14V10"/><path d="M10 20v-6h4v6"/>',
    disarmed: '<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 7.5-2"/>',
  };
  // The arm mode, refreshed as Home Assistant can change it. A disarm may end by itself, so forgetting to arm is safe.
  const DISARM_TIMES = [
    [30, tr("30 minutes")],
    [60, tr("1 hour")],
    [120, tr("2 hours")],
    [240, tr("4 hours")],
    [480, tr("8 hours")],
    [720, tr("12 hours")],
    [1440, tr("1 day")],
    [0, tr("until armed again")],
  ];
  for (const id of ["armFor", "rearmDefault"])
    $(id).replaceChildren(
      ...DISARM_TIMES.map(([m, t]) =>
        el("option", { value: m, textContent: id == "armFor" && m ? tr("for {time}", { time: t }) : t }),
      ),
    );
  let armWasMode = null,
    armMode = null; // as the hub last said, for a change to be undone back to
  function timeLeft(s) {
    const m = Math.ceil(s / 60);
    return m < 60
      ? tr("{m} min", { m })
      : m % 60
        ? tr("{h} h {m} min", { h: Math.floor(m / 60), m: m % 60 })
        : tr("{h} h", { h: Math.floor(m / 60) });
  }
  async function loadArm() {
    try {
      const a = await call("GET", "/api/arm");
      armMode = a.mode;
      $("armPanel").className = "armPanel " + a.mode;
      $("armTitle").textContent = MODE_WORDS[a.mode] || a.mode;
      $("armState").textContent =
        a.mode == "away"
          ? tr("Every sensor counts.")
          : a.mode == "home"
            ? tr("Interior sensors are logged but not sent to the NVR.")
            : (!a.timed
                ? tr("Until armed again.")
                : a.left_s != null
                  ? tr("Arms again in {time}.", { time: timeLeft(a.left_s) })
                  : tr("Arms again soon.")) +
              " " +
              tr("Alerts are logged but not sent to the NVR, so nothing is recorded.");
      if ($("armIcon").dataset.mode != a.mode) {
        $("armIcon").innerHTML =
          '<svg width="30" height="30" viewBox="0 0 24 24" fill="none" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">' +
          (ICONS[a.mode] || "") +
          "</svg>";
        $("armIcon").dataset.mode = a.mode;
      }
      showMode(a.mode);
      if (armWasMode !== a.mode) $("armFor").value = a.rearm; // only when the mode changes, so a choice being made stays
      armWasMode = a.mode;
      if (document.activeElement != $("rearmDefault")) $("rearmDefault").value = a.rearm;
      $("armAway").disabled = a.mode == "away";
      $("armHome").disabled = a.mode == "home";
      for (const [id, m] of [
        ["armAway", "away"],
        ["armHome", "home"],
        ["disarmBtn", "disarmed"],
      ])
        $(id).setAttribute("aria-pressed", a.mode == m);
      $("armWarn").hidden = a.mode != "disarmed";
    } catch (e) {}
  }
  // A short next step for each problem the Overview lists.
  const PROBLEM_HINT = {
    silent: tr("check its battery, or whether it was moved"),
    "low battery": tr("replace or charge it"),
    "weak signal": tr("move it or the hub closer"),
    "not charging": tr("check its solar panel: it may be covered, dirty, broken or stolen"), // not words: the key, as the hub says it
    "battery to run low": tr("its page shows the forecast; clean or turn the panel, or charge it"), // not words: the key, as the hub says it
    "messages refused": tr("it may have the wrong key; pair it again"),
    "hardware not chosen": tr("choose its sensor and pins under Hardware on the Sensors page"), // not words: the key, as the hub says it
  };
  // One line for each kind of problem, then the sensors by name (the node and input in the link's title), the first
  // few only until "and N more" is pressed, so a site with many silent sensors stays readable.
  const PROBLEM_NAMES = 5,
    problemsOpen = new Set(); // the kinds shown whole, kept across the page's refreshes
  function problemsCell(problems) {
    if (!problems.length) return el("span", null, tr("None"));
    const kinds = new Map();
    for (const p of problems) kinds.set(p.problem, (kinds.get(p.problem) || []).concat(p));
    return el(
      "div",
      { className: "problemList" },
      ...[...kinds].map(([kind, ps]) => {
        const words = hubText(kind),
          shown = problemsOpen.has(kind) || ps.length <= PROBLEM_NAMES + 1 ? ps : ps.slice(0, PROBLEM_NAMES),
          line = el(
            "div",
            null,
            el("b", null, words.charAt(0).toUpperCase() + words.slice(1)),
            PROBLEM_HINT[kind] ? " (" + PROBLEM_HINT[kind] + ")" : "",
            ": ",
            ...shown.flatMap((p, i) => {
              const a = sensorLink(p.sensor, p.name || p.sensor);
              a.title = p.sensor;
              return (i ? [", "] : []).concat(a);
            }),
          );
        if (shown.length < ps.length)
          line.append(
            " ",
            el("a", {
              href: "#",
              className: "inText",
              textContent: tr("and {n} more", { n: ps.length - shown.length }),
              onclick: (ev) => {
                ev.preventDefault();
                ev.stopPropagation();
                problemsOpen.add(kind);
                line.replaceWith(problemsCell(ps).firstChild);
              },
            }),
          );
        return line;
      }),
    );
  }
  // Each sensor once, the most first: "Back door 02:14", "Gate 3 times, 02:15 to 02:17", up to six, then "and more".
  function bySensor(alerts, clock) {
    const groups = new Map();
    for (const e of alerts) {
      const key = e.sensor;
      if (!groups.has(key)) groups.set(key, { name: e.name || e.sensor, first: e, last: e, n: 0 });
      const g = groups.get(key);
      g.n++;
      g.last = e;
    }
    const all = [...groups.values()].sort((a, b) => b.n - a.n);
    return (
      all
        .slice(0, 6)
        .map((g) =>
          g.n == 1
            ? g.name + " " + clock(g.first)
            : clock(g.first) == clock(g.last)
              ? tr("{name} {n} times, {time}", { name: g.name, n: g.n, time: clock(g.first) })
              : tr("{name} {n} times, {from} to {to}", {
                  name: g.name,
                  n: g.n,
                  from: clock(g.first),
                  to: clock(g.last),
                }),
        )
        .join(", ") + (all.length > 6 ? tr(" and more") : "")
    );
  }
  // The paired nodes, a line each: signal bars, the name its first sensor has, what it is and how it is heard, and a chip
  // for how it is, the worst first. The Nodes and pairing page has the rest.
  function showNodes(rows) {
    const nodes = new Map();
    for (const r of rows.filter((r) => r.paired)) {
      if (!nodes.has(r.node)) nodes.set(r.node, []);
      nodes.get(r.node).push(r);
    }
    $("ovNodesBox").hidden = !nodes.size;
    $("ovNodes").replaceChildren(
      ...[...nodes].map(([mac, rs]) => {
        const r = rs[0],
          named = rs.find((x) => x.name),
          bars = r.rssi == null ? 0 : r.rssi >= -67 ? 4 : r.rssi >= -75 ? 3 : r.rssi >= -80 ? 2 : 1,
          [words, kind] = rs.some((x) => x.state == "never")
            ? [tr("Not heard yet"), "none"]
            : rs.some((x) => x.state == "silent")
              ? [tr("Silent"), "bad"]
              : rs.some((x) => x.refused)
                ? [tr("Messages refused"), "bad"]
                : rs.some((x) => x.low)
                  ? [tr("Low battery"), "warn"]
                  : r.weak
                    ? [tr("Weak signal"), "warn"]
                    : [tr("Well"), "ok"],
          about = [
            r.sensor,
            r.rssi == null ? "" : r.rssi + " dBm",
            r.inLongRange ? tr("Long Range") : "",
            r.battery == null ? "" : r.battery + " %",
          ].filter(Boolean);
        return el(
          "a",
          { className: "ovNode", href: "#node:" + mac },
          el(
            "span",
            { className: "signal" + (r.weak ? " weak" : ""), ariaHidden: "true" },
            ...[1, 2, 3, 4].map((i) => el("i", { className: i <= bars ? "on" : "" })),
          ),
          el(
            "span",
            { className: "ovNodeText" },
            el("b", { textContent: named ? named.name : mac }),
            el("small", { textContent: about.join(" · ") }),
          ),
          chip(words, kind),
        );
      }),
    );
  }
  // "Since armed away at 23:10: 2 alerts, Back door 02:14 and Gate 02:15; all reached the NVR", from the events kept.
  function sinceArmed(events, mode, nvrSet) {
    const ARM = [11, 14],
      at = (e) => (e.received ? new Date(e.received) : null),
      clock = (d) =>
        !d
          ? "?"
          : d.toDateString() == new Date().toDateString()
            ? d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })
            : d.toLocaleString([], { weekday: "short", hour: "2-digit", minute: "2-digit" });
    let end = 0;
    if (mode == "disarmed") {
      end = events.findIndex((e) => e.kind == 12);
      if (end < 0) return "";
    }
    const start = events.findIndex((e, i) => i > end && ARM.includes(e.kind));
    const span = events.slice(mode == "disarmed" ? end + 1 : 0, start < 0 ? events.length : start);
    const alerts = span.filter((e) => e.sensor != "hub" && ((e.kind == 0 && e.active) || e.kind == 15)).reverse(),
      missed = span.filter((e) => e.kind == 5).length,
      // The NVR listened again after the newest of them: the hub played them to it then.
      lastMissed = events.findIndex((e) => e.kind == 5),
      caughtUp = lastMissed >= 0 && events.slice(0, lastMissed).some((e) => e.kind == 7);
    const head =
      start < 0
        ? mode == "disarmed"
          ? tr("Before the disarm at {time}", { time: clock(at(events[end])) })
          : tr("Since it was last armed")
        : mode == "disarmed"
          ? tr("While armed, {from} to {to}", { from: clock(at(events[start])), to: clock(at(events[end])) })
          : tr("Since armed at {time}", { time: clock(at(events[start])) });
    const count =
      start < 0
        ? trCount(alerts.length, "at least {n} alert", "at least {n} alerts")
        : trCount(alerts.length, "{n} alert", "{n} alerts");
    return (
      head +
      ": " +
      (alerts.length
        ? count +
          ", " +
          bySensor(alerts, (e) => clock(at(e))) +
          "; " +
          (missed
            ? caughtUp
              ? tr("{n} came while the NVR was not listening, and were played to it once it listened again", {
                  n: missed,
                })
              : tr("{n} did not reach the NVR yet; the hub keeps them until it listens", { n: missed })
            : nvrSet
              ? tr("all reached the NVR")
              : tr("with no NVR address set, the hub cannot tell whether they reached it"))
        : tr("no alerts."))
    );
  }
  // The summary every few seconds; arm details and alerts since arming on a change, or every 30 s.
  let changeKey = "",
    fullAt = 0;
  // For production: what only a person can check, kept on the hub as they say. Built once, then only its ticks change.
  function showProduction(r) {
    const set = !!r.videoLoss,
      list = $("ovProd");
    if (list.dataset.set == String(set)) return;
    list.dataset.set = String(set);
    const toggle = el("button", {
      textContent: set ? tr("Not set any more") : tr("It is set"),
      onclick: async () => {
        toggle.disabled = true;
        try {
          await call("POST", "/api/nvr/video-loss", "set=" + (set ? "0" : "1"));
          loadOverview(true);
        } catch (e) {
          notice(e.message, { err: true });
          toggle.disabled = false;
        }
      },
    });
    list.replaceChildren(
      el(
        "li",
        null,
        el("span", { className: set ? "yes" : "no", textContent: set ? "✓ " : "✗ " }),
        tr("The NVR alarms when the hub's channel loses video"),
        el("p", {
          className: "hint",
          textContent: tr(
            "A hub that is unplugged, broken or taken cannot say so itself, but its video stops. On the NVR, turn on the video-loss alarm for the hub's channel, with a notice to your phone or the NVR's buzzer.",
          ),
        }),
        toggle,
      ),
    );
  }
  // The radio nodes at a glance, coloured by the worst of them, and a way to the Nodes and pairing page.
  function nodesCell(n) {
    if (!n) return "";
    if (!n.count) return el("a", { href: "#espnow", textContent: tr("None yet: add one") });
    const parts = [
      [n.fine, tr("{n} well", { n: n.fine })],
      [n.unheard, tr("{n} not heard yet", { n: n.unheard })],
      [n.silent, tr("{n} silent", { n: n.silent })],
      [n.lowBattery, tr("{n} battery low", { n: n.lowBattery })],
      [n.weak, tr("{n} weak signal", { n: n.weak })],
      [n.restarting, tr("{n} restarting by a fault", { n: n.restarting })],
      [n.runningOut, tr("{n} battery running out this month", { n: n.runningOut })],
      [n.notCharging, tr("{n} solar panel not charging", { n: n.notCharging })],
      [n.signalDropped, tr("{n} signal dropped", { n: n.signalDropped })],
      [n.lostAlerts, tr("{n} lost alerts this week", { n: n.lostAlerts })],
      [n.updating, tr("{n} updating", { n: n.updating })],
    ]
      .filter(([count]) => count)
      .map(([, text]) => text);
    const text = trCount(n.count, "{n} node", "{n} nodes") + ": " + parts.join(", ");
    return el(
      "a",
      { href: "#espnow" },
      chip(
        text,
        n.silent
          ? "bad"
          : n.unheard || n.lowBattery || n.weak || n.restarting || n.runningOut || n.signalDropped || n.lostAlerts
            ? "warn"
            : "ok",
      ),
    );
  }
  async function loadOverview(force) {
    let o;
    try {
      o = await call("GET", "/api/overview", undefined, { timeout: 10000 });
    } catch (e) {
      statusLost(); // the rest of the page keeps what it had, and the bar says how old that is
      return;
    }
    try {
      const key = JSON.stringify([o.mode, o.last, o.active.length]),
        full = force === true || key != changeKey || Date.now() - fullAt > 30000;
      if (full) {
        changeKey = key;
        fullAt = Date.now();
        loadArm();
      }
      const who = (s) => (s.name ? s.name + " (" + s.sensor + ")" : s.sensor);
      const listOf = (items, line) =>
        el("span", null, ...(items.length ? items.flatMap((x, i) => (i ? ["; "] : []).concat(line(x))) : [tr("None")]));
      // Home Assistant's connection, as the hub words it: not set up, connected, connecting, or why it failed.
      const mqtt = o.mqtt || "",
        mqttChip =
          mqtt == "not set up" // not words: as the hub says it
            ? chip(tr("Not set up"), "none")
            : mqtt == "connected"
              ? chip(tr("Connected"), "ok")
              : mqtt == "connecting"
                ? chip(tr("Connecting"), "warn")
                : chip(hubText(mqtt).charAt(0).toUpperCase() + hubText(mqtt).slice(1), "bad");
      fill("ovNow", [
        [
          tr("Alerts"),
          listOf(o.active, (a) => [sensorLink(a.sensor, who(a)), a.past ? tr(" (a past event replaying)") : ""]),
        ],
        [tr("Nodes"), nodesCell(o.nodes)],
        [tr("Sensor problems"), problemsCell(o.problems)],
        // Muted from Telegram: its messages only; the NVR still records its alerts.
        ...(o.muted && o.muted.length
          ? [
              [
                tr("Messages muted"),
                el(
                  "span",
                  null,
                  ...o.muted.map((m) =>
                    el(
                      "span",
                      { className: "mutedOne" },
                      sensorLink(m.sensor, m.name || m.sensor),
                      " " + tr("{n} min more", { n: Math.ceil(m.left_s / 60) }) + " ",
                      el("button", {
                        textContent: tr("Unmute"),
                        onclick: async () => {
                          await call("POST", "/api/unmute", "sensor=" + encodeURIComponent(m.sensor));
                          loadOverview(true);
                        },
                      }),
                    ),
                  ),
                ),
              ],
            ]
          : []),
        [
          tr("Last alert"),
          o.last
            ? el(
                "span",
                null,
                who(o.last) +
                  ", " +
                  hubText(o.last.event) +
                  (o.last.received ? ", " + new Date(o.last.received).toLocaleString() : ""),
                o.last.received ? ", " : "",
                o.last.received
                  ? el("a", {
                      className: "inText",
                      href: "#timeline:" + Math.floor(Date.parse(o.last.received) / 1000),
                      textContent: tr("Show the path"),
                    })
                  : "",
              )
            : tr("None in the history"),
        ],
      ]);
      fill("ovInfo", [
        [
          "NVR",
          !o.nvr.set
            ? chip(tr("No address set"), "warn")
            : o.nvr.listening
              ? chip(o.nvr.streams ? tr("Listening, watching the video") : tr("Listening"), "ok")
              : o.nvr.elsewhere
                ? chip(
                    tr("Not listening: its address {ip} is not on this Wi-Fi network, {net}", {
                      ip: o.nvr.ip,
                      net: o.network.joined,
                    }),
                    "bad",
                  )
                : chip(tr("Not listening: alerts are not reaching it"), "bad"),
        ],
        // Only while alerts wait: kept for it, as while it is away, and played to it once it listens again.
        ...(o.nvr.waiting ? [[tr("Waiting for the NVR"), waitingCell(o.nvr.waiting)]] : []),
        [
          "Telegram", // not words: a name
          !o.telegram || !o.telegram.set
            ? chip(tr("Not set up"), "none")
            : o.telegram.last == "sent" // not words: as the hub says it
              ? chip(tr("Sending"), "ok")
              : o.telegram.last
                ? chip(hubText(o.telegram.last), "bad")
                : tr("Nothing sent yet"),
        ],
        [
          tr("Outside check"),
          !o.check || !o.check.set
            ? chip(tr("Not set up"), "none")
            : !o.check.sent
              ? tr("Nothing sent yet")
              : o.check.ok
                ? chip(tr("Getting through"), "ok")
                : chip(hubText(o.check.last), "bad"),
        ],
        [
          tr("Web address"),
          !o.webhook.set
            ? chip(tr("Not set up"), "none")
            : o.webhook.last
              ? tr("Last message: {result}", { result: hubText(o.webhook.last) })
              : tr("Nothing sent yet"),
        ],
        ["Home Assistant", mqttChip], // not words: a name
      ]);
      if (full)
        call("GET", "/api/espnow")
          .then((e) => showNodes(e.nodes))
          .catch(() => {});
      if (full)
        call("GET", "/api/events")
          .then((events) => ($("ovSince").textContent = sinceArmed(events, o.mode, o.nvr.set)))
          .catch(() => {});
      showStatus(o);
      const items = readyItems(o);
      $("ovReadyBox").hidden = items.every((i) => i.ok);
      showProduction(o.ready);
      showWizard(items);
      $("ovReady").replaceChildren(
        ...items.map((i) =>
          el(
            "li",
            null,
            el("span", { className: i.ok ? "yes" : "no", textContent: i.ok ? "✓ " : "✗ " }),
            i.text,
            // A step done on this page, as the test, has its own action: its link would go nowhere, as the page is open.
            i.ok
              ? ""
              : el("a", {
                  href: "#" + i.view,
                  textContent: tr("Fix"),
                  onclick: i.run
                    ? (ev) => {
                        ev.preventDefault();
                        i.run();
                      }
                    : null,
                }),
          ),
        ),
      );
    } catch (e) {}
  }
  // The first setup step left, at the top; hidden for now, the list stays at the foot.
  function laterKey() {
    try {
      return localStorage.getItem("wizardLater") == "1";
    } catch (e) {
      return false;
    }
  }
  function showWizard(items) {
    const left = items.filter((i) => !i.ok),
      next = left[0];
    $("wizard").hidden = !next || laterKey();
    $("wizBack").hidden = !$("wizard").hidden;
    // While the step shown is the test, its button is the page's Test everything, so the page does not offer it twice.
    $("testRow").hidden = !$("wizard").hidden && !!next.run;
    if (!next) return;
    const done = items.length - left.length;
    $("wizTitle").textContent = done
      ? tr("Getting started: {done} of {total} done", { done, total: items.length })
      : tr("Getting started");
    $("wizDone").style.width = Math.round((100 * done) / items.length) + "%";
    $("wizStep").textContent = next.text;
    $("wizHelp").textContent = next.help;
    $("wizGo").textContent = next.go;
    $("wizGo").onclick = () => (next.run ? next.run() : (location.hash = next.view));
  }
  $("wizLater").onclick = () => {
    try {
      localStorage.setItem("wizardLater", "1");
    } catch (e) {}
    $("wizard").hidden = true;
    $("wizBack").hidden = false;
    $("testRow").hidden = false;
  };
  $("wizBack").onclick = (e) => {
    e.preventDefault();
    try {
      localStorage.removeItem("wizardLater");
    } catch (er) {}
    loadOverview();
    scrollTo(0, 0);
  };
  // Changes the mode with an undo notice; a refusal shows the hub's reason.
  async function setMode(mode, minutes, done) {
    const before = armMode;
    try {
      await call("POST", "/api/arm", "mode=" + mode + "&for=" + (minutes || 0));
      notice(done || MODE_WORDS[mode], {
        undo:
          before && before != mode
            ? () => setMode(before, 0, tr("Back to {mode}", { mode: MODE_WORDS[before].toLowerCase() }))
            : null,
      });
    } catch (e) {
      notice(tr("Not changed: {why}", { why: e.message }), { err: true });
    }
    loadArm();
  }
  // Alerts waiting for the NVR, with a button to clear them (such as test alerts it missed); the hub logs the clearing.
  function waitingCell(n) {
    const clear = el("button", {
      className: "del",
      textContent: tr("Clear"),
      onclick: async () => {
        if (
          !(await ask(
            tr(
              "Clear them only if they were tests: the NVR will not record them. The hub logs that they were cleared.",
            ),
            {
              title: trCount(n, "Clear the alert waiting for the NVR?", "Clear the {n} alerts waiting for the NVR?"),
              ok: tr("Clear"),
            },
          ))
        )
          return;
        try {
          const r = await call("POST", "/api/waiting/clear", "x=1");
          notice(trCount(r.cleared, "Cleared {n} waiting alert", "Cleared {n} waiting alerts"));
        } catch (e) {
          notice(tr("Not cleared: {why}", { why: e.message }), { err: true });
        }
        loadOverview(true);
      },
    });
    return el(
      "span",
      null,
      trCount(n, "{n} alert, played once it listens", "{n} alerts, played once it listens") + " ",
      clear,
    );
  }
  $("armAway").onclick = () => setMode("away");
  $("armHome").onclick = () => setMode("home");
  $("disarmBtn").onclick = async () => {
    const minutes = $("armFor").value,
      how = DISARM_TIMES.find(([m]) => m == minutes)[1],
      when = minutes == 0 ? how : tr("for {time}", { time: how });
    if (
      await ask(tr("Alerts will be logged but not sent to the NVR, so nothing is recorded."), {
        title: tr("Disarm the hub {when}?", { when }),
        ok: tr("Disarm"),
      })
    )
      setMode("disarmed", minutes, tr("Disarmed {when}", { when }));
  };
  $("rearmDefault").onchange = async () => {
    try {
      await call("POST", "/api/arm/rearm", "minutes=" + $("rearmDefault").value);
      notice(tr("Saved"));
    } catch (e) {
      notice(tr("Not saved: {why}", { why: e.message }), { err: true });
    }
    loadArm();
  };
  (window.viewHooks = window.viewHooks || []).push((view) => {
    if (view == "overview") {
      loadOverview(true);
      repeat(loadOverview, 3000);
    }
  });
  Object.assign(window.hub, { loadOverview });
})();
