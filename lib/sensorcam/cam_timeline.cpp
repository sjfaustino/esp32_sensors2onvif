#include "cam_timeline.h"
#include <string.h>
#include <algorithm>
#include <new>
#include "cam_json.h"
#include "cam_soap.h"

bool camTimelineActivation(const CamEvent& e) {
  if (strcmp(e.sensor, "hub") == 0) return false;
  return (e.kind == CAM_EVENT_REPORT && e.active) || e.kind == CAM_EVENT_QUIET_ALERT || e.kind == CAM_EVENT_DISARMED_ALERT ||
         e.kind == CAM_EVENT_HOME_ALERT;
}

void CamTimeline::ask(const CamEventLog& log, time_t from, time_t to) {
  if (holds(from, to)) return;
  asked_ = true;
  reading_ = true;
  cut_ = complete_ = false;
  from_ = from;
  to_ = to;
  std::vector<Step>().swap(steps_);
  std::vector<Quiet>().swap(quiet_);
  // Each event is written when the hub hears it, after it happened: one that happened since from was heard since then.
  log.scanBegin(scan_, from, (size_t)-1);
}

void CamTimeline::step(const CamEventLog& log) {
  if (!reading_) return;
  try {
    bool over = log.scanStep(scan_, RECORDS_A_PASS, [&](const CamEvent& e) {
      bool quiet = e.kind == CAM_EVENT_SILENT || e.kind == CAM_EVENT_HEARD_AGAIN || e.kind == CAM_EVENT_HUB_STARTED;
      if (quiet && quiet_.size() < QUIET_MOST) quiet_.push_back({e.sensor, e.received, e.kind});
      if (cut_ || !camTimelineActivation(e)) return;
      bool about = e.age == S2O_AGE_UNKNOWN;
      time_t at = about ? e.received : e.received - (time_t)e.age;
      if (at < from_ || at > to_) return;
      if (steps_.size() >= MOST) {  // newest first: what is left out is the oldest
        cut_ = true;
        return;
      }
      steps_.push_back({at, about, e});
    });
    if (!over && !cut_) return;
  } catch (const std::bad_alloc&) {  // what was read stays, marked as cut short
    cut_ = true;
  }
  complete_ = scan_.complete && !cut_;
  reading_ = false;
  scan_.part = 3;
  std::stable_sort(steps_.begin(), steps_.end(), [](const Step& a, const Step& b) { return a.at < b.at; });
}

// When a sensor was silent: from "went silent" (its silent time after it was last heard) to "heard again". A hub start
// ends one, as the hub forgets it: if the sensor is still not heard, it goes silent again after its silent time from the
// start, which then begins the next. Before the first event read, it was silent if that event is "heard again", or, with
// none, if it is silent now. Each period is [begin, end], 0 for before what was read, or for still.
static std::vector<std::pair<time_t, time_t>> silences(const CamTimeline::Sensor& s, std::vector<std::pair<time_t, uint8_t>> events) {
  std::sort(events.begin(), events.end());
  std::vector<std::pair<time_t, time_t>> out;
  bool open = false;
  time_t began = 0;
  bool any = false;
  for (const auto& e : events)  // as it was before the first of its own events
    if (e.second != CAM_EVENT_HUB_STARTED) {
      open = e.second == CAM_EVENT_HEARD_AGAIN;
      any = true;
      break;
    }
  if (!any) {  // nothing of its own since the span began: as it is now, all through, whatever restarts came between
    if (s.silentNow) out.push_back({0, 0});
    return out;
  }
  for (const auto& e : events) {
    if (e.second == CAM_EVENT_SILENT && !open) {
      open = true;
      began = e.first - (time_t)s.silentS;
    } else if (e.second != CAM_EVENT_SILENT && open) {
      out.push_back({began, e.first});
      open = false;
    }
  }
  if (open) out.push_back({began, 0});
  return out;
}

std::string CamTimeline::json(const std::vector<Sensor>& sensors) const {
  std::string out;
  CamJson j(out);
  j.object().str("from", iso(from_)).str("to", iso(to_)).flag("reading", reading_).flag("complete", complete_).flag("cut", cut_);
  j.array("steps");
  if (!reading_)
    for (const Step& s : steps_) {
      const CamEvent& e = s.e;
      j.object().str("at", iso(s.at)).flag("about", s.about).str("sensor", e.sensor).str("name", e.text);
      j.str("event", camEventName(e.kind, e.active, e.delayed)).num("kind", e.kind).flag("delayed", e.delayed).array("targets");
      for (int i = 0; i < e.targetCount; i++)
        j.object()
            .num("distance_cm", e.targets[i].distanceCm != S2O_DISTANCE_UNKNOWN, e.targets[i].distanceCm)
            .num("direction", e.targets[i].direction)
            .end();
      j.end().end();
    }
  j.end().array("silent");
  if (!reading_)
    for (const Sensor& s : sensors) {
      std::vector<std::pair<time_t, uint8_t>> events;
      for (const Quiet& q : quiet_)
        if (q.sensor == s.key || q.kind == CAM_EVENT_HUB_STARTED) events.push_back({q.at, q.kind});
      for (const auto& p : silences(s, events)) {
        if ((p.second && p.second < from_) || p.first > to_) continue;  // not in the span
        j.object().str("sensor", s.key).str("from", p.first != 0, iso(p.first)).str("to", p.second != 0, iso(p.second)).end();
      }
    }
  j.end().end().finish();
  return out;
}
