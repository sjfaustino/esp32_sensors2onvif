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
  // Each event is written when the hub hears it, after it happened: one that happened since from was heard since then.
  log.scanBegin(scan_, from, (size_t)-1);
}

void CamTimeline::step(const CamEventLog& log) {
  if (!reading_) return;
  try {
    bool over = log.scanStep(scan_, RECORDS_A_PASS, [&](const CamEvent& e) {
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

std::string CamTimeline::json() const {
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
  j.end().end().finish();
  return out;
}
