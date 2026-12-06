// The sensor table, alerts and their holds, past events, delivery checks, and per-sensor and per-node settings.
#include "tests.h"
#include "cam_hook_queue.h"

static void hold_expires_and_retrigger_extends() {
  SensorBoard b(3, 1000);
  TEST_ASSERT_FALSE(b.anyActive());
  TEST_ASSERT_TRUE(b.trigger(2, 100));
  b.tick(900);
  TEST_ASSERT_TRUE(b.active(2));
  TEST_ASSERT_TRUE(b.trigger(2, 900));
  b.tick(1500);
  TEST_ASSERT_TRUE(b.active(2));
  b.tick(1900);
  TEST_ASSERT_FALSE(b.active(2));
}

static void hold_survives_millis_wrap() {
  SensorBoard b(1, 1000);
  b.trigger(1, 0xFFFFFF00u);
  b.tick(0x00000010u);
  TEST_ASSERT_TRUE(b.active(1));
  b.tick(0x00000400u);
  TEST_ASSERT_FALSE(b.active(1));
}

static void unknown_sensors_rejected() {
  SensorBoard b(3, 1000);
  TEST_ASSERT_FALSE(b.trigger(0, 0));
  TEST_ASSERT_FALSE(b.trigger(4, 0));
  TEST_ASSERT_FALSE(b.clear(4));
}

static void frame_cycles_between_active_sensors() {
  SensorBoard b(4, 100000);
  int id = 0;
  uint8_t direction = 0;
  bool delayed = false;
  TEST_ASSERT_FALSE(b.shown(0, id, direction, delayed));
  b.trigger(1, 0);
  b.trigger(3, 0);
  TEST_ASSERT_TRUE(b.shown(0, id, direction, delayed));
  TEST_ASSERT_EQUAL(1, id);
  TEST_ASSERT_TRUE(b.shown(2000, id, direction, delayed));
  TEST_ASSERT_EQUAL(3, id);
  TEST_ASSERT_TRUE(b.shown(4000, id, direction, delayed));
  TEST_ASSERT_EQUAL(1, id);
}

static void shown_sensor_carries_direction_and_delay() {
  SensorBoard b(2, 100000);
  b.trigger(2, 0, 3, true);
  int id = 0;
  uint8_t direction = 0;
  bool delayed = false;
  TEST_ASSERT_TRUE(b.shown(0, id, direction, delayed));
  TEST_ASSERT_EQUAL(2, id);
  TEST_ASSERT_EQUAL(3, direction);
  TEST_ASSERT_TRUE(delayed);
}

static void sensor_settings_round_trip_and_refuse_bad_values() {
  CamSensorSettings s;
  TEST_ASSERT_TRUE(camParseSensorSettings("hold=30\nquiet=1320-420\n", s));
  TEST_ASSERT_EQUAL(30, s.holdS);
  TEST_ASSERT_EQUAL(1320, s.quietFrom);
  TEST_ASSERT_EQUAL(420, s.quietTo);
  TEST_ASSERT_EQUAL_STRING("hold=30\nquiet=1320-420\n", camSensorSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseSensorSettings("", s));
  TEST_ASSERT_EQUAL(0, s.holdS);
  TEST_ASSERT_EQUAL(-1, s.quietFrom);
  TEST_ASSERT_EQUAL_STRING("", camSensorSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseSensorSettings("camera=Camera 3, gate = east\n", s));  // the first = divides
  TEST_ASSERT_EQUAL_STRING("Camera 3, gate = east", s.camera.c_str());
  TEST_ASSERT_EQUAL_STRING("camera=Camera 3, gate = east\n", camSensorSettingsText(s).c_str());
  TEST_ASSERT_FALSE(s.subStream);  // the main stream unless chosen
  TEST_ASSERT_TRUE(camParseSensorSettings("camera=Gate\nstream=sub\n", s));
  TEST_ASSERT_TRUE(s.subStream);
  TEST_ASSERT_EQUAL_STRING("camera=Gate\nstream=sub\n", camSensorSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseSensorSettings("stream=main\n", s));
  TEST_ASSERT_EQUAL_STRING("", camSensorSettingsText(s).c_str());
  const char* bad[] = {"hold=0\n",     "stream=third\n", "hold=3601\n",     "hold=-5\n",
                       "hold=1x\n",    "quiet=60-60\n",  "quiet=1440-10\n", "quiet=10\n",
                       "colour=red\n", "camera=\n",      "camera=a\tb\n",   "camera=123456789012345678901234567890123\n"};
  for (const char* text : bad) TEST_ASSERT_FALSE_MESSAGE(camParseSensorSettings(text, s), text);
}

static void node_settings_round_trip_and_refuse_bad_values() {
  CamNodeSettings s;
  TEST_ASSERT_TRUE(camParseNodeSettings("late=300\r\n", s));
  TEST_ASSERT_EQUAL(300, s.lateS);
  TEST_ASSERT_EQUAL_STRING("late=300\n", camNodeSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseNodeSettings("late=86400\n", s));
  TEST_ASSERT_TRUE(camParseNodeSettings("", s));
  TEST_ASSERT_EQUAL(0, s.lateS);
  TEST_ASSERT_EQUAL_STRING("", camNodeSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseNodeSettings("silent=600\nlate=45\n", s));
  TEST_ASSERT_EQUAL(600, s.silentS);
  TEST_ASSERT_EQUAL_STRING("late=45\nsilent=600\n", camNodeSettingsText(s).c_str());
  TEST_ASSERT_TRUE(camParseNodeSettings("every=3600\nrepeat=4\n", s));
  TEST_ASSERT_EQUAL(3600, s.everyS);
  TEST_ASSERT_EQUAL(4, s.repeatS);
  TEST_ASSERT_EQUAL_STRING("every=3600\nrepeat=4\n", camNodeSettingsText(s).c_str());
  const char* bad[] = {"late=0\n",    "late=86401\n",    "late=\n",    "late=-5\n",     "late=1x\n",  "late=99999999999\n", "hold=5\n",
                       "silent=59\n", "silent=604801\n", "every=59\n", "every=86401\n", "repeat=0\n", "repeat=61\n"};
  for (const char* text : bad) TEST_ASSERT_FALSE_MESSAGE(camParseNodeSettings(text, s), text);
}

static void quiet_hours_cross_midnight() {
  CamSensorSettings night, day, none;
  night.quietFrom = 22 * 60, night.quietTo = 7 * 60;
  day.quietFrom = 9 * 60, day.quietTo = 17 * 60;
  TEST_ASSERT_TRUE(camQuiet(night, 23 * 60));
  TEST_ASSERT_TRUE(camQuiet(night, 0));
  TEST_ASSERT_TRUE(camQuiet(night, 6 * 60 + 59));
  TEST_ASSERT_FALSE(camQuiet(night, 7 * 60));
  TEST_ASSERT_FALSE(camQuiet(night, 12 * 60));
  TEST_ASSERT_TRUE(camQuiet(day, 9 * 60));
  TEST_ASSERT_FALSE(camQuiet(day, 17 * 60));
  TEST_ASSERT_FALSE(camQuiet(night, -1));  // clock not set: alerts still go through
  TEST_ASSERT_FALSE(camQuiet(none, 0));
}

static void a_sensor_can_have_its_own_hold() {
  SensorBoard b(2, 10000);
  b.trigger(1, 0, 0, false, 30000);
  b.trigger(2, 0);
  b.tick(20000);
  TEST_ASSERT_TRUE(b.active(1));
  TEST_ASSERT_FALSE(b.active(2));
}

static void motion_repeats_true_faster_than_nvr_latch() {
  MotionSignal s(1000);
  TEST_ASSERT_TRUE(s.update(false, 0));  // first state always goes out
  TEST_ASSERT_FALSE(s.update(false, 5000));
  TEST_ASSERT_TRUE(s.update(true, 5100));  // rising edge
  TEST_ASSERT_FALSE(s.update(true, 5900));
  TEST_ASSERT_TRUE(s.update(true, 6100));   // repeat
  TEST_ASSERT_TRUE(s.update(false, 6200));  // falling edge
  TEST_ASSERT_FALSE(s.update(false, 9000));
}

static void past_events_share_records_only_as_they_would_live() {
  CamDelayedQueue q;
  uint8_t a[6] = {2, 0, 0, 0, 0, 1}, b[6] = {2, 0, 0, 0, 0, 2};
  q.add(a, 1, 1, true, 100000, 8000);
  q.add(a, 1, 2, true, 105000, 8000);  // within the hold: one record, with the latest direction
  q.add(a, 1, 0, true, 200000, 8000);  // later than the hold: its own record
  q.add(b, 1, 0, true, 100000, 8000);  // another sensor: its own record
  TEST_ASSERT_EQUAL(3, q.count());
  CamDelayed d;
  TEST_ASSERT_TRUE(q.take(d));
  TEST_ASSERT_EQUAL(2, d.direction);
  TEST_ASSERT_EQUAL_UINT32(105000, d.happenedAt);
}

static void a_full_past_event_queue_still_records_every_sensor() {
  CamDelayedQueue q;
  uint8_t a[6] = {2, 0, 0, 0, 0, 1}, b[6] = {2, 0, 0, 0, 0, 2}, c[6] = {2, 0, 0, 0, 0, 3};
  for (int i = 0; i < CamDelayedQueue::SIZE; i++) q.add(a, 1, 1, true, 100000u * (i + 1), 8000);
  q.add(a, 1, 3, false, 0, 8000);     // the same sensor joins one of its own records
  q.add(b, 1, 1, true, 50000, 8000);  // another sensor joins the newest record, which then stands for several
  q.add(c, 1, 2, true, 60000, 8000);  // and stays standing for several
  TEST_ASSERT_EQUAL(CamDelayedQueue::SIZE, q.count());
  CamDelayed d;
  for (int i = 0; i < CamDelayedQueue::SIZE - 1; i++) {
    TEST_ASSERT_TRUE(q.take(d));
    TEST_ASSERT_FALSE(d.several);
  }
  TEST_ASSERT_TRUE(q.take(d));
  TEST_ASSERT_TRUE(d.several);
  TEST_ASSERT_FALSE(q.take(d));
}

static void a_replay_stays_one_only_while_nothing_new_joins_it() {
  CamDelayedQueue q;
  uint8_t a[6] = {2, 0, 0, 0, 0, 1}, b[6] = {2, 0, 0, 0, 0, 2};
  q.add(a, 1, 0, true, 100000, 8000, false, true);  // a replay of one the NVR missed
  q.add(b, 1, 0, true, 100000, 8000, false, true);
  q.add(b, 1, 0, true, 103000, 8000);  // a new alert from that sensor joins the second
  CamDelayed d;
  TEST_ASSERT_TRUE(q.take(d));
  TEST_ASSERT_TRUE(d.replay);
  TEST_ASSERT_TRUE(q.take(d));
  TEST_ASSERT_FALSE(d.replay);  // so it is logged if the NVR misses it
}

static void delivery_is_checked_and_missed_alerts_kept_once() {
  CamDeliveryWatch w;
  uint8_t a[6] = {2, 0, 0, 0, 0, 1};
  uint32_t shownAt = 0;
  bool shown = false;  // whether, and when, the NVR was last shown an alert
  auto told = [&](uint32_t at) { return shown && (int32_t)(shownAt - at) >= 0; };
  std::vector<CamDeliveryWatch::Missed> missed;
  w.started(3, a, 1, false, true, false, 8000, 1000);
  w.check(1500, told, missed);
  TEST_ASSERT_EQUAL(0, (int)missed.size());  // its push may still be on its way
  w.check(1000 + CamDeliveryWatch::CHECK_MS - 1, told, missed);
  TEST_ASSERT_EQUAL(0, (int)missed.size());
  w.check(1000 + CamDeliveryWatch::CHECK_MS, told, missed);  // never shown
  TEST_ASSERT_EQUAL(1, (int)missed.size());
  TEST_ASSERT_TRUE(missed[0].log);
  TEST_ASSERT_EQUAL(3, missed[0].id);
  CamDelayed d;
  TEST_ASSERT_TRUE(w.takeMissed(d));
  TEST_ASSERT_TRUE(d.several);  // kept from the start, although the alert had ended
  TEST_ASSERT_TRUE(d.replay);
  missed.clear();
  w.started(3, a, 1, true, false, true, 8000, 20000);  // its replay, missed too
  w.check(20000 + CamDeliveryWatch::CHECK_MS, told, missed);
  TEST_ASSERT_EQUAL(1, (int)missed.size());
  TEST_ASSERT_FALSE(missed[0].log);  // not logged a second time
  missed.clear();
  // Shown before this alert began, as when the last push got there and this one's fails: that is no proof.
  shown = true;
  shownAt = 39000;
  w.started(4, a, 2, false, false, false, 8000, 40000);
  w.check(40000 + CamDeliveryWatch::CHECK_MS, told, missed);
  TEST_ASSERT_EQUAL(1, (int)missed.size());
  TEST_ASSERT_TRUE(w.takeMissed(d) && w.takeMissed(d));  // the replay above, and this one
  missed.clear();
  // Shown after it began: delivered, and settled then, without waiting.
  w.started(4, a, 2, false, false, false, 8000, 60000);
  shownAt = 61000;
  w.check(61000, told, missed);
  TEST_ASSERT_EQUAL(0, (int)missed.size());
  TEST_ASSERT_FALSE(w.pending(4).on);
  w.check(60000 + CamDeliveryWatch::CHECK_MS, told, missed);
  TEST_ASSERT_EQUAL(0, (int)missed.size());
  TEST_ASSERT_FALSE(w.takeMissed(d));
}

// A full webhook queue makes room for an alert by dropping the oldest note of lower priority, never the oldest of all,
// which may be on its way; a message that outranks nothing waiting is the one dropped.
static void a_full_webhook_queue_keeps_the_alerts() {
  CamHookQueue q;
  q.add("sending", 2);
  for (int i = 0; i < CamHookQueue::SIZE - 1; i++) q.add("note " + std::to_string(i), i == 3 ? 4 : 2);
  q.add("alert", 5);
  TEST_ASSERT_EQUAL(CamHookQueue::SIZE, q.count());
  TEST_ASSERT_EQUAL_UINT32(1, q.dropped());
  std::vector<std::string> order;
  for (int i = 0; i < CamHookQueue::SIZE; i++) {
    order.push_back(q.oldest());
    q.takeOldest();
  }
  TEST_ASSERT_EQUAL_STRING("sending", order[0].c_str());  // the oldest of all stays
  TEST_ASSERT_EQUAL_STRING("note 1", order[1].c_str());   // note 0, the oldest of the lowest, made room
  TEST_ASSERT_EQUAL_STRING("note 3", order[3].c_str());
  TEST_ASSERT_EQUAL_STRING("alert", order.back().c_str());
  for (int i = 0; i < CamHookQueue::SIZE; i++) q.add("alert " + std::to_string(i), 5);
  q.add("armed", 2);  // outranks nothing waiting
  TEST_ASSERT_EQUAL(CamHookQueue::SIZE, q.count());
  TEST_ASSERT_EQUAL_UINT32(2, q.dropped());
  for (int i = 0; i < CamHookQueue::SIZE - 1; i++) q.takeOldest();
  TEST_ASSERT_EQUAL_STRING("alert 7", q.oldest().c_str());
}

// An alert or a problem outlasts a router or its server restarting: tried 8 times, each wait three times the last, up
// to 10 minutes, about 37 minutes in all. A note gives up after 3 tries, 10 s apart.
static void an_alert_notification_is_tried_for_half_an_hour() {
  TEST_ASSERT_EQUAL_UINT32(10000, CamHookQueue::retryMs(1, true));
  TEST_ASSERT_EQUAL_UINT32(30000, CamHookQueue::retryMs(2, true));
  TEST_ASSERT_EQUAL_UINT32(270000, CamHookQueue::retryMs(4, true));
  TEST_ASSERT_EQUAL_UINT32(CAM_HOOK_RETRY_MOST_MS, CamHookQueue::retryMs(5, true));
  TEST_ASSERT_EQUAL_UINT32(10000, CamHookQueue::retryMs(5, false));
  uint32_t total = 0;
  for (int i = 1; i < CAM_HOOK_URGENT_TRIES; i++) total += CamHookQueue::retryMs(i, true);
  TEST_ASSERT_TRUE(total >= 30UL * 60 * 1000 && total <= 45UL * 60 * 1000);

  CamHookQueue q;
  q.add("alert", 5);
  uint32_t now = 1000;
  for (int i = 1; i < CAM_HOOK_URGENT_TRIES; i++) {
    q.failed(now);
    TEST_ASSERT_EQUAL(1, q.count());  // still waiting
    TEST_ASSERT_FALSE(q.ready(now + CamHookQueue::retryMs(i, true) - 1));
    TEST_ASSERT_TRUE(q.ready(now += CamHookQueue::retryMs(i, true)));
  }
  q.failed(now);  // the last try
  TEST_ASSERT_EQUAL(0, q.count());
  TEST_ASSERT_EQUAL_UINT32(1, q.dropped());

  q.add("armed", 2);
  for (int i = 1; i < CAM_HOOK_TRIES; i++) q.failed(now += 10000);
  TEST_ASSERT_EQUAL(1, q.count());
  q.failed(now += 10000);
  TEST_ASSERT_EQUAL(0, q.count());

  // Refused for what it is, as by an HTTP 400: dropped at once, so it cannot hold back those behind it.
  q.add("bad", 5);
  q.add("next", 5);
  q.refused();
  TEST_ASSERT_EQUAL(1, q.count());
  TEST_ASSERT_EQUAL_STRING("next", q.oldest().c_str());
  TEST_ASSERT_TRUE(q.ready(now));
}

// Batteries fail one node at a time; nodes stopping together are reported once, and only nodes that stopped recently
// count, so two that died weeks apart do not.
static void nodes_going_quiet_together_are_reported_once() {
  TEST_ASSERT_EQUAL_UINT32(720000, camOverdueMs(600));    // 10 min, 2 min late
  TEST_ASSERT_EQUAL_UINT32(8640000, camOverdueMs(7200));  // 2 h, 24 min late
  TEST_ASSERT_EQUAL_UINT32(120000, camOverdueMs(60));     // at least a minute late
  CamJamWatch w;
  bool overdue[3] = {false, false, false};
  TEST_ASSERT_EQUAL(0, w.update(overdue, 3, 1000));
  overdue[0] = true;
  TEST_ASSERT_EQUAL(0, w.update(overdue, 3, 2000));  // one node: a battery, most likely
  overdue[2] = true;
  TEST_ASSERT_EQUAL(2, w.update(overdue, 3, 3000));  // a second soon after: together
  TEST_ASSERT_TRUE(w.together(0) && !w.together(1) && w.together(2));
  TEST_ASSERT_EQUAL(0, w.update(overdue, 3, 4000));  // reported once
  overdue[1] = true;
  TEST_ASSERT_EQUAL(0, w.update(overdue, 3, 5000));  // a third joining is the same episode
  bool none[3] = {false, false, false};
  TEST_ASSERT_EQUAL(0, w.update(none, 3, 6000));     // all heard again
  TEST_ASSERT_EQUAL(3, w.update(overdue, 3, 7000));  // a new episode is reported again
  // Two nodes overdue further apart than the window: not together.
  CamJamWatch apart;
  bool a[2] = {true, false};
  apart.update(a, 2, 0);
  a[1] = true;
  TEST_ASSERT_EQUAL(0, apart.update(a, 2, CAM_JAM_WINDOW_MS + 1));
  // Across the millisecond clock's wrap.
  CamJamWatch wrap;
  bool b[2] = {true, true};
  TEST_ASSERT_EQUAL(2, wrap.update(b, 2, 0xFFFFFF00u));
}

static void a_sensor_firing_often_is_reported_once_an_hour_at_most() {
  CamBusyCount b;
  for (int i = 1; i < 20; i++) TEST_ASSERT_FALSE(b.note(i * 1000, 20));
  TEST_ASSERT_TRUE(b.note(20000, 20));  // the 20th within the hour
  TEST_ASSERT_FALSE(b.note(21000, 20));
  // Still busy the next hour: not again.
  for (int i = 0; i < 30; i++) TEST_ASSERT_FALSE(b.note(CAM_BUSY_WINDOW_MS + 1000 + i, 20));
  // A quiet hour, then busy again: reported again.
  TEST_ASSERT_FALSE(b.note(2 * CAM_BUSY_WINDOW_MS + 2000, 20));
  bool again = false;
  for (int i = 0; i < 20; i++) again = b.note(3 * CAM_BUSY_WINDOW_MS + 3000 + i, 20) || again;
  TEST_ASSERT_TRUE(again);
  // Spread out, 19 an hour never is.
  CamBusyCount slow;
  for (int i = 0; i < 200; i++) TEST_ASSERT_FALSE(slow.note(i * (CAM_BUSY_WINDOW_MS / 19 + 1000), 20));
}

static void battery_forecast_follows_the_readings() {
  std::vector<CamBatteryPoint> points;
  const int64_t day = 86400, start = 1800000000;
  TEST_ASSERT_TRUE(camAddBatteryPoint(points, start, 80));
  TEST_ASSERT_FALSE(camAddBatteryPoint(points, start + 3600, 79));  // too soon after the last
  for (int d = 1; d <= 4; d++) TEST_ASSERT_TRUE(camAddBatteryPoint(points, start + d * day, (uint8_t)(80 - 2 * d)));
  TEST_ASSERT_EQUAL(36, camBatteryDaysLeft(points));  // 72% left at 2% a day
  std::vector<CamBatteryPoint> back;
  TEST_ASSERT_TRUE(camParseBatteryLog(camBatteryLogText(points), back));
  TEST_ASSERT_EQUAL(5, (int)back.size());
  TEST_ASSERT_EQUAL(72, back.back().percent);
  TEST_ASSERT_TRUE(camAddBatteryPoint(points, start + 5 * day, 100));  // a new battery
  TEST_ASSERT_EQUAL(1, (int)points.size());
  TEST_ASSERT_EQUAL(-1, camBatteryDaysLeft(points));
  std::vector<CamBatteryPoint> solar;
  for (int d = 0; d < 6; d++) camAddBatteryPoint(solar, start + d * day, (uint8_t)(d % 2 ? 70 : 72));
  TEST_ASSERT_EQUAL(-1, camBatteryDaysLeft(solar));  // not going down
  TEST_ASSERT_FALSE(camParseBatteryLog("1800000000 101\n", back));
  TEST_ASSERT_FALSE(camParseBatteryLog("soon 50\n", back));
}

// After a restart: a timed disarm ends when its time has passed, and at once when how long is left cannot be known.
static void a_timed_disarm_ends_safely_after_a_restart() {
  const time_t now = 1800000000;  // a clock that is set
  const uint32_t wait = 120000;
  TEST_ASSERT_FALSE(camTimedDisarmOver(0, now, 0, wait));          // no end: until armed again
  TEST_ASSERT_FALSE(camTimedDisarmOver(now + 60, now, 0, wait));   // a minute left
  TEST_ASSERT_TRUE(camTimedDisarmOver(now - 1, now, 0, wait));     // over while the hub was off
  TEST_ASSERT_TRUE(camTimedDisarmOver(1, now, 0, wait));           // began without a clock
  TEST_ASSERT_FALSE(camTimedDisarmOver(now + 60, 0, 1000, wait));  // no clock yet: waits for it a while
  TEST_ASSERT_TRUE(camTimedDisarmOver(now + 60, 0, wait, wait));   // and arms once it has waited long enough
  TEST_ASSERT_EQUAL_STRING("30 min", camMinutesText(30).c_str());
  TEST_ASSERT_EQUAL_STRING("2 h", camMinutesText(120).c_str());
  TEST_ASSERT_EQUAL_STRING("1 day", camMinutesText(1440).c_str());
  TEST_ASSERT_EQUAL_STRING("7 days", camMinutesText(10080).c_str());
  TEST_ASSERT_TRUE(camBackupValueValid("net.rearm", "720"));
  CamSensorSettings zone;  // the zone, and that it is kept with the other settings
  TEST_ASSERT_TRUE(camParseSensorSettings("hold=20\nzone=interior\n", zone));
  TEST_ASSERT_TRUE(zone.interior);
  TEST_ASSERT_EQUAL_STRING("hold=20\nzone=interior\n", camSensorSettingsText(zone).c_str());
  TEST_ASSERT_TRUE(camParseSensorSettings("zone=perimeter\n", zone) && !zone.interior);
  TEST_ASSERT_FALSE(camParseSensorSettings("zone=garden\n", zone));
  TEST_ASSERT_FALSE(camBackupValueValid("net.rearm", "10081"));
}

void runSensorsTests() {
  RUN_TEST(delivery_is_checked_and_missed_alerts_kept_once);
  RUN_TEST(a_full_webhook_queue_keeps_the_alerts);
  RUN_TEST(an_alert_notification_is_tried_for_half_an_hour);
  RUN_TEST(a_replay_stays_one_only_while_nothing_new_joins_it);
  RUN_TEST(past_events_share_records_only_as_they_would_live);
  RUN_TEST(a_full_past_event_queue_still_records_every_sensor);
  RUN_TEST(battery_forecast_follows_the_readings);
  RUN_TEST(nodes_going_quiet_together_are_reported_once);
  RUN_TEST(a_sensor_firing_often_is_reported_once_an_hour_at_most);
  RUN_TEST(hold_expires_and_retrigger_extends);
  RUN_TEST(hold_survives_millis_wrap);
  RUN_TEST(unknown_sensors_rejected);
  RUN_TEST(frame_cycles_between_active_sensors);
  RUN_TEST(shown_sensor_carries_direction_and_delay);
  RUN_TEST(motion_repeats_true_faster_than_nvr_latch);
  RUN_TEST(a_timed_disarm_ends_safely_after_a_restart);
  RUN_TEST(sensor_settings_round_trip_and_refuse_bad_values);
  RUN_TEST(node_settings_round_trip_and_refuse_bad_values);
  RUN_TEST(quiet_hours_cross_midnight);
  RUN_TEST(a_sensor_can_have_its_own_hold);
}
