// The outside check: the hub calls a check-in service's address every few minutes, such as healthchecks.io's, which
// tells you, from outside, when the calls stop. That is how you hear of a hub that is unplugged, stolen, broken or cut
// off, which cannot say so itself. While the hub is not protecting, it calls the service's address for a failure
// instead, so the service tells you that too, whether or not the hub's own messages get through.
#pragma once
#include <stdint.h>
#include <time.h>
#include <string>

// The address: empty for none, or http:// or https://, a host, and the rest, up to 200 printable characters, no spaces.
bool camCheckUrlValid(const std::string& url);
// The address for "something is wrong": an Uptime Kuma push address (".../api/push/...") with status=down, and any
// other, as healthchecks.io's, with /fail after its path.
std::string camCheckProblemUrl(const std::string& url);

class CamCheckIn {
 public:
  static const int EVERY_MOST = 60, EVERY_DEFAULT = 5;  // minutes
  static const uint32_t TIMEOUT_MS = 5000;              // a slow service never holds up the messages after it
  static const uint32_t CHANGE_GAP_MS = 30000;          // a change of state is told at once, but not more often than this
  // A new address or interval: the next call goes at once, so a changed setting is seen working straight away.
  void set(const std::string& url, int everyMin);
  bool on() const { return !url_.empty(); }
  // Due: the first at once, then every interval after the last try, whether or not it went through; and at once when
  // the hub starts or stops protecting, so the service hears of it straight away.
  bool due(uint32_t now, bool problem) const;
  void sendNow() { soon_ = true; }  // Send a check now
  std::string address(bool problem) const { return problem ? camCheckProblemUrl(url_) : url_; }
  void started(uint32_t now, bool problem);
  // Its answer's status, 0 for none. wall: the hub's clock, 0 when not set.
  void finished(uint32_t now, int status, time_t wall);
  bool busy() const { return busy_; }
  // How the last went, in English: "" before any, "received", "could not reach the service", "the service answered {n}".
  const std::string& result() const { return result_; }
  bool lastOk() const { return ok_; }
  bool lastProblem() const { return lastProblem_; }  // the last call said "something is wrong"
  time_t lastAt() const { return lastAt_; }
  bool sentAny() const { return tried_; }
  uint32_t lastMs() const { return lastMs_; }

 private:
  std::string url_;
  uint32_t everyMs_ = EVERY_DEFAULT * 60000u;
  bool tried_ = false, soon_ = false, busy_ = false, ok_ = false, lastProblem_ = false;
  uint32_t lastMs_ = 0;
  time_t lastAt_ = 0;
  std::string result_;
};
