#include "cam_confirm_rules.h"

CamConfirmHow camConfirmRules(const CamConfirmFacts& f, CamForNode& extra) {
  CamConfirmHow how;
  // A paired node's report without the hub's number may be a recording, played back to keep a stolen node looking alive:
  // it is asked to prove it is there, with a new number.
  extra.prove = f.paired && !f.present;
  if (f.resend) {
    // The confirmation before did not get through. Lost, most likely; or the longer one, to a node back on firmware
    // from before the node's 0.6.0, as when its update was undone, which cannot open it, the hub still taking it for the
    // newer firmware its last info named. Every node opens the shorter, and its info once confirmed says what it takes.
    extra.more = false;
    extra.testAlert = false;
    // Likewise Long Range, which such firmware cannot hear: the resends are answered in turn in the usual mode and in
    // Long Range, the usual first, so either kind of node hears every other one.
    how.usualMode = f.inLongRange && (f.resends & 1);
  }
  // A test from the node rides only on the confirmation of a report that is not an alert, so the only alert that can
  // carry its number after it is the test.
  extra.testAlert = extra.testAlert && !f.active;
  return how;
}
