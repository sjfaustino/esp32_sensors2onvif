// How the hub confirms a node's report: what the confirmation asks of the node, in which form and in which mode. Kept
// apart from the alarm, which keeps the node's state, so the unit tests can drive every case, as a confirmation a node
// cannot open or hear leaves it resending every report for good, and its alerts lost.
#pragma once
#include <stdint.h>
#include "cam_sensors.h"

// What the alarm knows of the report and the node, for its confirmation.
struct CamConfirmFacts {
  bool paired = false;       // on a key of its own, so it can be asked to prove it is there
  bool present = false;      // the report carried the hub's number, so it is not a recording
  bool resend = false;       // the report came again: the confirmation before did not get through
  uint8_t resends = 0;       // of this report so far, the first being 1
  bool active = false;       // the report is an alert
  bool inLongRange = false;  // the node's last info said it sends in Long Range, so it is answered in it
};

// How it goes: in the usual mode even to a node answered in Long Range.
struct CamConfirmHow {
  bool usualMode = false;
};

// Puts right what forNode() gave for this report, as extra, and says how the confirmation goes.
CamConfirmHow camConfirmRules(const CamConfirmFacts& f, CamForNode& extra);
