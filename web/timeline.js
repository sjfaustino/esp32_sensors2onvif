// The Timeline: the sensors that fired, in order, on the floor plan, so the path someone took can be followed; and for
// each step what the NVR has then: its camera's recording, whether that camera saw motion too, and whether the NVR had
// the hub's alert. Activations closer together than GAP make one incident.
(() => {
  const { headRow, sensorLink, empty } = window.hub;
  const GAP = 5 * 60, // seconds of quiet that end an incident
    NEAR = 30, // seconds either side of a step in which motion the NVR noted counts as seen with it
    NVR_SPAN_MOST = 6 * 3600; // the longest the hub asks the NVR about
  const DIRECTIONS = ["", tr("approaching"), tr("moving away"), tr("left to right"), tr("right to left")];
  const secs = (iso) => Date.parse(iso) / 1000;
  const keyOf = (n) => n.node + "/" + n.input;
  let all = [], // the activations read, oldest first
    silent = [], // when each sensor was silent: {sensor, from, to}, from or to null for before what was read or still
    incidents = [], // each a list of activations
    chosen = -1,
    at = 0, // the step shown, in the incident chosen
    sensors = [], // {node, input, name, camera}, as the plan draws them
    cameras = [],
    hubChannel = 0,
    nvr = null, // what the NVR has for the incident shown, once read
    nvrAsking = null, // the asking, for the report to wait for
    nvrNote = "", // or why not yet
    wanted = 0, // a time from the address (#timeline:<seconds>), whose incident is shown first
    reading = 0, // which read is the latest, so an earlier one that ends later is dropped
    playing = 0;
  const msg = (text, err) => showMsg($("tlMsg"), text, err);
  const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

  async function load() {
    const mine = ++reading;
    stop();
    const now = Math.floor(Date.now() / 1000);
    let to = now + 60,
      from = to - +$("tlDays").value * 86400;
    if (wanted) {
      from = wanted - 43200;
      to = Math.min(wanted + 43200, to);
    }
    msg(tr("Reading the history…"));
    try {
      const [tree, cams] = await Promise.all([call("GET", "/api/tree"), call("GET", "/api/cameras").catch(() => null)]);
      sensors = tree.nodes.flatMap((n) =>
        n.sensors.map((s) => ({ node: n.mac, input: s.input, name: s.name, camera: s.camera })),
      );
      cameras = cams ? cams.cameras : [];
      hubChannel = cams ? cams.hubChannel : 0;
      let t = null;
      for (let i = 0; i < 300; i++) {
        t = await call("GET", "/api/timeline?from=" + from + "&to=" + to);
        if (mine != reading) return;
        if (!t.reading) break;
        await sleep(300);
      }
      if (t.reading) throw new Error(tr("The hub took too long to read its history. Try again."));
      all = t.steps;
      silent = t.silent;
      msg(t.cut ? tr("More than 500 activations in that time: the oldest are left out.") : "");
      group();
    } catch (e) {
      if (mine == reading) msg(e.message, true);
    }
  }

  // Into incidents, each begun after GAP of quiet; the one with the wanted time chosen, else the newest.
  function group() {
    const armed = $("tlArmed").checked;
    incidents = [];
    for (const s of all) {
      if (armed && s.kind != 0 && s.kind != 3) continue; // an alert, or one in quiet hours while armed
      const last = incidents[incidents.length - 1];
      if (last && secs(s.at) - secs(last[last.length - 1].at) <= GAP) last.push(s);
      else incidents.push([s]);
    }
    chosen = incidents.length - 1;
    const found = wanted
      ? incidents.findIndex((i) => secs(i[0].at) - 60 <= wanted && wanted <= secs(i[i.length - 1].at) + 60)
      : -1;
    if (found >= 0) chosen = found;
    choose(chosen);
  }

  function choose(i) {
    stop();
    chosen = i;
    at = Math.max((incidents[i] || []).length - 1, 0); // the whole path at first; Play then goes through it from the start
    nvr = null;
    nvrNote = "";
    show();
    nvrAsking = askNvr();
  }

  const when = (iso) => new Date(iso).toLocaleString();
  const clock = (iso) => new Date(iso).toLocaleTimeString();
  function gap(s) {
    s = Math.round(s);
    return s < 60
      ? tr("{n} s", { n: s })
      : s < 3600
        ? tr("{n} min", { n: Math.round(s / 60) })
        : tr("{n} h", { n: Math.round(s / 3600) });
  }
  const nameOf = (key, fallback) => {
    const n = sensors.find((x) => keyOf(x) == key);
    return (n && n.name) || fallback || key;
  };

  function show() {
    const inc = incidents[chosen] || [];
    $("tlIncident").replaceChildren(
      ...incidents.map((i, n) =>
        el("option", {
          value: n,
          textContent:
            when(i[0].at) +
            (i.length > 1 ? " – " + clock(i[i.length - 1].at) : "") +
            ", " +
            trCount(i.length, "{n} activation", "{n} activations") +
            ", " +
            trCount(new Set(i.map((s) => s.sensor)).size, "{n} sensor", "{n} sensors"),
        }),
      ),
    );
    $("tlIncident").value = chosen;
    $("tlIncident").disabled = !incidents.length;
    $("tlReport").disabled = !inc.length;
    $("tlOlder").disabled = chosen <= 0;
    $("tlNewer").disabled = chosen >= incidents.length - 1;
    $("tlPlayer").hidden = inc.length < 2;
    $("tlStep").max = Math.max(inc.length - 1, 0);
    if (incidents.length) $("tlNone").replaceChildren();
    else
      empty(
        $("tlNone"),
        tr("No activations in that time"),
        all.length
          ? tr("None while armed. Untick Only while armed to see them all.")
          : tr("When a sensor fires, its place in the path shows here. A walk test makes one to try it with."),
        el("a", { className: "btn", href: "#walk", textContent: tr("Walk test") }),
      );
    drawStep();
  }

  async function drawStep() {
    const inc = incidents[chosen] || [];
    const upTo = inc.slice(0, at + 1),
      now = inc[at],
      numbers = new Map(),
      quiet = silentThen(inc);
    upTo.forEach((s, i) => numbers.set(s.sensor, (numbers.get(s.sensor) || []).concat(i + 1)));
    $("tlStep").value = at;
    $("tlAt").textContent = now ? at + 1 + " / " + inc.length + ", " + clock(now.at) : "";
    await plan.draw(
      $("tlPlan"),
      sensors,
      (n) => {
        const k = keyOf(n);
        return now && k == now.sensor
          ? "alert"
          : numbers.has(k)
            ? "fired"
            : inc.some((s) => s.sensor == k)
              ? "waiting"
              : quiet.has(k)
                ? "idleSilent"
                : "idle"; // it did not fire: a small dot, so the path stands out
      },
      null,
      (n) => (numbers.has(keyOf(n)) ? numbers.get(keyOf(n)).join(" ") : quiet.has(keyOf(n)) ? tr("silent then") : ""),
      // crowded: a sensor of the incident shows only its steps' numbers, its name in its title
      (n) => (numbers.has(keyOf(n)) ? numbers.get(keyOf(n)).join(" ") : null),
    );
    await path(upTo);
    const off = [...new Set(inc.map((s) => s.sensor))].filter((k) => !plan.placeOf(k));
    $("tlOff").textContent = off.length
      ? tr("Not on the floor plan: {sensors}", {
          sensors: off.map((k) => nameOf(k, inc.find((s) => s.sensor == k).name)).join(", "),
        })
      : "";
    // Those that could not have seen anything: worth knowing first, after a break-in.
    const named = sensors.filter((n) => quiet.has(keyOf(n))).map((n) => n.name || keyOf(n));
    $("tlSilent").textContent = named.length
      ? tr("Silent during this incident, so they could not have seen anything: {sensors}", {
          sensors: named.join(", "),
        })
      : "";
    list(inc);
  }

  // The sensors silent at some time during the incident; not one that fired in it, which was plainly working.
  function silentThen(inc) {
    const out = new Set();
    if (!inc.length) return out;
    const start = secs(inc[0].at),
      end = secs(inc[inc.length - 1].at),
      fired = new Set(inc.map((s) => s.sensor));
    for (const p of silent)
      if (!fired.has(p.sensor) && (p.from == null || secs(p.from) <= end) && (p.to == null || secs(p.to) >= start))
        out.add(p.sensor);
    return out;
  }

  // Arrows from each sensor to the next that fired, the latest strongest, over the plan's picture in its own pixels,
  // so they keep their shape at any size.
  async function path(steps) {
    const wrap = $("tlPlan").querySelector(".plan");
    if (!wrap) return;
    wrap.querySelectorAll(".planPath").forEach((s) => s.remove());
    const img = wrap.querySelector("img");
    if (!img.complete) await img.decode().catch(() => {});
    const W = img.naturalWidth,
      H = img.naturalHeight;
    if (!W || !H) return;
    const points = [];
    for (const s of steps) {
      const p = plan.placeOf(s.sensor);
      if (!p) continue;
      const last = points[points.length - 1];
      if (!last || last.sensor != s.sensor)
        points.push({ sensor: s.sensor, x: (p[0] / 1000) * W, y: (p[1] / 1000) * H });
    }
    const ns = "http://www.w3.org/2000/svg",
      svg = document.createElementNS(ns, "svg"),
      add = (tag, attrs, to) => {
        const e = document.createElementNS(ns, tag);
        for (const k in attrs) e.setAttribute(k, attrs[k]);
        (to || svg).append(e);
        return e;
      };
    svg.setAttribute("class", "planPath");
    svg.setAttribute("viewBox", "0 0 " + W + " " + H);
    svg.setAttribute("aria-hidden", "true");
    const marker = add(
      "marker",
      {
        id: "tlArrow",
        viewBox: "0 0 10 10",
        refX: 9,
        refY: 5,
        markerWidth: 6,
        markerHeight: 6,
        orient: "auto-start-reverse",
      },
      add("defs", {}),
    );
    add("path", { d: "M0,0 L10,5 L0,10 z" }, marker);
    const scale = W / (img.clientWidth || W),
      clear = 18 * scale; // so an arrow stops short of the spot's label
    for (let i = 1; i < points.length; i++) {
      const a = points[i - 1],
        b = points[i],
        len = Math.hypot(b.x - a.x, b.y - a.y);
      if (len < 2 * clear) continue;
      const ux = (b.x - a.x) / len,
        uy = (b.y - a.y) / len,
        side = 5 * scale; // each a little to its right, so there and back again are two arrows, not one line
      const ends = {
          x1: a.x + ux * clear - uy * side,
          y1: a.y + uy * clear + ux * side,
          x2: b.x - ux * clear - uy * side,
          y2: b.y - uy * clear + ux * side,
        },
        arrow = add("g", { opacity: i == points.length - 1 ? 1 : 0.55 });
      // A light edge under each, so it shows on a busy picture such as a photo from above, as on a plain drawing.
      add("line", { ...ends, class: "halo", "stroke-width": 8 * scale }, arrow);
      add("line", { ...ends, "stroke-width": 4 * scale, "marker-end": "url(#tlArrow)" }, arrow);
    }
    wrap.insertBefore(svg, img.nextSibling); // under the spots, so their labels stay readable
  }

  function list(inc) {
    $("tlList").replaceChildren(
      ...(inc.length ? [headRow(["", tr("Time"), tr("Sensor"), tr("Event"), tr("Details"), "NVR"])] : []),
      ...inc.map((s, i) => {
        const named = hubText(s.event),
          radar = s.targets
            .map((t) =>
              [t.distance_cm == null ? "" : (t.distance_cm / 100).toFixed(2) + " m", DIRECTIONS[t.direction] || ""]
                .filter(Boolean)
                .join(" "),
            )
            .filter(Boolean)
            .join(", ");
        const row = el(
          "tr",
          { className: i == at ? "now" : i > at ? "later" : "" },
          el("td", { textContent: i + 1 }),
          el("td", {
            textContent:
              (s.about ? tr("about {time}", { time: clock(s.at) }) : clock(s.at)) +
              (i ? " (+" + gap(secs(s.at) - secs(inc[i - 1].at)) + ")" : ""),
          }),
          el("td", null, sensorLink(s.sensor, nameOf(s.sensor, s.name))),
          el("td", { textContent: named.charAt(0).toUpperCase() + named.slice(1) }),
          el("td", { textContent: radar }),
          el("td", { textContent: nvrText(s) }),
        );
        row.onclick = (e) => {
          if (e.target.closest("a")) return;
          stop();
          at = i;
          drawStep();
        };
        return row;
      }),
    );
  }

  // ---- what the NVR has then ----

  const cameraOf = (key) => {
    const n = sensors.find((x) => keyOf(x) == key);
    return n && n.camera ? cameras.find((c) => c.name == n.camera) : null;
  };

  async function askNvr() {
    const inc = incidents[chosen];
    if (!inc || (!hubChannel && !inc.some((s) => cameraOf(s.sensor)))) return;
    const from = Math.floor(secs(inc[0].at)) - 30,
      to = Math.ceil(secs(inc[inc.length - 1].at)) + 30;
    if (to - from > NVR_SPAN_MOST) {
      nvrNote = tr("Longer than 6 hours: the NVR is not asked");
      return list(inc);
    }
    const channels = [
        ...new Set(
          inc
            .map((s) => cameraOf(s.sensor))
            .filter(Boolean)
            .map((c) => c.channel),
        ),
      ].join(","),
      mine = reading,
      asked = chosen;
    nvrNote = tr("Asking the NVR…");
    list(inc);
    try {
      for (let i = 0; ; i++) {
        try {
          await call("POST", "/api/timeline/nvr", "from=" + from + "&to=" + to + "&channels=" + channels);
          break;
        } catch (e) {
          if (i >= 10 || !/busy/.test(e.message)) throw e;
          await sleep(1000); // a photo or a test under way
        }
      }
      let k = null;
      for (let i = 0; i < 120; i++) {
        await sleep(500);
        if (mine != reading || asked != chosen) return;
        k = await call("GET", "/api/timeline/nvr");
        if (k.state != "looking") break;
      }
      if (k.state != "found") throw new Error(hubText(k.state));
      nvr = k;
      nvrNote = "";
      if (Math.abs(k.clockOffset) > 60)
        msg(
          tr("The NVR's clock is {n} s off the hub's: its times are matched to the hub's here.", { n: -k.clockOffset }),
        );
    } catch (e) {
      if (mine != reading || asked != chosen) return;
      nvrNote = tr("The NVR could not be asked: {why}", { why: e.message });
    }
    list(incidents[chosen] || []);
  }

  // Whether the NVR noted motion on the channel within NEAR of t: a start or a stop near it, or one going on through it.
  function motionNear(channel, t) {
    let since = null;
    for (const m of nvr.motion) {
      if (m.channel != channel) continue;
      const a = secs(m.at);
      if (Math.abs(a - t) <= NEAR) return true;
      if (m.start) since = a;
      else if (since != null && since <= t && a >= t) return true;
      else since = null;
    }
    return since != null && since <= t;
  }

  function nvrText(s) {
    if (!nvr) return nvrNote;
    const t = secs(s.at),
      out = [],
      cam = cameraOf(s.sensor);
    if (cam) {
      const rec = nvr.recordings.find((r) => r.channel == cam.channel && secs(r.begin) <= t && t <= secs(r.end));
      out.push(
        rec
          ? tr("{camera} recorded it, {from} to {to}", { camera: cam.name, from: clock(rec.begin), to: clock(rec.end) })
          : tr("{camera} has no recording then", { camera: cam.name }),
      );
      if (motionNear(cam.channel, t)) out.push(tr("its camera saw motion too"));
    }
    // The NVR is told at once of a live alert; a held one is never sent, and a past one when it is played later.
    if (hubChannel && s.kind == 0 && !s.delayed)
      out.push(motionNear(hubChannel, t) ? tr("the NVR had the alert") : tr("no alert in the NVR's log then"));
    return out.join("; ");
  }

  // ---- the report ----

  // A page of its own, saved as a file, for the police or an insurer: the plan with the whole path, each step with
  // what the NVR has then, the sensors that were silent, and what to export from the NVR. Nothing in it needs the hub.
  const REPORT_STYLE =
    "body{font:14px system-ui,sans-serif;color:#1b1f23;background:#fff;margin:24px;max-width:960px}" +
    "h1{font-size:22px;margin:0 0 4px}h2{font-size:16px;margin:20px 0 6px}p{margin:4px 0}.muted{color:#5b6670}" +
    ".plan{position:relative;max-width:100%;margin:8px 0}.plan img{display:block;width:100%;border:1px solid #c9d1d9}" +
    ".spot{position:absolute;transform:translate(-50%,-50%);padding:2px 6px;border-radius:10px;font-size:12px;" +
    "white-space:nowrap;color:#fff;text-decoration:none;background:#1e6b34;box-shadow:0 0 0 2px #fff}" +
    ".spot.alert,.spot.fired{background:#1f5fbf}.spot.idle,.spot.idleSilent{width:10px;height:10px;padding:0;" +
    "border-radius:50%;background:#8a939c}.spot.idleSilent{box-shadow:0 0 0 2px #fff,0 0 0 5px #e0a100}" +
    ".planPath{position:absolute;inset:0;width:100%;height:100%}.planPath line{stroke:#1f5fbf;stroke-linecap:round}" +
    ".planPath line.halo{stroke:#fff}.planPath marker path{fill:#1f5fbf;stroke:#fff;stroke-width:1.5;paint-order:stroke}" +
    ".planPath g{opacity:1}table{border-collapse:collapse;width:100%}th,td{text-align:left;vertical-align:top;" +
    "padding:4px 8px 4px 0;border-top:1px solid #d0d7de}.silent{color:#8a5a00}@media print{body{margin:0}}"; // not words
  const dataUrl = async (src) => {
    const blob = await (await fetch(src)).blob();
    return new Promise((done) => {
      const r = new FileReader();
      r.onload = () => done(r.result);
      r.onerror = () => done("");
      r.readAsDataURL(blob);
    });
  };
  async function report() {
    const inc = incidents[chosen];
    if (!inc || !inc.length) return;
    const button = $("tlReport");
    button.disabled = true;
    try {
      stop();
      at = inc.length - 1; // the whole path
      await drawStep();
      if (nvrAsking) await nvrAsking; // what the NVR has, when it is being asked
      if (incidents[chosen] != inc) return;
      const info = await call("GET", "/api/info").catch(() => ({})),
        full = (iso) => new Date(iso).toLocaleString(),
        first = inc[0].at,
        last = inc[inc.length - 1].at,
        named = new Set(inc.map((s) => s.sensor));
      const body = el(
        "div",
        null,
        el("h1", { textContent: tr("Incident report") }),
        el("p", {
          textContent:
            tr("{from} to {to}", { from: full(first), to: clock(last) }) +
            ", " +
            trCount(inc.length, "{n} activation", "{n} activations") +
            ", " +
            trCount(named.size, "{n} sensor", "{n} sensors"),
        }),
        el("p", {
          className: "muted",
          textContent: tr("Hub {name}, firmware {version}", {
            name: info.name || "",
            version: versionText(info.version),
          }),
        }),
      );
      const wrap = $("tlPlan").querySelector(".plan");
      if (wrap) {
        const copy = wrap.cloneNode(true),
          img = copy.querySelector("img");
        img.src = await dataUrl(wrap.querySelector("img").src);
        img.removeAttribute("style");
        copy.style.width = wrap.clientWidth + "px"; // as on the page, so the labels sit as they do there
        copy.querySelectorAll(".spot").forEach((a) => a.removeAttribute("href"));
        body.append(
          el("h2", { textContent: tr("The path") }),
          el("p", {
            className: "muted",
            textContent: tr(
              "Each sensor's numbers are the order it fired in; the arrows go from each to the next. A small dot did not fire; ringed, it was silent then.",
            ),
          }),
          copy,
        );
      }
      for (const id of ["tlOff", "tlSilent"])
        if ($(id).textContent)
          body.append(el("p", { className: id == "tlSilent" ? "silent" : "", textContent: $(id).textContent }));
      const rows = inc.map((s, i) =>
        el(
          "tr",
          null,
          el("td", { textContent: i + 1 }),
          el("td", { textContent: s.about ? tr("about {time}", { time: full(s.at) }) : full(s.at) }),
          el("td", {
            textContent: nameOf(s.sensor, s.name) + (nameOf(s.sensor, s.name) != s.sensor ? " (" + s.sensor + ")" : ""),
          }),
          el("td", { textContent: hubText(s.event) }),
          el("td", { textContent: nvrText(s) }),
        ),
      );
      body.append(
        el("h2", { textContent: tr("Each step") }),
        el(
          "table",
          null,
          el(
            "tr",
            null,
            ...["", tr("Time"), tr("Sensor"), tr("Event"), "NVR"].map((h) => el("th", { textContent: h })),
          ),
          ...rows,
        ),
      );
      // What to export from the NVR before it records over it.
      const keep = [];
      if (nvr)
        for (const c of new Set(inc.map((s) => cameraOf(s.sensor)).filter(Boolean)))
          for (const r of nvr.recordings)
            if (r.channel == c.channel && secs(r.end) >= secs(first) - 30 && secs(r.begin) <= secs(last) + 30)
              keep.push(
                tr("{camera}, channel {channel}: {from} to {to}", {
                  camera: c.name,
                  channel: c.channel,
                  from: full(r.begin),
                  to: clock(r.end),
                }),
              );
      if (keep.length)
        body.append(
          el("h2", { textContent: tr("Video to keep") }),
          el("p", { textContent: tr("Export these from the NVR before it records over them:") }),
          el("ul", null, ...keep.map((k) => el("li", { textContent: k }))),
        );
      body.append(
        el("p", {
          className: "muted",
          textContent: tr("Made {time}. Times are in the time zone {zone}.", {
            time: new Date().toLocaleString(),
            zone: Intl.DateTimeFormat().resolvedOptions().timeZone,
          }),
        }),
      );
      const page =
        '<!doctype html><html lang="' +
        document.documentElement.lang +
        '"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>' +
        el("i", { textContent: tr("Incident report") + ", " + full(first) }).innerHTML +
        "</title><style>" +
        REPORT_STYLE +
        "<" +
        "/style></head><body>" +
        body.innerHTML +
        "</body></html>";
      const d = new Date(first),
        two = (n) => String(n).padStart(2, "0"),
        a = el("a", {
          href: URL.createObjectURL(new Blob([page], { type: "text/html" })),
          download:
            "incident-" +
            d.getFullYear() +
            "-" +
            two(d.getMonth() + 1) +
            "-" +
            two(d.getDate()) +
            "-" +
            two(d.getHours()) +
            two(d.getMinutes()) +
            ".html", // not words
        });
      document.body.append(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(a.href), 60000);
      msg(tr("Saved the report. Open it in a browser to read or print it."));
    } catch (e) {
      msg(e.message, true);
    } finally {
      button.disabled = !(incidents[chosen] || []).length;
    }
  }
  $("tlReport").onclick = report;

  // ---- playing it ----

  function stop() {
    clearInterval(playing);
    playing = 0;
    $("tlPlay").textContent = tr("Play");
  }
  $("tlPlay").onclick = () => {
    const inc = incidents[chosen] || [];
    if (playing) return stop();
    if (at >= inc.length - 1) at = 0;
    else at++;
    drawStep();
    $("tlPlay").textContent = tr("Pause");
    playing = setInterval(() => {
      if (at >= inc.length - 1) return stop();
      at++;
      drawStep();
    }, 1200);
  };
  $("tlStep").oninput = () => {
    stop();
    at = +$("tlStep").value;
    drawStep();
  };
  $("tlIncident").onchange = () => choose(+$("tlIncident").value);
  $("tlOlder").onclick = () => chosen > 0 && choose(chosen - 1);
  $("tlNewer").onclick = () => chosen < incidents.length - 1 && choose(chosen + 1);
  $("tlArmed").onchange = () => {
    wanted = 0;
    group();
  };
  $("tlDays").onchange = () => {
    wanted = 0;
    load();
  };
  $("tlRefresh").onclick = load;

  (window.viewHooks = window.viewHooks || []).push((view, arg) => {
    if (view != "timeline") {
      if (playing) stop();
      return;
    }
    wanted = /^\d+$/.test(arg) ? +arg : 0;
    load();
  });
})();
