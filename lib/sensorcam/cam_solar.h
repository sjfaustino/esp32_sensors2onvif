// Nodes on solar power: what each day did to a node's battery, the sunshine where the hub is, from Open-Meteo, and a
// forecast from both: whether the battery gets through the coming days, how long it lasts without sun, and whether the
// panel charges at all. A panel that stops charging on sunny days may be covered, broken or stolen.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

// A node's charging, as its info says it (S2oInfo::charge), from the charger's CHRG and DONE outputs.
enum CamCharge : uint8_t { CAM_CHARGE_UNKNOWN, CAM_CHARGE_OFF, CAM_CHARGE_ON, CAM_CHARGE_FULL, CAM_CHARGE_KINDS };
const char* camChargeName(uint8_t charge);  // "not charging", "charging", "full"; "" when unknown

// Days since 1970-01-01, for local dates.
int32_t camDayNumber(int year, int month, int day);
std::string camDateText(int32_t day);  // "2026-12-07"
// "2026-12-07", or "2026-12-07T07:31" with minute set to the minutes after midnight. False for anything else.
bool camParseDate(const std::string& text, int32_t& day, int* minute = nullptr);

// One local day of a node's battery, in its solar.txt as "DAY FIRST LAST LOW HIGH CHARGE FULL SEEN NIGHTDROP NIGHT":
// the day's first, last, lowest and highest percent; the minutes it charged, was full and was heard from; and the
// percent it lost over the minutes of the night between readings, when the panel cannot help.
struct CamSolarDay {
  int32_t day = 0;
  int first = -1, last = -1, low = -1, high = -1;
  int chargeMin = 0, fullMin = 0, seenMin = 0;
  int nightDrop = 0, nightMin = 0;
};
const int CAM_SOLAR_DAYS = 21;
const int CAM_SOLAR_WHOLE_MIN = 20 * 60;  // heard from for this much of a day: the day counts
bool camParseSolarLog(const std::string& text, std::vector<CamSolarDay>& out);
std::string camSolarLogText(const std::vector<CamSolarDay>& days);

// The weather for one local day where the hub is.
struct CamWeatherDay {
  int32_t day = 0;
  int centiMj = -1;               // the day's sunshine on flat ground, MJ/m² a hundred times over; -1 unknown
  int sunrise = -1, sunset = -1;  // local minutes after midnight; -1 unknown
};
// The weather's day, or nullptr.
const CamWeatherDay* camWeatherOn(const std::vector<CamWeatherDay>& weather, int32_t day);

// A node's reading: when (UTC), its local day and minute, its battery percent and charging.
struct CamSolarReading {
  int64_t t = 0;
  int32_t day = 0;
  int minute = 0;
  int percent = -1;
  uint8_t charge = CAM_CHARGE_UNKNOWN;
};
const int64_t CAM_SOLAR_GAP_S = 2 * 3600;  // readings further apart than this count nothing between them
// Adds a reading to its day, adding the day when new and dropping those beyond CAM_SOLAR_DAYS. The time since the one
// before, when there is one up to CAM_SOLAR_GAP_S earlier, counts as heard from, and as charging or full as the one
// before said; and at night, its fall as the night's. Night is before sunrise and after sunset, by the weather, or
// 21:00 to 06:00 without it. True when it changed the days.
bool camSolarAdd(std::vector<CamSolarDay>& days, const CamSolarReading* before, const CamSolarReading& now,
                 const std::vector<CamWeatherDay>& weather);

// What the days and the weather say of a node's coming days.
struct CamSolarForecast {
  int learnt = 0;            // whole days known
  bool ready = false;        // CAM_SOLAR_LEARN_DAYS of them, with nights to tell its use
  int usePerDayTenths = -1;  // percent a day the node uses, ten times over; -1 unknown
  int gainPerMjCenti = -1;   // percent each MJ/m² of sunshine gives it, a hundred times over; -1 unknown
  int fullFromCentiMj = -1;  // without the gain, as the battery was always full: the least sunshine that filled it
  int daysWithoutSun = -1;   // from the percent now to empty, using only; -1 unknown
  struct Day {
    int32_t day = 0;
    int centiMj = -1;
    int percent = -1;  // at the day's end
  };
  std::vector<Day> days;  // from tomorrow, as far as the weather goes
  int32_t lowDay = 0;     // the first of them to end at CAM_SOLAR_LOW_PERCENT or under; 0 for none
  int missed = 0;         // sunny days in a row, up to today, without charging; only with the charger's outputs wired
  bool notCharging = false;
};
const int CAM_SOLAR_LEARN_DAYS = 3;
const int CAM_SOLAR_LOW_PERCENT = 10;
const int CAM_SOLAR_SUNNY_CENTI_MJ = 500;  // a day with at least this much sunshine, and half the fortnight's usual, should charge
CamSolarForecast camSolarForecast(const std::vector<CamSolarDay>& days, const std::vector<CamWeatherDay>& weather, int32_t today, int percentNow,
                                  bool chargeWired);

// The weather from Open-Meteo for the hub's place: the last fortnight's sunshine, to learn from, and the next week's.
// Fetched on Telegram's link between its messages, as the outside check is, every EVERY_MS, or sooner after a failure.
class CamWeather {
 public:
  static const uint32_t EVERY_MS = 3 * 3600 * 1000;
  static const uint32_t RETRY_MS = 15 * 60 * 1000;
  static const uint32_t TIMEOUT_MS = 20000;
  static const int PAST_DAYS = 14, FORECAST_DAYS = 7;
  // place as "37.0194,-7.9304", "" for none; base the forecast's address, as https://api.open-meteo.com/v1/forecast.
  void set(const std::string& place, const std::string& base);
  bool on() const { return !url_.empty(); }
  const std::string& url() const { return url_; }
  bool due(uint32_t now) const;
  void started(uint32_t now);
  // Its answer: true when the weather was read from it.
  bool finished(uint32_t now, int status, const std::string& answer, int64_t wallTime);
  void fetchNow() { asked_ = true; }
  bool busy() const { return busy_; }
  const std::vector<CamWeatherDay>& days() const { return days_; }
  const std::string& result() const { return result_; }  // "read", "could not reach the service", ...; "" before the first
  int64_t resultAt() const { return resultAt_; }

 private:
  std::string url_;
  std::vector<CamWeatherDay> days_;
  std::string result_;
  int64_t resultAt_ = 0;
  bool tried_ = false, ok_ = false, busy_ = false, asked_ = false;
  uint32_t at_ = 0;
};
// "37.0194,-7.9304": a latitude and longitude, up to 4 decimals each, as the page takes it; "" is none.
bool camPlaceValid(const std::string& place);
// Open-Meteo's daily answer: false when it has none of the days.
bool camParseWeather(const std::string& json, std::vector<CamWeatherDay>& out);
