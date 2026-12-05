#include "cam_nvr_report.h"
#include <algorithm>
#include "cam_events.h"
#include "cam_text.h"

// The NVR's part of a message: a heading, then a line for each thing, a camera a line where there are several.
static const char HEAD[] = "📹 ";

static std::string lines(const std::vector<std::string>& parts) {
  std::string out;
  for (const std::string& p : parts) out += "\n• " + p;
  return out;
}

// "Video lost: Gate, 1 time, 20 min in all", or with more than one camera, each on a line of its own under it.
static std::string listed(const char* heading, const std::vector<std::string>& items) {
  if (items.size() == 1) return camText(heading, {items[0]});
  std::string out = camText(heading, {std::string()});
  while (!out.empty() && out.back() == ' ') out.pop_back();
  for (const std::string& i : items) out += "\n   ◦ " + i;
  return out;
}

static const size_t MOST_NAMED = 8;  // the rest as "and 3 more", so a bad week still reads as one message

static std::vector<std::string> some(std::vector<std::string> items) {
  if (items.size() <= MOST_NAMED) return items;
  size_t more = items.size() - (MOST_NAMED - 1);
  items.resize(MOST_NAMED - 1);
  items.push_back(camText("and {0} more", {std::to_string(more)}));
  return items;
}

static std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (size_t i = 0; i < items.size(); i++) out += (i ? ", " : "") + items[i];
  return out;
}

// "D05-Oficina, 12 times, 3 h 10 min in all", the longest first.
static std::vector<std::string> lost(const CamNvrReport& r, bool blind, uint32_t leastS) {
  std::vector<const CamNvrChannelStats*> by;
  for (const CamNvrChannelStats& c : r.stats->channels)
    if ((blind ? c.blindCount : c.lossCount) && (blind ? c.blindS : c.lossS) >= leastS) by.push_back(&c);
  std::stable_sort(by.begin(), by.end(), [&](const CamNvrChannelStats* a, const CamNvrChannelStats* b) {
    return (blind ? a->blindS : a->lossS) > (blind ? b->blindS : b->lossS);
  });
  std::vector<std::string> out;
  for (const CamNvrChannelStats* c : by) {
    uint32_t n = blind ? c->blindCount : c->lossCount;
    out.push_back(camCount(n, "{0}, {1} time, {2} in all", "{0}, {1} times, {2} in all",
                           {r.nameOf(c->channel), std::to_string(n), camDurationText(blind ? c->blindS : c->lossS)}));
  }
  return some(out);
}

// What is wrong now and over the span, for both messages; lossLeastS: video lost for less than that in all is left out.
static std::vector<std::string> wrong(const CamNvrReport& r, uint32_t lossLeastS) {
  const CamNvrStats& s = *r.stats;
  std::vector<std::string> parts;
  if (s.storageRead && !s.disks) parts.push_back(camText("No disk, so it records nothing"));
  if (s.diskErrors) parts.push_back(camText("Its disk reports an error"));
  if (s.stateRead) {
    std::vector<std::string> off, dark;
    for (int c : r.cameras)
      if (std::find(s.recording.begin(), s.recording.end(), c) == s.recording.end()) off.push_back(r.nameOf(c));
    for (int c : s.lossNow) dark.push_back(r.nameOf(c));
    if (!off.empty()) parts.push_back(camText("Not recording: {0}", {joined(some(off))}));
    if (!dark.empty()) parts.push_back(camText("No video now: {0}", {joined(some(dark))}));
  }
  std::vector<std::string> loss = lost(r, false, lossLeastS), blind = lost(r, true, 0);
  if (!loss.empty()) parts.push_back(listed("Video lost: {0}", loss));
  if (!blind.empty()) parts.push_back(listed("Covered: {0}", blind));
  if (s.restarts) parts.push_back(camCount(s.restarts, "Restarted {0} time", "Restarted {0} times"));
  if (s.diskCleared) parts.push_back(camText("Its disk was cleared"));
  return parts;
}

static std::string notRead(const CamNvrReport& r) { return HEAD + camText("The NVR could not be read: {0}", {camText(r.why.c_str())}); }

std::string camNvrDailyText(const CamNvrReport& r) {
  if (!r.why.empty() || !r.stats) return notRead(r);
  std::vector<std::string> parts = wrong(r, 600);
  if (r.stats->logCut) parts.push_back(camText("Its log was too long to read whole"));
  return parts.empty() ? HEAD + std::string(camText("NVR: no problems")) : HEAD + std::string(camText("NVR")) + lines(parts);
}

std::string camNvrWeeklyText(const CamNvrReport& r) {
  if (!r.why.empty() || !r.stats) return notRead(r);
  const CamNvrStats& s = *r.stats;
  std::vector<std::string> parts;
  if (s.storageRead && s.totalMb > 0) {
    std::string disk = camText("Disk {0}% free", {std::to_string((int)(s.freeMb * 100 / s.totalMb))});
    if (s.oldest && s.to > s.oldest)
      disk += ", " + camCount((long long)((s.to - s.oldest) / 86400), "recordings for the last {0} day", "recordings for the last {0} days");
    parts.push_back(disk);
  }
  std::vector<std::string> problems = wrong(r, 0);
  parts.insert(parts.end(), problems.begin(), problems.end());
  std::vector<const CamNvrChannelStats*> busy;
  for (const CamNvrChannelStats& c : s.channels)
    if (c.motionCount && c.channel != r.hubChannel) busy.push_back(&c);
  std::stable_sort(busy.begin(), busy.end(),
                   [](const CamNvrChannelStats* a, const CamNvrChannelStats* b) { return a->motionCount > b->motionCount; });
  std::vector<std::string> motion;
  for (const CamNvrChannelStats* c : busy) motion.push_back(r.nameOf(c->channel) + " (" + std::to_string(c->motionCount) + ")");
  parts.push_back(motion.empty() ? std::string(camText("No motion logged by the cameras")) : camText("Motion: {0}", {joined(some(motion))}));
  if (s.logCut) parts.push_back(camText("Its log was too long to read whole"));
  return HEAD + std::string(camText("NVR")) + lines(parts);
}
