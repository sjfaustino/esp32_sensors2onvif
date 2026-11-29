// How the hub confirms a node's report: camConfirmRules, driven with each kind of report. A confirmation a node cannot
// open or hear leaves it resending every report, so each case is checked for the form and the mode it gives.
#include "tests.h"
#include "cam_confirm_rules.h"

namespace {

// What forNode() gives a node from v0.6.0 on, asked for a test of its own.
CamForNode newer() {
  CamForNode e;
  e.more = true;
  e.testAlert = true;
  return e;
}

CamConfirmFacts paired(bool present = true) {
  CamConfirmFacts f;
  f.paired = true;
  f.present = present;
  return f;
}

}  // namespace

static void a_first_report_keeps_the_longer_form_and_the_test() {
  CamForNode e = newer();
  CamConfirmHow how = camConfirmRules(paired(), e);
  TEST_ASSERT_TRUE(e.more);
  TEST_ASSERT_TRUE(e.testAlert);
  TEST_ASSERT_FALSE(e.prove);
  TEST_ASSERT_FALSE(how.usualMode);
}

static void a_report_without_the_hubs_number_is_asked_to_prove_itself() {
  CamForNode e;
  camConfirmRules(paired(false), e);
  TEST_ASSERT_TRUE(e.prove);
  CamConfirmFacts shared;  // on the shared key: it has no number to show
  CamForNode s;
  camConfirmRules(shared, s);
  TEST_ASSERT_FALSE(s.prove);
}

// A node back on firmware from before 0.6.0 cannot open the longer form: a resend gets the shorter, which every node opens.
static void a_resend_is_confirmed_in_the_shorter_form() {
  CamConfirmFacts f = paired();
  f.resend = true;
  f.resends = 1;
  CamForNode e = newer();
  camConfirmRules(f, e);
  TEST_ASSERT_FALSE(e.more);
  TEST_ASSERT_FALSE(e.testAlert);  // it needs the second byte of flags, which the shorter form has not
}

// Nor can it hear Long Range: a resend to a node answered in it goes in turn in the usual mode and in it, the usual first.
static void resends_to_a_long_range_node_go_in_turn_in_each_mode() {
  CamConfirmFacts f = paired();
  f.inLongRange = true;
  CamForNode e;
  TEST_ASSERT_FALSE(camConfirmRules(f, e).usualMode);  // the report itself: in Long Range, as the node said
  f.resend = true;
  const bool expected[] = {true, false, true, false};
  for (int i = 0; i < 4; i++) {
    f.resends = (uint8_t)(i + 1);
    TEST_ASSERT_EQUAL(expected[i], camConfirmRules(f, e).usualMode);
  }
  f.inLongRange = false;  // a node in the usual mode is always answered in it
  f.resends = 2;
  TEST_ASSERT_FALSE(camConfirmRules(f, e).usualMode);
}

// The node's test rides only on the confirmation of a report that is not an alert, so the only alert that can carry its
// number after it is the test.
static void a_test_from_the_node_rides_only_on_a_quiet_report() {
  CamConfirmFacts f = paired();
  f.active = true;
  CamForNode alert = newer();
  camConfirmRules(f, alert);
  TEST_ASSERT_FALSE(alert.testAlert);
  TEST_ASSERT_TRUE(alert.more);
  f.active = false;
  CamForNode quiet = newer();
  camConfirmRules(f, quiet);
  TEST_ASSERT_TRUE(quiet.testAlert);
}

void runConfirmTests() {
  RUN_TEST(a_first_report_keeps_the_longer_form_and_the_test);
  RUN_TEST(a_report_without_the_hubs_number_is_asked_to_prove_itself);
  RUN_TEST(a_resend_is_confirmed_in_the_shorter_form);
  RUN_TEST(resends_to_a_long_range_node_go_in_turn_in_each_mode);
  RUN_TEST(a_test_from_the_node_rides_only_on_a_quiet_report);
}
