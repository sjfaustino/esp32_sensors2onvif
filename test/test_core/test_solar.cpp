// The solar forecast (cam_solar.h): dates, the place, Open-Meteo's answer, a node's days, the forecast, and the solar
// fields of the messages.
#include <unity.h>
#include <algorithm>
#include <string>
#include <vector>
#include "cam_json_read.h"
#include "cam_sensors.h"
#include "cam_solar.h"
#include "s2o_messages.h"

static void dates_go_both_ways() {
  TEST_ASSERT_EQUAL(0, camDayNumber(1970, 1, 1));
  TEST_ASSERT_EQUAL(20429, camDayNumber(2025, 12, 7));
  TEST_ASSERT_EQUAL_STRING("2026-12-07", camDateText(camDayNumber(2026, 12, 7)).c_str());
  TEST_ASSERT_EQUAL_STRING("2024-02-29", camDateText(camDayNumber(2024, 2, 29)).c_str());
  int32_t day = 0;
  int minute = -1;
  TEST_ASSERT_TRUE(camParseDate("2026-12-07", day));
  TEST_ASSERT_EQUAL(camDayNumber(2026, 12, 7), day);
  TEST_ASSERT_TRUE(camParseDate("2026-12-07T07:31", day, &minute));
  TEST_ASSERT_EQUAL(7 * 60 + 31, minute);
  for (const char* bad : {"2026-13-01", "2026-12-7", "2026/12/07", "2026-12-07T24:00", "2026-12-07T07:31:00", ""})
    TEST_ASSERT_FALSE_MESSAGE(camParseDate(bad, day, &minute), bad);
  TEST_ASSERT_FALSE(camParseDate("2026-12-07", day, &minute));  // a time was asked for
}

static void a_place_is_a_latitude_and_longitude() {
  for (const char* good : {"", "37.0194,-7.9304", "-90,-180", "90,180", "37,-7.9", "0.0001,0"}) TEST_ASSERT_TRUE_MESSAGE(camPlaceValid(good), good);
  for (const char* bad : {"91,0", "0,180.0001", "37.12345,1", "37.0194", "37.0194,", ",1", " 37,1", "37,1 ", "a,b", "37.,1", "1000,1"})
    TEST_ASSERT_FALSE_MESSAGE(camPlaceValid(bad), bad);
}

static void json_numbers_keep_two_decimals() {
  CamJsonValue v;
  TEST_ASSERT_TRUE(camJsonParse("[8.127, -0.5, 12, 0.05]", v));
  TEST_ASSERT_EQUAL(812, v.items[0].centi);
  TEST_ASSERT_EQUAL(8, v.items[0].number);
  TEST_ASSERT_EQUAL(-50, v.items[1].centi);
  TEST_ASSERT_EQUAL(1200, v.items[2].centi);
  TEST_ASSERT_EQUAL(5, v.items[3].centi);
}

static const char WEATHER[] =
    "{\"latitude\":37.02,\"longitude\":-7.93,\"daily_units\":{\"time\":\"iso8601\",\"shortwave_radiation_sum\":\"MJ/m²\"},"
    "\"daily\":{\"time\":[\"2026-12-06\",\"2026-12-07\",\"2026-12-08\"],\"shortwave_radiation_sum\":[10.52,null,3.1],"
    "\"sunrise\":[\"2026-12-06T07:30\",\"2026-12-07T07:31\",\"bad\"],\"sunset\":[\"2026-12-06T17:20\",\"2026-12-07T17:20\",\"2026-12-08T17:21\"]}}";

static void open_meteo_is_read_and_asked_in_turn() {
  std::vector<CamWeatherDay> days;
  TEST_ASSERT_TRUE(camParseWeather(WEATHER, days));
  TEST_ASSERT_EQUAL(3, (int)days.size());
  TEST_ASSERT_EQUAL(camDayNumber(2026, 12, 6), days[0].day);
  TEST_ASSERT_EQUAL(1052, days[0].centiMj);
  TEST_ASSERT_EQUAL(-1, days[1].centiMj);  // null: not known
  TEST_ASSERT_EQUAL(310, days[2].centiMj);
  TEST_ASSERT_EQUAL(7 * 60 + 30, days[0].sunrise);
  TEST_ASSERT_EQUAL(17 * 60 + 20, days[0].sunset);
  TEST_ASSERT_EQUAL(-1, days[2].sunrise);
  TEST_ASSERT_FALSE(camParseWeather("{\"daily\":{}}", days));
  TEST_ASSERT_FALSE(camParseWeather("not json", days));
  TEST_ASSERT_NOT_NULL(camWeatherOn(days, camDayNumber(2026, 12, 8)));
  TEST_ASSERT_NULL(camWeatherOn(days, camDayNumber(2026, 12, 9)));

  CamWeather w;
  TEST_ASSERT_FALSE(w.on());
  TEST_ASSERT_FALSE(w.due(0));
  w.set("37.0194,-7.9304", "http://127.0.0.1:9/v1/forecast");
  TEST_ASSERT_EQUAL_STRING(
      "http://127.0.0.1:9/v1/forecast?latitude=37.0194&longitude=-7.9304&daily=shortwave_radiation_sum,sunrise,sunset"
      "&timezone=auto&past_days=14&forecast_days=7",
      w.url().c_str());
  TEST_ASSERT_TRUE(w.due(1000));  // at once, the first time
  w.started(1000);
  TEST_ASSERT_FALSE(w.due(1000));  // while asked
  TEST_ASSERT_TRUE(w.finished(2000, 200, WEATHER, 1794000000));
  TEST_ASSERT_EQUAL_STRING("read", w.result().c_str());
  TEST_ASSERT_EQUAL(3, (int)w.days().size());
  TEST_ASSERT_FALSE(w.due(2000 + CamWeather::EVERY_MS - 1));
  TEST_ASSERT_TRUE(w.due(2000 + CamWeather::EVERY_MS));
  w.started(3000);
  TEST_ASSERT_FALSE(w.finished(4000, 0, "", 1794000100));
  TEST_ASSERT_EQUAL_STRING("could not reach the service", w.result().c_str());
  TEST_ASSERT_EQUAL(3, (int)w.days().size());  // the last days read are kept
  TEST_ASSERT_FALSE(w.due(4000 + CamWeather::RETRY_MS - 1));
  TEST_ASSERT_TRUE(w.due(4000 + CamWeather::RETRY_MS));
  w.started(5000);
  w.finished(6000, 429, "", 0);
  TEST_ASSERT_EQUAL_STRING("the service answered 429", w.result().c_str());
  w.started(7000);
  w.finished(8000, 200, "{}", 0);
  TEST_ASSERT_EQUAL_STRING("could not read its answer", w.result().c_str());
  w.fetchNow();
  TEST_ASSERT_TRUE(w.due(8001));
  w.set("", "http://127.0.0.1:9/v1/forecast");  // no place: nothing is asked, and nothing kept
  TEST_ASSERT_FALSE(w.on());
  TEST_ASSERT_EQUAL(0, (int)w.days().size());
}

static void the_solar_log_goes_both_ways() {
  std::vector<CamSolarDay> days;
  TEST_ASSERT_TRUE(camParseSolarLog("20500 60 70 55 80 300 0 1440 4 600\n20501 70 66 64 72 0 60 1200 -1 500\n", days));
  TEST_ASSERT_EQUAL(2, (int)days.size());
  TEST_ASSERT_EQUAL(300, days[0].chargeMin);
  TEST_ASSERT_EQUAL(-1, days[1].nightDrop);
  TEST_ASSERT_EQUAL_STRING("20500 60 70 55 80 300 0 1440 4 600\n20501 70 66 64 72 0 60 1200 -1 500\n", camSolarLogText(days).c_str());
  TEST_ASSERT_TRUE(camParseSolarLog("", days));
  TEST_ASSERT_EQUAL(0, (int)days.size());
  for (const char* bad : {"20500 60 70 55 80 300 0 1440 4\n", "20500 101 70 55 80 300 0 1440 4 600\n", "20500 60 70 55 80 300 0 1441 4 600\n",
                          "20501 60 70 55 80 0 0 0 0 0\n20500 60 70 55 80 0 0 0 0 0\n", "20500 60 70 55 80 300 0 1440 4 600 9\n", "x\n"})
    TEST_ASSERT_FALSE_MESSAGE(camParseSolarLog(bad, days), bad);
}

static CamSolarReading reading(int32_t day, int minute, int percent, uint8_t charge) {
  CamSolarReading r;
  r.t = (int64_t)day * 86400 + minute * 60;
  r.day = day;
  r.minute = minute;
  r.percent = percent;
  r.charge = charge;
  return r;
}

static void readings_count_charging_and_the_nights_use() {
  const int32_t D = 20500;
  std::vector<CamSolarDay> days;
  std::vector<CamWeatherDay> weather;
  CamWeatherDay w;
  w.day = D;
  w.sunrise = 7 * 60;
  w.sunset = 18 * 60;
  weather.push_back(w);
  CamSolarReading a = reading(D, 60, 80, CAM_CHARGE_OFF), b = reading(D, 120, 79, CAM_CHARGE_OFF);
  TEST_ASSERT_TRUE(camSolarAdd(days, nullptr, a, weather));
  TEST_ASSERT_TRUE(camSolarAdd(days, &a, b, weather));  // an hour of night, a percent gone
  TEST_ASSERT_EQUAL(1, days.back().nightDrop);
  TEST_ASSERT_EQUAL(60, days.back().nightMin);
  CamSolarReading c = reading(D, 600, 78, CAM_CHARGE_ON), d = reading(D, 660, 81, CAM_CHARGE_ON);
  camSolarAdd(days, &b, c, weather);  // over 2 hours apart: nothing counted between
  TEST_ASSERT_EQUAL(60, days.back().seenMin);
  camSolarAdd(days, &c, d, weather);  // by day, charging
  TEST_ASSERT_EQUAL(60, days.back().chargeMin);
  TEST_ASSERT_EQUAL(60, days.back().nightMin);
  CamSolarReading e = reading(D, 1150, 90, CAM_CHARGE_FULL), f = reading(D, 1200, 90, CAM_CHARGE_FULL);
  camSolarAdd(days, &d, e, weather);
  camSolarAdd(days, &e, f, weather);  // full, at night: neither the night's use nor charging
  TEST_ASSERT_EQUAL(50, days.back().fullMin);
  TEST_ASSERT_EQUAL(60, days.back().nightMin);
  TEST_ASSERT_EQUAL(80, days.back().first);
  TEST_ASSERT_EQUAL(90, days.back().last);
  TEST_ASSERT_EQUAL(78, days.back().low);
  TEST_ASSERT_EQUAL(90, days.back().high);
  CamSolarReading g = reading(D + 1, 30, 89, CAM_CHARGE_OFF);
  camSolarAdd(days, &f, g, weather);  // a new day, without the weather: night by 21:00 to 06:00
  TEST_ASSERT_EQUAL(2, (int)days.size());
  TEST_ASSERT_EQUAL(0, days.back().nightMin);                                             // the reading before was full
  TEST_ASSERT_FALSE(camSolarAdd(days, &g, reading(D, 30, 80, CAM_CHARGE_OFF), weather));  // the clock went back
  TEST_ASSERT_FALSE(camSolarAdd(days, &g, reading(D + 1, 60, 101, CAM_CHARGE_OFF), weather));
  for (int i = 2; i < 30; i++) camSolarAdd(days, nullptr, reading(D + i, 600, 50, CAM_CHARGE_OFF), weather);
  TEST_ASSERT_EQUAL(CAM_SOLAR_DAYS, (int)days.size());
  TEST_ASSERT_EQUAL(D + 29, days.back().day);
}

// Whole days with the given night (percent lost over 12 hours) and day (first, last, high), and their sunshine.
static void addDay(std::vector<CamSolarDay>& days, std::vector<CamWeatherDay>& weather, int32_t day, int first, int last, int high, int centiMj,
                   int nightDrop = 5, int chargeMin = 300) {
  CamSolarDay d;
  d.day = day;
  d.first = first;
  d.last = last;
  d.low = first < last ? first : last;
  d.high = high;
  d.chargeMin = chargeMin;
  d.seenMin = 1440;
  d.nightDrop = nightDrop;
  d.nightMin = 720;
  days.push_back(d);
  CamWeatherDay w;
  w.day = day;
  w.centiMj = centiMj;
  weather.push_back(w);
}

static void the_forecast_learns_the_gain_and_finds_the_low_day() {
  const int32_t T = 20600;
  std::vector<CamSolarDay> days;
  std::vector<CamWeatherDay> weather;
  addDay(days, weather, T - 2, 50, 55, 60, 1000);
  CamSolarForecast f = camSolarForecast(days, weather, T, 50, false);
  TEST_ASSERT_FALSE(f.ready);
  TEST_ASSERT_EQUAL(1, f.learnt);
  TEST_ASSERT_EQUAL(100, f.usePerDayTenths);  // 5% over 12 hours of night: 10% a day
  addDay(days, weather, T - 1, 55, 60, 65, 1000);
  addDay(days, weather, T - 3, 45, 50, 55, 1000);
  std::sort(days.begin(), days.end(), [](const CamSolarDay& a, const CamSolarDay& b) { return a.day < b.day; });
  for (int i = 1; i <= 3; i++) {  // three dull days ahead: 2 MJ/m² give 3%, the day takes 10
    CamWeatherDay w;
    w.day = T + i;
    w.centiMj = 200;
    weather.push_back(w);
  }
  f = camSolarForecast(days, weather, T, 30, false);
  TEST_ASSERT_TRUE(f.ready);
  TEST_ASSERT_EQUAL(150, f.gainPerMjCenti);  // 5% net and 10% used, from 10 MJ/m²: 1.5% for each
  TEST_ASSERT_EQUAL(3, f.daysWithoutSun);
  TEST_ASSERT_EQUAL(3, (int)f.days.size());
  TEST_ASSERT_EQUAL(23, f.days[0].percent);
  TEST_ASSERT_EQUAL(16, f.days[1].percent);
  TEST_ASSERT_EQUAL(9, f.days[2].percent);
  TEST_ASSERT_EQUAL(T + 3, f.lowDay);
  TEST_ASSERT_FALSE(f.notCharging);                   // not wired: never said
  f = camSolarForecast(days, weather, T, 80, false);  // from 80%, it lasts
  TEST_ASSERT_EQUAL(0, f.lowDay);
  f = camSolarForecast(days, weather, T, -1, false);  // the battery now not known: no forecast
  TEST_ASSERT_EQUAL(0, (int)f.days.size());
  TEST_ASSERT_EQUAL(-1, f.daysWithoutSun);
}

static void a_battery_always_full_forecasts_by_the_least_sun_that_filled_it() {
  const int32_t T = 20600;
  std::vector<CamSolarDay> days;
  std::vector<CamWeatherDay> weather;
  addDay(days, weather, T - 3, 90, 100, 100, 900);
  addDay(days, weather, T - 2, 90, 100, 100, 600);
  addDay(days, weather, T - 1, 90, 100, 100, 1200);
  for (int c : {800, 300, 300}) {
    CamWeatherDay w;
    w.day = T + (int)weather.size() - 2;
    w.centiMj = c;
    weather.push_back(w);
  }
  CamSolarForecast f = camSolarForecast(days, weather, T, 95, false);
  TEST_ASSERT_TRUE(f.ready);
  TEST_ASSERT_EQUAL(-1, f.gainPerMjCenti);
  TEST_ASSERT_EQUAL(600, f.fullFromCentiMj);
  TEST_ASSERT_EQUAL(3, (int)f.days.size());
  TEST_ASSERT_EQUAL(98, f.days[0].percent);  // filled by its evening, then a quarter of a day's use
  TEST_ASSERT_EQUAL(88, f.days[1].percent);  // too dull to fill: only its use
  TEST_ASSERT_EQUAL(78, f.days[2].percent);
}

static void a_panel_that_stops_charging_on_sunny_days_is_noticed() {
  const int32_t T = 20600;
  std::vector<CamSolarDay> days;
  std::vector<CamWeatherDay> weather;
  addDay(days, weather, T - 4, 60, 70, 75, 1200);
  addDay(days, weather, T - 3, 70, 60, 70, 1200, 5, 0);  // sunny, not charged
  addDay(days, weather, T - 2, 60, 50, 60, 150, 5, 0);   // dull: neither way
  addDay(days, weather, T - 1, 50, 40, 50, 1100, 5, 0);  // sunny, not charged
  CamSolarForecast f = camSolarForecast(days, weather, T, 40, true);
  TEST_ASSERT_EQUAL(2, f.missed);
  TEST_ASSERT_TRUE(f.notCharging);
  CamSolarDay today;
  today.day = T;
  today.first = today.last = today.low = today.high = 41;
  today.chargeMin = 20;  // it charges again today
  days.push_back(today);
  f = camSolarForecast(days, weather, T, 41, true);
  TEST_ASSERT_EQUAL(0, f.missed);
  TEST_ASSERT_FALSE(f.notCharging);
  days.pop_back();
  std::vector<CamWeatherDay> none;  // without the weather every day counts, and it takes three
  f = camSolarForecast(days, none, T, 40, true);
  TEST_ASSERT_EQUAL(3, f.missed);
  TEST_ASSERT_TRUE(f.notCharging);
  days[0].chargeMin = 0;
  days[0].fullMin = 30;  // full is charged enough
  f = camSolarForecast(days, weather, T, 40, true);
  TEST_ASSERT_EQUAL(2, f.missed);
}

static void the_messages_carry_the_solar_fields() {
  uint8_t key[20] = {1}, mac[6] = {2, 0, 0, 0, 0, 7};
  S2oKey k = {key, sizeof(key)};
  S2oHardware hw;
  hw.number = 7;
  hw.sensor = S2O_SENSOR_RCWL0516;
  hw.sensorPin = 2;
  hw.batteryPin = 34;
  hw.cell = S2O_CELL_LITHIUM;
  hw.chargePin = 25;
  hw.fullPin = 26;
  hw.panelPin = 35;
  uint8_t msg[S2O_HARDWARE_LEN_SOLAR];
  TEST_ASSERT_EQUAL(S2O_HARDWARE_LEN_SOLAR, s2oHardwareMessage(k, mac, hw, msg, false, true));
  TEST_ASSERT_TRUE(s2oSignatureOk(k, mac, msg, S2O_HARDWARE_LEN_SOLAR));
  S2oHardware back;
  TEST_ASSERT_TRUE(s2oReadHardware(msg, S2O_HARDWARE_BODY_SOLAR, back));
  TEST_ASSERT_TRUE(back == hw);
  TEST_ASSERT_EQUAL(S2O_HARDWARE_LEN_MORE, s2oHardwareMessage(k, mac, hw, msg, true, false));  // a node that takes no solar
  TEST_ASSERT_TRUE(s2oReadHardware(msg, S2O_HARDWARE_BODY_MORE, back));
  TEST_ASSERT_EQUAL(S2O_PIN_NONE, back.chargePin);

  const char* why = nullptr;
  TEST_ASSERT_TRUE(s2oHardwareValid(hw, S2O_CHIP_ESP32, &why));
  S2oHardware h = hw;
  h.chargePin = 36;  // input only, without a pull-up
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32, &why));
  TEST_ASSERT_EQUAL_STRING("a charger's pin needs one with a pull-up on this chip", why);
  h = hw;
  h.panelPin = 25;  // the charger's
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32, &why));
  h = hw;
  h.panelPin = 26;  // not an ADC1 pin... and the DONE pin
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32, &why));
  h = hw;
  h.fullPin = 34;  // the battery's
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32, &why));
  h = hw;
  h.batteryPin = S2O_PIN_NONE;
  h.cell = S2O_CELL_NONE;
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32, &why));
  TEST_ASSERT_EQUAL_STRING("a solar charger needs the battery's pin and kind", why);
  h = hw;
  h.chargePin = 12;  // USB's, on a C6
  h.sensorPin = 2;
  h.batteryPin = 3;
  h.fullPin = 15;
  h.panelPin = 4;
  TEST_ASSERT_FALSE(s2oHardwareValid(h, S2O_CHIP_ESP32C6, &why));
  h.chargePin = 14;
  TEST_ASSERT_TRUE(s2oHardwareValid(h, S2O_CHIP_ESP32C6, &why));

  S2oInfo info;
  info.chip = S2O_CHIP_ESP32;
  s2oSetText(info.version, "v0.7.0");
  info.hasHardware = info.hasFresh = info.hasExtras = true;
  info.hardware = hw;
  info.takesSolar = true;
  info.millivolts = 3920;
  info.charge = S2O_CHARGE_ON;
  info.panelMillivolts = 5810;
  uint8_t body[S2O_INFO_MAX];
  int n = s2oInfoBody(info, body);
  S2oInfo read;
  TEST_ASSERT_TRUE(s2oReadInfo(body, n, read));
  TEST_ASSERT_TRUE(read.takesSolar && read.takesMore);
  TEST_ASSERT_EQUAL(3920, read.millivolts);
  TEST_ASSERT_EQUAL(S2O_CHARGE_ON, read.charge);
  TEST_ASSERT_EQUAL(5810, read.panelMillivolts);
  TEST_ASSERT_TRUE(read.hardware == hw);
  body[n - 6] = S2O_CHARGE_KINDS;  // no such charging
  TEST_ASSERT_FALSE(s2oReadInfo(body, n, read));
  info.takesSolar = false;  // a node from before: its info still reads, with nothing of solar
  n = s2oInfoBody(info, body);
  TEST_ASSERT_TRUE(s2oReadInfo(body, n, read));
  TEST_ASSERT_FALSE(read.takesSolar);
  TEST_ASSERT_EQUAL(S2O_PIN_NONE, read.hardware.chargePin);
  TEST_ASSERT_TRUE(n + S2O_SIG_LEN <= S2O_INFO_MAX);

  S2oHardware parsed;  // the hub's text for them, in node.txt
  TEST_ASSERT_EQUAL_STRING("7,3,2,255,34,1,0,255,25,26,35", camHardwareText(hw).c_str());
  TEST_ASSERT_TRUE(camParseHardware(camHardwareText(hw), parsed));
  TEST_ASSERT_TRUE(parsed == hw);
  TEST_ASSERT_FALSE(camParseHardware("7,3,2,255,34,1,0,255,25,26", parsed));
}

// Open-Meteo's answer for Portimão on 2026-12-07, as it came: the hub could not read it.
static const char WEATHER_REAL[] =
    "{\"latitude\":37.139145,\"longitude\":-8.498937,\"generationtime_ms\":0.15556812286376953,\"utc_offset_seco"
    "nds\":0,\"timezone\":\"Europe/Lisbon\",\"timezone_abbreviation\":\"GMT\",\"elevation\":12.0,\"daily_units\":{\"tim"
    "e\":\"iso8601\",\"shortwave_radiation_sum\":\"MJ/m²\",\"sunrise\":\"iso8601\",\"sunset\":\"iso8601\"},\"daily\":{\"tim"
    "e\":[\"2026-11-23\",\"2026-11-24\",\"2026-11-25\",\"2026-11-26\",\"2026-11-27\",\"2026-11-28\",\"2026-11-29\",\"2026"
    "-11-30\",\"2026-12-01\",\"2026-12-02\",\"2026-12-03\",\"2026-12-04\",\"2026-12-05\",\"2026-12-06\",\"2026-12-07\",\""
    "2026-12-08\",\"2026-12-09\",\"2026-12-10\",\"2026-12-11\",\"2026-12-12\",\"2026-12-13\"],\"shortwave_radiation_s"
    "um\":[11.91,3.84,7.94,10.50,11.25,9.87,8.69,7.26,10.10,10.50,10.29,10.53,10.45,10.39,10.54,10.48,10.5"
    "7,10.63,10.37,10.31,8.60],\"sunrise\":[\"2026-11-23T07:20\",\"2026-11-24T07:21\",\"2026-11-25T07:22\",\"2026-"
    "11-26T07:23\",\"2026-11-27T07:25\",\"2026-11-28T07:25\",\"2026-11-29T07:26\",\"2026-11-30T07:27\",\"2026-12-01"
    "T07:28\",\"2026-12-02T07:29\",\"2026-12-03T07:30\",\"2026-12-04T07:31\",\"2026-12-05T07:32\",\"2026-12-06T07:3"
    "3\",\"2026-12-07T07:34\",\"2026-12-08T07:34\",\"2026-12-09T07:35\",\"2026-12-10T07:36\",\"2026-12-11T07:37\",\"2"
    "026-12-12T07:38\",\"2026-12-13T07:38\"],\"sunset\":[\"2026-11-23T17:19\",\"2026-11-24T17:19\",\"2026-11-25T17:"
    "18\",\"2026-11-26T17:18\",\"2026-11-27T17:18\",\"2026-11-28T17:17\",\"2026-11-29T17:17\",\"2026-11-30T17:17\",\""
    "2026-12-01T17:17\",\"2026-12-02T17:16\",\"2026-12-03T17:16\",\"2026-12-04T17:16\",\"2026-12-05T17:16\",\"2026-"
    "12-06T17:16\",\"2026-12-07T17:16\",\"2026-12-08T17:16\",\"2026-12-09T17:16\",\"2026-12-10T17:16\",\"2026-12-11"
    "T17:16\",\"2026-12-12T17:17\",\"2026-12-13T17:17\"]}}";

static void open_meteos_real_answer_is_read() {
  std::vector<CamWeatherDay> days;
  TEST_ASSERT_TRUE(camParseWeather(WEATHER_REAL, days));
  TEST_ASSERT_EQUAL(21, (int)days.size());
  TEST_ASSERT_EQUAL(camDayNumber(2026, 11, 23), days[0].day);
  TEST_ASSERT_EQUAL(1191, days[0].centiMj);
  TEST_ASSERT_TRUE(days[20].sunrise > 0 && days[20].sunset > days[20].sunrise);
}

void runSolarTests() {
  RUN_TEST(open_meteos_real_answer_is_read);
  RUN_TEST(dates_go_both_ways);
  RUN_TEST(a_place_is_a_latitude_and_longitude);
  RUN_TEST(json_numbers_keep_two_decimals);
  RUN_TEST(open_meteo_is_read_and_asked_in_turn);
  RUN_TEST(the_solar_log_goes_both_ways);
  RUN_TEST(readings_count_charging_and_the_nights_use);
  RUN_TEST(the_forecast_learns_the_gain_and_finds_the_low_day);
  RUN_TEST(a_battery_always_full_forecasts_by_the_least_sun_that_filled_it);
  RUN_TEST(a_panel_that_stops_charging_on_sunny_days_is_noticed);
  RUN_TEST(the_messages_carry_the_solar_fields);
}
