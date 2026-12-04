// The Timeline page's activations: each time a sensor fired over a span, when it happened by the sensor's own account,
// and what its radar saw, read from the history a few records a pass so the loop is never held long. One span at a
// time: asking for another starts over.
#pragma once
#include <stdint.h>
#include <time.h>
#include <string>
#include <vector>
#include "cam_events.h"

// Whether an event is a sensor firing: an alert, live or past, or one only logged (in quiet hours, disarmed or armed
// home). Not a test alert, nor a "not delivered" entry, which repeats an alert already counted.
bool camTimelineActivation(const CamEvent& e);

class CamTimeline {
 public:
  static const size_t MOST = 500;             // activations; past this the oldest are left out, and "cut" says so
  static const time_t SPAN_MOST = 7 * 86400;  // the longest span asked for
  static const size_t RECORDS_A_PASS = 32;

  // Starts reading those that happened from from to to (the hub's clock), unless that span is read or being read.
  void ask(const CamEventLog& log, time_t from, time_t to);
  void step(const CamEventLog& log);  // each pass
  bool reading() const { return reading_; }
  bool holds(time_t from, time_t to) const { return asked_ && from == from_ && to == to_; }
  // A sensor as it is now: whether it is silent, and how long without a report makes it so.
  struct Sensor {
    std::string key;  // AA-BB-CC-DD-EE-FF/1
    bool silentNow = false;
    uint32_t silentS = 0;
  };
  // {"from","to","reading","complete","cut","steps":[...],"silent":[...]}: the steps oldest first, by when each
  // happened; and when each sensor was silent over the span, each period's "from" null when it began before what was
  // read, and "to" null while it lasts.
  std::string json(const std::vector<Sensor>& sensors) const;
  static const size_t QUIET_MOST = 1000;  // the "went silent", "heard again" and hub start events kept for that

 private:
  struct Step {
    time_t at;
    bool about;  // the sensor did not say how long ago, so it is when the hub heard it
    CamEvent e;
  };
  struct Quiet {  // a sensor going silent or heard again, or the hub starting, by when the hub logged it
    std::string sensor;
    time_t at;
    uint8_t kind;
  };
  CamHistoryScan scan_;
  time_t from_ = 0, to_ = 0;
  bool asked_ = false, reading_ = false, cut_ = false, complete_ = false;
  std::vector<Step> steps_;
  std::vector<Quiet> quiet_;
};
