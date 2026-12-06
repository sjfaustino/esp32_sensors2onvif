#include "cam_checkin.h"
#include <string.h>

bool camCheckUrlValid(const std::string& url) {
  if (url.empty()) return true;
  if (url.size() > 200) return false;
  size_t scheme = url.compare(0, 7, "http://") == 0 ? 7 : url.compare(0, 8, "https://") == 0 ? 8 : 0;
  if (!scheme || url.size() == scheme || url[scheme] == '/' || url[scheme] == ':') return false;  // a host first
  for (unsigned char ch : url)
    if (ch <= ' ' || ch >= 0x7F || ch == '"' || ch == '<' || ch == '>' || ch == '\\') return false;
  return true;
}

std::string camCheckProblemUrl(const std::string& url) {
  if (url.empty()) return url;
  size_t query = url.find('?');
  if (url.find("/api/push/") != std::string::npos) {  // Uptime Kuma's: its status in the query
    size_t up = url.find("status=up", query == std::string::npos ? url.size() : query);
    if (up != std::string::npos) return url.substr(0, up) + "status=down" + url.substr(up + 9);
    return url + (query == std::string::npos ? "?" : "&") + "status=down";
  }
  std::string path = url.substr(0, query), rest = query == std::string::npos ? std::string() : url.substr(query);
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  return path + "/fail" + rest;  // healthchecks.io's, and those that copy it
}

void CamCheckIn::set(const std::string& url, int everyMin) {
  bool changed = url != url_;
  url_ = url;
  if (everyMin < 1) everyMin = 1;
  if (everyMin > EVERY_MOST) everyMin = EVERY_MOST;
  if ((uint32_t)everyMin * 60000u != everyMs_) changed = true;
  everyMs_ = (uint32_t)everyMin * 60000u;
  if (changed) {
    soon_ = true;
    if (url_.empty()) {
      tried_ = ok_ = false;
      result_.clear();
      lastAt_ = 0;
    }
  }
}

bool CamCheckIn::due(uint32_t now, bool problem) const {
  if (!on() || busy_) return false;
  if (!tried_ || soon_) return true;
  if (problem != lastProblem_) return now - lastMs_ >= CHANGE_GAP_MS;
  return now - lastMs_ >= everyMs_;
}

void CamCheckIn::started(uint32_t now, bool problem) {
  busy_ = true;
  tried_ = true;
  soon_ = false;
  lastMs_ = now;
  lastProblem_ = problem;
}

void CamCheckIn::finished(uint32_t now, int status, time_t wall) {
  (void)now;
  busy_ = false;
  ok_ = status >= 200 && status < 300;
  lastAt_ = wall;
  result_ = ok_ ? "received" : status ? "the service answered " + std::to_string(status) : "could not reach the service";
}
