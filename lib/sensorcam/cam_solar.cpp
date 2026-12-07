#include "cam_solar.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include "cam_json_read.h"

const char* camChargeName(uint8_t charge) {
  switch (charge) {
    case CAM_CHARGE_OFF: return "not charging";
    case CAM_CHARGE_ON: return "charging";
    case CAM_CHARGE_FULL: return "full";
    default: return "";
  }
}

// Howard Hinnant's days_from_civil and civil_from_days.
int32_t camDayNumber(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

std::string camDateText(int32_t z) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const int doe = z - era * 146097;
  const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int mp = (5 * doy + 2) / 153;
  const int d = doy - (153 * mp + 2) / 5 + 1;
  const int m = mp < 10 ? mp + 3 : mp - 9;
  const int y = yoe + era * 400 + (m <= 2);
  char out[16];
  snprintf(out, sizeof(out), "%04d-%02d-%02d", y, m, d);
  return out;
}

static bool digits(const std::string& s, size_t at, size_t n, int& out) {
  if (at + n > s.size()) return false;
  out = 0;
  for (size_t i = at; i < at + n; i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    out = out * 10 + (s[i] - '0');
  }
  return true;
}

bool camParseDate(const std::string& s, int32_t& day, int* minute) {
  int y, m, d, hh = 0, mm = 0;
  if (!digits(s, 0, 4, y) || s.size() < 10 || s[4] != '-' || !digits(s, 5, 2, m) || s[7] != '-' || !digits(s, 8, 2, d)) return false;
  if (m < 1 || m > 12 || d < 1 || d > 31) return false;
  if (s.size() == 16) {
    if (s[10] != 'T' || !digits(s, 11, 2, hh) || s[13] != ':' || !digits(s, 14, 2, mm) || hh > 23 || mm > 59) return false;
  } else if (s.size() != 10 || minute) {
    return false;
  }
  day = camDayNumber(y, m, d);
  if (minute) *minute = hh * 60 + mm;
  return true;
}

bool camParseSolarLog(const std::string& text, std::vector<CamSolarDay>& out) {
  std::vector<CamSolarDay> days;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    at = end == std::string::npos ? text.size() : end + 1;
    if (line.empty()) continue;
    long v[10];
    const char* p = line.c_str();
    for (long& x : v) {
      char* rest = nullptr;
      x = strtol(p, &rest, 10);
      if (rest == p || (*rest && *rest != ' ')) return false;
      p = rest;
    }
    if (*p) return false;
    CamSolarDay d;
    d.day = (int32_t)v[0];
    d.first = (int)v[1];
    d.last = (int)v[2];
    d.low = (int)v[3];
    d.high = (int)v[4];
    d.chargeMin = (int)v[5];
    d.fullMin = (int)v[6];
    d.seenMin = (int)v[7];
    d.nightDrop = (int)v[8];
    d.nightMin = (int)v[9];
    bool percents = d.first >= 0 && d.first <= 100 && d.last >= 0 && d.last <= 100 && d.low >= 0 && d.low <= 100 && d.high >= 0 && d.high <= 100;
    bool minutes = d.chargeMin >= 0 && d.chargeMin <= 1440 && d.fullMin >= 0 && d.fullMin <= 1440 && d.seenMin >= 0 && d.seenMin <= 1440 &&
                   d.nightMin >= 0 && d.nightMin <= 1440;
    if (!percents || !minutes || d.nightDrop < -100 || d.nightDrop > 100 || (!days.empty() && d.day <= days.back().day)) return false;
    days.push_back(d);
  }
  out = days;
  return true;
}

std::string camSolarLogText(const std::vector<CamSolarDay>& days) {
  std::string out;
  char line[96];
  for (const CamSolarDay& d : days) {
    snprintf(line, sizeof(line), "%ld %d %d %d %d %d %d %d %d %d\n", (long)d.day, d.first, d.last, d.low, d.high, d.chargeMin, d.fullMin, d.seenMin,
             d.nightDrop, d.nightMin);
    out += line;
  }
  return out;
}

const CamWeatherDay* camWeatherOn(const std::vector<CamWeatherDay>& weather, int32_t day) {
  for (const CamWeatherDay& w : weather)
    if (w.day == day) return &w;
  return nullptr;
}

static bool atNight(const CamSolarReading& r, const std::vector<CamWeatherDay>& weather) {
  const CamWeatherDay* w = camWeatherOn(weather, r.day);
  if (w && w->sunrise >= 0 && w->sunset > w->sunrise) return r.minute < w->sunrise || r.minute >= w->sunset;
  return r.minute < 6 * 60 || r.minute >= 21 * 60;
}

bool camSolarAdd(std::vector<CamSolarDay>& days, const CamSolarReading* before, const CamSolarReading& now,
                 const std::vector<CamWeatherDay>& weather) {
  if (now.percent < 0 || now.percent > 100) return false;
  if (!days.empty() && days.back().day > now.day) return false;  // the clock went back: nothing is counted
  if (days.empty() || days.back().day < now.day) {
    CamSolarDay d;
    d.day = now.day;
    days.push_back(d);
    if ((int)days.size() > CAM_SOLAR_DAYS) days.erase(days.begin(), days.end() - CAM_SOLAR_DAYS);
  }
  CamSolarDay& d = days.back();
  if (d.first < 0) d.first = now.percent;
  d.last = now.percent;
  d.low = d.low < 0 ? now.percent : std::min(d.low, now.percent);
  d.high = std::max(d.high, now.percent);
  if (before && before->percent >= 0 && now.t > before->t && now.t - before->t <= CAM_SOLAR_GAP_S) {
    int m = (int)((now.t - before->t) / 60);
    d.seenMin = std::min(1440, d.seenMin + m);
    if (before->charge == CAM_CHARGE_ON) d.chargeMin = std::min(1440, d.chargeMin + m);
    if (before->charge == CAM_CHARGE_FULL) d.fullMin = std::min(1440, d.fullMin + m);
    if (before->charge != CAM_CHARGE_ON && before->charge != CAM_CHARGE_FULL && atNight(*before, weather) && atNight(now, weather)) {
      d.nightDrop = std::max(-100, std::min(100, d.nightDrop + before->percent - now.percent));
      d.nightMin = std::min(1440, d.nightMin + m);
    }
  }
  return true;
}

CamSolarForecast camSolarForecast(const std::vector<CamSolarDay>& days, const std::vector<CamWeatherDay>& weather, int32_t today, int percentNow,
                                  bool chargeWired) {
  CamSolarForecast f;
  const int32_t from = today - 14;
  long drop = 0, night = 0;
  for (const CamSolarDay& d : days) {
    if (d.day < from || d.day > today) continue;
    drop += d.nightDrop;
    night += d.nightMin;
    if (d.day < today && d.seenMin >= CAM_SOLAR_WHOLE_MIN) f.learnt++;
  }
  if (night >= 6 * 60) f.usePerDayTenths = (int)std::max(0L, drop * 1440L * 10L / night);
  // The gain from days it did not reach full, as a full battery stops taking what the sun gives.
  long gross = 0, mj = 0;
  int n = 0;
  for (const CamSolarDay& d : days) {
    if (d.day < from || d.day >= today || d.seenMin < CAM_SOLAR_WHOLE_MIN) continue;
    const CamWeatherDay* w = camWeatherOn(weather, d.day);
    if (!w || w->centiMj < 0) continue;
    if (d.high >= 98) {
      if (f.fullFromCentiMj < 0 || w->centiMj < f.fullFromCentiMj) f.fullFromCentiMj = w->centiMj;
      continue;
    }
    if (w->centiMj < 100 || f.usePerDayTenths < 0) continue;
    gross += (long)(d.last - d.first) * 10 + f.usePerDayTenths;  // tenths of a percent
    mj += w->centiMj;
    n++;
  }
  if (n >= CAM_SOLAR_LEARN_DAYS && mj > 0) f.gainPerMjCenti = (int)std::max(0L, gross * 1000L / mj);
  f.ready = f.learnt >= CAM_SOLAR_LEARN_DAYS && f.usePerDayTenths >= 0 && (f.gainPerMjCenti >= 0 || f.fullFromCentiMj >= 0);
  if (percentNow >= 0 && f.usePerDayTenths >= 0) f.daysWithoutSun = f.usePerDayTenths == 0 ? 99 : std::min(99, percentNow * 10 / f.usePerDayTenths);
  if (f.ready && percentNow >= 0) {
    double p = percentNow, use = f.usePerDayTenths / 10.0;
    std::vector<CamWeatherDay> ahead;
    for (const CamWeatherDay& w : weather)
      if (w.day > today) ahead.push_back(w);
    std::sort(ahead.begin(), ahead.end(), [](const CamWeatherDay& a, const CamWeatherDay& b) { return a.day < b.day; });
    for (const CamWeatherDay& w : ahead) {
      if (w.centiMj < 0) break;
      if (f.gainPerMjCenti >= 0)
        p = std::min(100.0, p + f.gainPerMjCenti / 100.0 * w.centiMj / 100.0) - use;
      else
        p = w.centiMj >= f.fullFromCentiMj ? 100.0 - use / 4 : p - use;  // filled by evening, then its night
      if (p < 0) p = 0;
      CamSolarForecast::Day d;
      d.day = w.day;
      d.centiMj = w.centiMj;
      d.percent = (int)lround(p);
      f.days.push_back(d);
      if (!f.lowDay && d.percent <= CAM_SOLAR_LOW_PERCENT) f.lowDay = w.day;
    }
  }
  if (chargeWired) {
    std::vector<int> past;  // the fortnight's sunshine, for what a sunny day is here now
    for (const CamWeatherDay& w : weather)
      if (w.day >= from && w.day < today && w.centiMj >= 0) past.push_back(w.centiMj);
    int sunny = CAM_SOLAR_SUNNY_CENTI_MJ;
    if (!past.empty()) {
      std::nth_element(past.begin(), past.begin() + (long)(past.size() / 2), past.end());
      sunny = std::max(sunny, past[past.size() / 2] / 2);
    }
    for (auto d = days.rbegin(); d != days.rend(); ++d) {
      if (d->day > today || d->day < today - 7) continue;
      if (d->chargeMin + d->fullMin > 0) break;  // it charged then, so not in a row since
      if (d->day == today || d->seenMin < 12 * 60) continue;
      const CamWeatherDay* w = camWeatherOn(weather, d->day);
      if (weather.empty() || (w && w->centiMj >= sunny)) f.missed++;
    }
    f.notCharging = f.missed >= (weather.empty() ? 3 : 2);
  }
  return f;
}

// ---- the weather ----

// A number with up to 4 decimals, within limit, as ten-thousandths; the text read up to stop.
static bool placeNumber(const std::string& s, size_t& at, char stop, long limit) {
  if (at < s.size() && s[at] == '-') at++;
  long whole = 0;
  size_t d = at;
  while (at < s.size() && s[at] >= '0' && s[at] <= '9' && at - d < 3) whole = whole * 10 + (s[at++] - '0');
  if (at == d) return false;
  long frac = 0;
  if (at < s.size() && s[at] == '.') {
    size_t f = ++at;
    while (at < s.size() && s[at] >= '0' && s[at] <= '9' && at - f < 4) frac = frac * 10 + (s[at++] - '0');
    if (at == f) return false;
    for (size_t i = at - f; i < 4; i++) frac *= 10;
  }
  if (at < s.size() ? s[at] != stop : stop != 0) return false;
  return whole * 10000 + frac <= limit * 10000;
}

bool camPlaceValid(const std::string& place) {
  if (place.empty()) return true;
  size_t at = 0;
  if (!placeNumber(place, at, ',', 90)) return false;
  at++;
  return placeNumber(place, at, 0, 180) && at == place.size();
}

void CamWeather::set(const std::string& place, const std::string& base) {
  std::string url;
  size_t comma = place.find(',');
  if (!place.empty() && comma != std::string::npos && !base.empty())
    url = base + "?latitude=" + place.substr(0, comma) + "&longitude=" + place.substr(comma + 1) +
          "&daily=shortwave_radiation_sum,sunrise,sunset&timezone=auto&past_days=" + std::to_string(PAST_DAYS) +
          "&forecast_days=" + std::to_string(FORECAST_DAYS);
  if (url == url_) return;
  url_ = url;
  days_.clear();
  result_.clear();
  resultAt_ = 0;
  tried_ = ok_ = false;
}

bool CamWeather::due(uint32_t now) const { return on() && !busy_ && (asked_ || !tried_ || now - at_ >= (ok_ ? EVERY_MS : RETRY_MS)); }

void CamWeather::started(uint32_t now) {
  busy_ = true;
  tried_ = true;
  asked_ = false;
  at_ = now;
}

bool CamWeather::finished(uint32_t now, int status, const std::string& answer, int64_t wallTime) {
  busy_ = false;
  at_ = now;
  resultAt_ = wallTime;
  std::vector<CamWeatherDay> days;
  ok_ = status == 200 && camParseWeather(answer, days);
  if (ok_) {
    days_.swap(days);
    result_ = "read";
  } else {
    result_ = status == 0     ? "could not reach the service"
              : status != 200 ? "the service answered " + std::to_string(status)
                              : "could not read its answer";
  }
  return ok_;
}

bool camParseWeather(const std::string& json, std::vector<CamWeatherDay>& out) {
  CamJsonValue root;
  if (!camJsonParse(json, root)) return false;
  const CamJsonValue& daily = root.get("daily");
  const CamJsonValue &time = daily.get("time"), &sun = daily.get("shortwave_radiation_sum"), &rise = daily.get("sunrise"), &set = daily.get("sunset");
  if (time.type != CamJsonValue::LIST || time.items.empty()) return false;
  std::vector<CamWeatherDay> days;
  for (size_t i = 0; i < time.items.size(); i++) {
    CamWeatherDay w;
    if (time.items[i].type != CamJsonValue::TEXT || !camParseDate(time.items[i].text, w.day)) return false;
    if (sun.type == CamJsonValue::LIST && i < sun.items.size() && sun.items[i].type == CamJsonValue::NUMBER && sun.items[i].centi >= 0 &&
        sun.items[i].centi < 100000)
      w.centiMj = (int)sun.items[i].centi;
    int32_t d;
    int m;
    if (rise.type == CamJsonValue::LIST && i < rise.items.size() && rise.items[i].type == CamJsonValue::TEXT &&
        camParseDate(rise.items[i].text, d, &m) && d == w.day)
      w.sunrise = m;
    if (set.type == CamJsonValue::LIST && i < set.items.size() && set.items[i].type == CamJsonValue::TEXT && camParseDate(set.items[i].text, d, &m) &&
        d == w.day)
      w.sunset = m;
    days.push_back(w);
  }
  out.swap(days);
  return true;
}
