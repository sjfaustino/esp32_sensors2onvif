#include "cam_confirm_rules.h"

CamConfirmHow camConfirmRules(const CamConfirmFacts& f, S2oForNode& extra) {
  CamConfirmHow how;
  // A paired node's report without the hub's number may be played back: it is asked to prove it is there.
  extra.prove = f.paired && !f.present;
  if (f.resend) {
    // The last confirmation did not get through, perhaps too long for a node whose update was undone: send the shorter
    // form, which every node takes.
    extra.more = false;
    extra.testAlert = false;
    // Likewise Long Range: resends alternate the usual mode and Long Range, so either node hears every other one.
    how.usualMode = f.inLongRange && (f.resends & 1);
  }
  // Asked only on a non-alert's confirmation, so the next alert carrying its number is the test.
  extra.testAlert = extra.testAlert && !f.active;
  return how;
}
