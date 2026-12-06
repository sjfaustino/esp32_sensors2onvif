#include "cam_cameras.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <map>
#include "cam_backup.h"
#include "cam_events.h"
#include "cam_hex.h"
#include "cam_json.h"
#include "cam_json_read.h"
#include "cam_number.h"
#include "cam_sensors.h"
#include "cam_web_checks.h"

const char CamCameras::FILE[] = "cameras.txt";
static const uint32_t NVR_WAIT_MS = 10000;
static const char SOAP_TYPE[] = "application/soap+xml; charset=utf-8";

// ---- the file: "nvr.user=", "nvr.password=", and each camera's "<channel>.<field>=", each value %-escaped ----

static bool readText(const std::string& text, std::vector<CamCamera>& cameras, std::string& user, std::string& password, int& hub) {
  std::map<int, CamCamera> by;
  bool ok = camKeyLines(text, [&](const std::string& key, const std::string& raw) {
    std::string value;
    if (!camBackupUnescape(raw, value)) return false;
    if (key == "nvr.user") {
      user = value;
      return true;
    }
    if (key == "nvr.password") {
      password = value;
      return true;
    }
    if (key == "nvr.hub") return camNumber(value, hub) && hub >= 0 && hub <= 64;
    size_t dot = key.find('.');
    int channel = 0;
    if (dot == std::string::npos || !camNumber(key.substr(0, dot), channel) || channel < 1 || channel > 64) return false;
    CamCamera& c = by[channel];
    c.channel = channel;
    std::string field = key.substr(dot + 1);
    uint16_t port = 0;
    if (field == "name")
      c.name = value;
    else if (field == "ip")
      c.ip = value;
    else if (field == "port" && camNumber(value, port))
      c.port = port;
    else if (field == "protocol")
      c.protocol = value;
    else if (field == "user")
      c.user = value;
    else if (field == "password")
      c.password = value;
    else if (field == "picture")
      c.picture = value;
    else if (field == "subpicture")
      c.pictureSub = value;
    else if (field == "mainsize")
      c.mainSize = value;
    else if (field == "subsize")
      c.subSize = value;
    else
      return false;
    return true;
  });
  if (!ok) return false;
  cameras.clear();
  for (auto& kv : by) cameras.push_back(kv.second);
  return true;
}

std::string CamCameras::fileText() const {
  std::string out = "nvr.user=" + camBackupEscape(nvrUser_) + "\nnvr.password=" + camBackupEscape(nvrPassword_) + "\n";
  if (hubChannel_) out += "nvr.hub=" + std::to_string(hubChannel_) + "\n";
  for (const CamCamera& c : cameras_) {
    std::string n = std::to_string(c.channel) + ".";
    out += n + "name=" + camBackupEscape(c.name) + "\n" + n + "ip=" + camBackupEscape(c.ip) + "\n" + n + "port=" + std::to_string(c.port) + "\n";
    out += n + "protocol=" + camBackupEscape(c.protocol) + "\n" + n + "user=" + camBackupEscape(c.user) + "\n";
    out += n + "password=" + camBackupEscape(c.password) + "\n";
    if (!c.picture.empty()) out += n + "picture=" + camBackupEscape(c.picture) + "\n";
    if (!c.pictureSub.empty()) out += n + "subpicture=" + camBackupEscape(c.pictureSub) + "\n";
    if (!c.mainSize.empty()) out += n + "mainsize=" + camBackupEscape(c.mainSize) + "\n";
    if (!c.subSize.empty()) out += n + "subsize=" + camBackupEscape(c.subSize) + "\n";
  }
  return out;
}

void CamCameras::begin() {
  std::string text;
  if (storage_.readFile(FILE, text, 32768)) readText(text, cameras_, nvrUser_, nvrPassword_, hubChannel_);
}

bool CamCameras::save() {
  std::string text = fileText();
  return storage_.writeFile(FILE, text.data(), text.size());
}

bool CamCameras::restore(const std::string& text) {
  std::vector<CamCamera> cameras;
  std::string user = "admin", password;
  int hub = 0;
  if (!readText(text, cameras, user, password, hub)) return false;
  cameras_.swap(cameras);
  nvrUser_ = user;
  nvrPassword_ = password;
  hubChannel_ = hub;
  return save();
}

const CamCamera* CamCameras::find(int channel) const {
  for (const CamCamera& c : cameras_)
    if (c.channel == channel) return &c;
  return nullptr;
}

std::string CamCameras::randomText(int bytes) {
  std::string out;
  for (int i = 0; i < bytes; i += 4) {
    uint32_t r = 0;
    chip_.random32(r);
    for (int k = 0; k < 4 && i + k < bytes; k++) out += (char)(r >> (8 * k));
  }
  return out;
}

void CamCameras::watch(fd_set& rd, fd_set& wr, int& maxFd) const {
  if (job_ == IMPORT || job_ == LOOK || job_ == STATS) x_.watch(rd, wr, maxFd);
  if (job_ == TEST || job_ == PHOTO) fetch_.watch(rd, wr, maxFd);
}

// ---- bringing the cameras in from the NVR ----

bool CamCameras::startImport(const std::string& nvrIp, const std::string& hubIp, const std::string& user, const std::string& password,
                             bool keepPassword, uint32_t now) {
  if (job_ != NONE) return false;
  hubIp_ = hubIp;
  nvrUser_ = user;
  if (!keepPassword) nvrPassword_ = password;
  importResult_ = "looking";
  job_ = IMPORT;
  if (!startNvr(nvrIp, now)) finishImport("the hub had no connection free; try again");
  return true;
}

bool CamCameras::startNvr(const std::string& nvrIp, uint32_t now) {
  std::string login;
  CamJson(login)
      .object()
      .str("EncryptType", "MD5")
      .str("LoginType", "DVRIP-Web")
      .str("PassWord", camNetIpHash(nvrPassword_))
      .str("UserName", nvrUser_)
      .end();
  session_ = 0;
  seq_ = 0;
  step_ = LOGIN;
  return x_.start(nvrIp, NVR_PORT, camNetIpMessage(0, 0, CAM_NETIP_LOGIN, login), now, NVR_WAIT_MS);
}

bool CamCameras::loggedIn(const CamJsonValue& answer) {
  long long ret = answer.get("Ret").number;
  if (ret != 100 && ret != 515) return false;
  sessionId_ = answer.get("SessionID").text;
  session_ = (uint32_t)strtoul(sessionId_.c_str(), nullptr, 16);
  return true;
}

void CamCameras::finishImport(const std::string& result) {
  x_.close();
  std::string().swap(devices_);
  importResult_ = result;
  job_ = NONE;
}

// Login, then the cameras, then their names, each answered before the next is asked, on one connection.
void CamCameras::importStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = x_.fd();
  CamExchange::State s = x_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now, camNetIpComplete);
  if (s == CamExchange::FAILED) {
    if (step_ == TITLES) {
      importDone("");  // the names are a nicety: each camera is named for its channel instead
      return;
    }
    finishImport(step_ == LOGIN ? "could not reach the NVR" : "the NVR stopped answering");
    return;
  }
  if (s != CamExchange::DONE) return;
  uint16_t id = 0;
  std::string json;
  CamJsonValue v;
  camNetIpRead(x_.answer(), id, json);
  camJsonParse(json, v);
  std::string ask;
  uint16_t read = CAM_NETIP_CONFIG_GET;
  if (step_ == LOGIN) {
    if (!loggedIn(v)) {
      finishImport("the NVR refused the login: check its user and password");
      return;
    }
    CamJson(ask).object().str("Name", "NetWork.RemoteDeviceV3").str("SessionID", sessionId_).end();
    step_ = DEVICES;
  } else if (step_ == DEVICES) {
    devices_.swap(json);
    CamJson(ask).object().str("Name", "ChannelTitle").str("SessionID", sessionId_).end();
    read = CAM_NETIP_TITLES_GET;  // measured: the NVR refuses ChannelTitle by 1042 (Ret 607), and gives it by 1048
    step_ = TITLES;
  } else {
    importDone(json);
    return;
  }
  x_.again(camNetIpMessage(session_, ++seq_, read, ask), now, NVR_WAIT_MS);
}

void CamCameras::importDone(const std::string& titles) {
  std::vector<CamNvrCamera> found;
  if (!camNvrCameras(devices_, titles, found)) {
    finishImport("the NVR's answer could not be read");
    return;
  }
  std::vector<CamCamera> next;
  hubChannel_ = 0;
  for (const CamNvrCamera& f : found) {
    if (f.ip == hubIp_) {
      hubChannel_ = f.channel;  // the Timeline reads the NVR's log of the hub's alerts by it
      continue;
    }
    CamCamera c;
    c.channel = f.channel;
    c.name = f.name;
    c.ip = f.ip;
    c.port = f.port;
    c.protocol = f.protocol;
    c.user = f.user;
    c.password = f.password;
    const CamCamera* old = find(f.channel);
    if (old && old->ip == f.ip && old->port == f.port) {  // the same camera: its addresses still hold
      c.picture = old->picture;
      c.pictureSub = old->pictureSub;
      c.mainSize = old->mainSize;
      c.subSize = old->subSize;
    }
    next.push_back(c);
  }
  cameras_.swap(next);
  found_ = (int)cameras_.size();
  finishImport(save() ? "found" : "found the cameras, but could not save them; storage may be full");
}

// ---- what the NVR has over a span, for the Timeline ----

bool CamCameras::startNvrLook(const std::string& nvrIp, time_t from, time_t to, const std::vector<int>& channels, uint32_t now) {
  if (job_ != NONE) return false;
  look_ = Look();
  look_.from = from;
  look_.to = to;
  look_.channels = channels;
  look_.result = "looking";
  job_ = LOOK;
  if (!startNvr(nvrIp, now)) finishLook("the hub had no connection free; try again");
  return true;
}

void CamCameras::finishLook(const std::string& result) {
  x_.close();
  look_.result = result;
  job_ = NONE;
}

std::string CamCameras::lookAsk() const {
  // A minute either side, so a recording or a motion entry around an activation at the span's edge still comes.
  std::string begin = camNvrTimeText(look_.from - 60 - (time_t)look_.offset), end = camNvrTimeText(look_.to + 60 - (time_t)look_.offset);
  std::string ask;
  CamJson j(ask);
  if (step_ == CLOCK) {
    j.object().str("Name", "OPTimeQuery");
  } else if (step_ == RECORDINGS) {
    j.object().str("Name", "OPFileQuery").object("OPFileQuery").str("BeginTime", begin).str("EndTime", end);
    j.num("Channel", look_.channels[look_.next] - 1).str("DriverTypeMask", "0x0000FFFF").str("Event", "*");
    j.str("StreamType", "0x00000000").str("Type", "h264").end();
  } else {
    j.object().str("Name", "OPLogQuery").object("OPLogQuery").str("BeginTime", begin).str("EndTime", end);
    j.num("LogPosition", look_.logLast + 1).str("Type", "LogAll").end();
  }
  j.str("SessionID", sessionId_).end();
  return ask;
}

// Login, then the NVR's clock, then each channel's recordings, then its log a page at a time, on one connection.
void CamCameras::lookStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = x_.fd();
  CamExchange::State s = x_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now, camNetIpComplete);
  if (s == CamExchange::FAILED) {
    finishLook(step_ == LOGIN ? "could not reach the NVR" : "the NVR stopped answering");
    return;
  }
  if (s != CamExchange::DONE) return;
  uint16_t id = 0;
  std::string json;
  CamJsonValue v;
  camNetIpRead(x_.answer(), id, json);
  if (step_ == LOGIN) {
    camJsonParse(json, v);
    if (!loggedIn(v)) {
      finishLook("the NVR refused the login: bring the cameras in again with its user and password");
      return;
    }
    step_ = CLOCK;
  } else if (step_ == CLOCK) {
    camJsonParse(json, v);
    time_t nvr = 0, hub = chip_.wallTime();
    if (!camNvrTimeRead(v.get("OPTimeQuery").text, nvr)) {
      finishLook("the NVR's answer could not be read");
      return;
    }
    if (hub < CAM_CLOCK_VALID_AFTER) {
      finishLook("the hub's clock is not set yet");
      return;
    }
    look_.offset = (long long)hub - (long long)nvr;
    step_ = look_.channels.empty() ? LOG : RECORDINGS;
  } else if (step_ == RECORDINGS) {
    std::vector<CamNvrRecording> found;
    if (!camNvrRecordings(json, found)) {
      finishLook("the NVR's answer could not be read");
      return;
    }
    for (const CamNvrRecording& r : found) look_.recordings.push_back({look_.channels[look_.next], r});
    if (++look_.next >= look_.channels.size()) step_ = LOG;
  } else {
    size_t entries = 0;
    if (!camNvrLog(json, look_.motion, entries, look_.logLast)) {
      finishLook("the NVR's answer could not be read");
      return;
    }
    bool full = entries >= 128;
    if (!full || ++look_.logPages >= LOOK_LOG_PAGES) {
      look_.logCut = full;
      finishLook("found");
      return;
    }
  }
  uint16_t ask = step_ == CLOCK ? CAM_NETIP_TIME_GET : step_ == RECORDINGS ? CAM_NETIP_FILES_GET : CAM_NETIP_LOG_GET;
  x_.again(camNetIpMessage(session_, ++seq_, ask, lookAsk()), now, NVR_WAIT_MS);
}

// ---- the NVR's week, for the daily check and the weekly summary ----

bool CamCameras::startNvrStats(const std::string& nvrIp, time_t from, time_t to, uint32_t now) {
  if (job_ != NONE) return false;
  stats_ = CamNvrStats();
  statsFrom_ = from;
  statsTo_ = to;
  statsOffset_ = 0;
  statsLast_ = -1;
  statsPages_ = 0;
  statsDoubt_ = 0;
  statsResult_ = "looking";
  job_ = STATS;
  if (!startNvr(nvrIp, now)) finishStats("the hub had no connection free; try again");
  return true;
}

void CamCameras::finishStats(const std::string& result) {
  x_.close();
  if (result == "found") camNvrStatsEnd(stats_);
  statsResult_ = result;
  job_ = NONE;
}

std::string CamCameras::statsAsk() const {
  std::string ask;
  CamJson j(ask);
  if (step_ == CLOCK) {
    j.object().str("Name", "OPTimeQuery");
  } else if (step_ == RECORDINGS) {
    const CamNvrDoubt& d = stats_.doubts[statsDoubt_];
    j.object().str("Name", "OPFileQuery").object("OPFileQuery").str("BeginTime", camNvrTimeText(d.lost)).str("EndTime", camNvrTimeText(d.again));
    j.num("Channel", d.channel - 1).str("DriverTypeMask", "0x0000FFFF").str("Event", "*").str("StreamType", "0x00000000").str("Type", "h264").end();
  } else if (step_ == LOG) {
    j.object().str("Name", "OPLogQuery").object("OPLogQuery").str("BeginTime", camNvrTimeText(stats_.from));
    j.str("EndTime", camNvrTimeText(stats_.to)).num("LogPosition", statsLast_ + 1).str("Type", "LogAll").end();  // measured: no other type gives any
  } else {
    j.object().str("Name", step_ == STORAGE ? "StorageInfo" : "WorkState");
  }
  j.str("SessionID", sessionId_).end();
  return ask;
}

// Login, the NVR's clock, its log a page at a time, its disk, then its channels' state, on one connection.
void CamCameras::statsStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = x_.fd();
  CamExchange::State s = x_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now, camNetIpComplete);
  if (s == CamExchange::FAILED) {
    if (step_ == LOGIN)
      finishStats("could not reach the NVR");
    else
      finishStats("the NVR stopped answering");
    return;
  }
  if (s != CamExchange::DONE) return;
  uint16_t id = 0;
  std::string json;
  CamJsonValue v;
  camNetIpRead(x_.answer(), id, json);
  if (step_ == LOGIN) {
    camJsonParse(json, v);
    if (!loggedIn(v)) {
      finishStats("the NVR refused the login: bring the cameras in again with its user and password");
      return;
    }
    step_ = CLOCK;
  } else if (step_ == CLOCK) {
    camJsonParse(json, v);
    time_t nvr = 0, hub = chip_.wallTime();
    if (!camNvrTimeRead(v.get("OPTimeQuery").text, nvr)) {
      finishStats("the NVR's answer could not be read");
      return;
    }
    if (hub < CAM_CLOCK_VALID_AFTER) {
      finishStats("the hub's clock is not set yet");
      return;
    }
    statsOffset_ = (long long)hub - (long long)nvr;
    stats_.from = statsFrom_ - (time_t)statsOffset_;
    stats_.to = statsTo_ - (time_t)statsOffset_;
    step_ = LOG;
  } else if (step_ == LOG) {
    size_t entries = 0;
    if (!camNvrLogStats(json, stats_, entries, statsLast_)) {
      finishStats("the NVR's answer could not be read");
      return;
    }
    bool full = entries >= 128;
    if (!full || ++statsPages_ >= STATS_LOG_PAGES) {
      stats_.logCut = full;
      step_ = stats_.doubts.empty() ? STORAGE : RECORDINGS;
    }
  } else if (step_ == RECORDINGS) {
    std::vector<CamNvrRecording> found;
    if (!camNvrRecordings(json, found)) {
      finishStats("the NVR's answer could not be read");
      return;
    }
    camNvrStatsBack(stats_, stats_.doubts[statsDoubt_], found);
    if (++statsDoubt_ >= stats_.doubts.size()) step_ = STORAGE;
  } else if (step_ == STORAGE) {
    if (!camNvrStorage(json, stats_)) {
      finishStats("the NVR's answer could not be read");
      return;
    }
    step_ = WORK_STATE;
  } else {
    if (!camNvrWorkState(json, stats_)) {
      finishStats("the NVR's answer could not be read");
      return;
    }
    finishStats("found");
    return;
  }
  uint16_t ask = step_ == CLOCK        ? CAM_NETIP_TIME_GET
                 : step_ == LOG        ? CAM_NETIP_LOG_GET
                 : step_ == RECORDINGS ? CAM_NETIP_FILES_GET
                                       : CAM_NETIP_INFO_GET;
  x_.again(camNetIpMessage(session_, ++seq_, ask, statsAsk()), now, NVR_WAIT_MS);
}

std::string CamCameras::nvrLookJson() const {
  std::string out;
  CamJson j(out);
  time_t off = (time_t)look_.offset;
  j.object().str("state", look_.result).num("hubChannel", hubChannel_).flag("busy", job_ != NONE);
  j.str("from", look_.from > 0, iso(look_.from)).str("to", look_.to > 0, iso(look_.to)).flag("logCut", look_.logCut);
  j.num("clockOffset", look_.result == "found", look_.offset).array("recordings");
  for (const auto& r : look_.recordings)
    j.object()
        .num("channel", r.first)
        .str("begin", iso(r.second.begin + off))
        .str("end", iso(r.second.end + off))
        .flag("motion", r.second.motion)
        .end();
  j.end().array("motion");
  for (const CamNvrMotion& m : look_.motion) j.object().num("channel", m.channel).str("at", iso(m.at + off)).flag("start", m.start).end();
  j.end().end().finish();
  return out;
}

// ---- finding a camera's picture ----

// %-escaped, for a login in an address's query, as some makes take it there.
static std::string queryText(const std::string& s) {
  std::string out;
  char hex[4];
  for (unsigned char ch : s) {
    if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') {
      out += (char)ch;
    } else {
      snprintf(hex, sizeof(hex), "%%%02X", ch);
      out += hex;
    }
  }
  return out;
}

bool CamCameras::startSoap(const std::string& url, const std::string& body, bool login, uint32_t now) {
  HttpUrl u;
  uint32_t ip = 0;
  if (!parseHttpUrl(url, u) || !parseIpv4(u.host, ip)) return false;
  const CamCamera* c = find(testing_);
  std::string envelope =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
      "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\" xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\">";
  if (login && c) envelope += camWsseHeader(c->user, c->password, randomText(16), iso(chip_.wallTime()));
  envelope += "<s:Body>" + body + "</s:Body></s:Envelope>";
  return fetch_.start(u, "", "", envelope, SOAP_TYPE, "", now);
}

bool CamCameras::startTest(int channel, uint32_t now) {
  const CamCamera* c = find(channel);
  if (job_ != NONE || !c) return false;
  job_ = TEST;
  testing_ = channel;
  step_ = CAPABILITIES;  // so the addresses to try are made afresh, whichever way the test starts
  candidates_.clear();
  profiles_.clear();
  deadPorts_.clear();
  media_.clear();
  tried_ = 0;
  largest_ = smallest_ = Found();
  for (CamCamera& k : cameras_)
    if (k.channel == channel) k.result = "testing";
  if (c->protocol == "ONVIF") {
    step_ = CAPABILITIES;
    std::string url = "http://" + c->ip + ":" + std::to_string(c->port) + "/onvif/device_service";
    // With the login: some answer even this only with it (measured: the NVR's channel 6, a GoAhead camera).
    if (startSoap(url, "<tds:GetCapabilities><tds:Category>Media</tds:Category></tds:GetCapabilities>", true, now)) return true;
  }
  nextCandidate(now);
  return true;
}

// The addresses each make usually gives its picture at, on the camera's ports, after ONVIF's own, if it gave one.
static void knownAddresses(const CamCamera& c, std::vector<std::string>& out) {
  std::vector<uint16_t> ports;
  for (uint16_t p : {c.protocol == "ONVIF" ? c.port : (uint16_t)0, (uint16_t)80, (uint16_t)81}) {
    bool have = !p;
    for (uint16_t q : ports) have = have || q == p;
    if (!have) ports.push_back(p);
  }
  std::string u = queryText(c.user), pw = queryText(c.password);
  for (uint16_t p : ports) {
    std::string base = "http://" + c.ip + ":" + std::to_string(p);
    out.push_back(base + "/cgi-bin/snapshot.cgi");                                                 // Dahua, and many others
    out.push_back(base + "/ISAPI/Streaming/channels/101/picture");                                 // Hikvision, main stream
    out.push_back(base + "/ISAPI/Streaming/channels/102/picture");                                 // and sub-stream
    out.push_back(base + "/snapshot.cgi?user=" + u + "&pwd=" + pw);                                // Vstarcam, Foscam
    out.push_back(base + "/webcapture.jpg?command=snap&channel=1&user=" + u + "&password=" + pw);  // Xiongmai
    out.push_back(base + "/snapshot.jpg");
    out.push_back(base + "/snapshot.cgi");    // GoAhead cameras (measured: the NVR's channel 6, on port 81)
    out.push_back(base + "/tmpfs/snap.jpg");  // HiSilicon ones, many GoAhead among them: main stream
    out.push_back(base + "/tmpfs/auto.jpg");  // and sub-stream
  }
}

void CamCameras::nextCandidate(uint32_t now) {
  const CamCamera* c = find(testing_);
  if (!c) {
    finishTest("no such camera");
    return;
  }
  if (step_ != PICTURE) {  // the first time: after ONVIF's, the addresses it had, then each make's
    addCandidate(c->picture);
    addCandidate(c->pictureSub);
    std::vector<std::string> known;
    knownAddresses(*c, known);
    for (const std::string& k : known) addCandidate(k);
    step_ = PICTURE;
  }
  while (!candidates_.empty()) {
    std::string url = candidates_.front();
    HttpUrl u;
    uint32_t ip = 0;
    bool dead = false;
    if (parseHttpUrl(url, u))
      for (const std::string& d : deadPorts_) dead = dead || d == u.host + ":" + std::to_string(u.port);
    if (!dead && parseHttpUrl(url, u) && parseIpv4(u.host, ip) &&
        fetch_.start(u, c->user, c->password, "", "", camHex((const uint8_t*)randomText(8).data(), 8), now))
      return;
    candidates_.erase(candidates_.begin());
  }
  if (largest_.pixels < 0) {
    finishTest("no picture address answered: this camera may give none");
    return;
  }
  for (CamCamera& k : cameras_)
    if (k.channel == testing_) {
      k.picture = largest_.url;
      k.mainSize = largest_.size;
      bool one = smallest_.url == largest_.url || smallest_.pixels == largest_.pixels;  // one size: no sub-stream to choose
      k.pictureSub = one ? std::string() : smallest_.url;
      k.subSize = one ? std::string() : smallest_.size;
    }
  finishTest(save() ? "found" : "found, but could not save its address; storage may be full");
}

void CamCameras::addCandidate(const std::string& url) {
  if (url.empty() || candidates_.size() + tried_ >= CANDIDATES_MOST) return;
  for (const std::string& k : candidates_)
    if (k == url) return;
  candidates_.push_back(url);
}

void CamCameras::nextSnapshotUri(uint32_t now) {
  while (!profiles_.empty()) {
    std::string token = profiles_.front();
    profiles_.erase(profiles_.begin());
    if (startSoap(media_, "<trt:GetSnapshotUri><trt:ProfileToken>" + token + "</trt:ProfileToken></trt:GetSnapshotUri>", true, now)) return;
  }
  nextCandidate(now);
}

// ONVIF's questions, then each picture address in turn, each one tried: the largest picture is the main stream's.
void CamCameras::testStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = fetch_.fd();
  if (!fetch_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now)) return;
  std::string& body = fetch_.body();
  bool ok = fetch_.status() == 200;
  if (step_ == CAPABILITIES) {
    media_ = ok ? camOnvifMediaAddress(body) : std::string();
    const CamCamera* c = find(testing_);
    if (media_.empty() && c)  // many answer every service at the device's own address
      media_ = "http://" + c->ip + ":" + std::to_string(c->port) + "/onvif/device_service";
    step_ = PROFILES;
    if (media_.empty() || !startSoap(media_, "<trt:GetProfiles/>", true, now)) nextCandidate(now);
    return;
  }
  if (step_ == PROFILES) {
    profiles_.clear();
    for (const std::string& token : ok ? camOnvifProfiles(body, PROFILES_MOST) : std::vector<std::string>()) {
      bool plain = !token.empty() && token.size() <= 64;  // written into the next request, so nothing that could change it
      for (char ch : token) plain = plain && (isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == '.');
      if (plain) profiles_.push_back(token);
    }
    step_ = SNAPSHOT_URI;
    nextSnapshotUri(now);
    return;
  }
  if (step_ == SNAPSHOT_URI) {
    if (ok) addCandidate(camOnvifSnapshotUri(body));  // first, before each make's usual ones
    nextSnapshotUri(now);
    return;
  }
  std::string tried = candidates_.empty() ? std::string() : candidates_.front();
  if (!candidates_.empty()) candidates_.erase(candidates_.begin());
  tried_++;
  HttpUrl u;
  if (fetch_.status() == 0 && std::string(fetch_.why()) == "could not connect" && parseHttpUrl(tried, u))
    deadPorts_.push_back(u.host + ":" + std::to_string(u.port));
  bool jpeg = ok && body.size() > 3 && (uint8_t)body[0] == 0xFF && (uint8_t)body[1] == 0xD8 && (uint8_t)body[2] == 0xFF;
  if (jpeg) {  // each address is tried, as a camera gives its streams' pictures at different ones
    int w = 0, h = 0;
    Found f;
    f.url = tried;
    f.pixels = camJpegSize(body, w, h) ? (long long)w * h : 0;
    if (f.pixels) f.size = std::to_string(w) + "x" + std::to_string(h);
    if (f.pixels > largest_.pixels) {
      largest_ = f;
      picture_.swap(body);  // the page shows the largest
      pictureChannel_ = testing_;
    }
    if (smallest_.pixels < 0 || f.pixels < smallest_.pixels) smallest_ = f;
  }
  std::string().swap(body);
  nextCandidate(now);
}

void CamCameras::finishTest(const std::string& result) {
  for (CamCamera& k : cameras_)
    if (k.channel == testing_) k.result = result;
  candidates_.clear();
  job_ = NONE;
}

// ---- each pass ----

// ---- a photo with an alert ----

bool CamCameras::photo(const std::string& camera, const std::string& caption, bool sub, uint32_t now) {
  const CamCamera* c = nullptr;
  for (const CamCamera& k : cameras_)
    if (k.name == camera && !k.picture.empty()) c = &k;
  if (!c || photos_.size() >= PHOTOS_WAITING) return false;
  for (Asked& a : asked_) {
    if (a.channel != c->channel) continue;
    if (now - a.at < PHOTO_GAP_MS) return false;  // one already shows what this alert would
    a.at = now;
    photos_.push_back({c->channel, caption, sub, 0, now});
    return true;
  }
  asked_.push_back({c->channel, now});
  photos_.push_back({c->channel, caption, sub, 0, now});
  return true;
}

void CamCameras::nextPhoto(uint32_t now) {
  while (job_ == NONE && !photos_.empty()) {
    size_t i = 0;  // the first due: one to try again waits its time
    while (i < photos_.size() && (int32_t)(now - photos_[i].after) < 0) i++;
    if (i == photos_.size()) return;
    Photo p = photos_[i];
    photos_.erase(photos_.begin() + (std::ptrdiff_t)i);
    const CamCamera* c = find(p.channel);
    HttpUrl u;
    uint32_t ip = 0;
    if (!c || c->picture.empty() || !parseHttpUrl(c->address(p.sub), u) || !parseIpv4(u.host, ip)) continue;
    if (!fetch_.start(u, c->user, c->password, "", "", camHex((const uint8_t*)randomText(8).data(), 8), now)) {
      photos_.insert(photos_.begin(), p);  // no socket free: on a later pass
      return;
    }
    job_ = PHOTO;
    testing_ = p.channel;
    photoCaption_ = p.caption;
    photo_ = p;
  }
}

void CamCameras::photoStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = fetch_.fd();
  if (!fetch_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now)) return;
  std::string& body = fetch_.body();
  bool jpeg = fetch_.status() == 200 && body.size() > 3 && (uint8_t)body[0] == 0xFF && (uint8_t)body[1] == 0xD8 && (uint8_t)body[2] == 0xFF;
  job_ = NONE;
  if (!jpeg) {
    if (fetch_.status())
      photoFailed("the camera did not give a picture", now);
    else
      photoFailed("could not reach the camera", now);
    return;
  }
  photoResult_ = "sent";
  if (onPhoto) onPhoto(photoCaption_, body);
  picture_.swap(body);  // the page shows it too, as the last picture
  pictureChannel_ = testing_;
  std::string().swap(body);
}

// Tried again a little later, as a camera can drop off the network for moments; after the last try, counted for the
// daily check.
void CamCameras::photoFailed(const std::string& why, uint32_t now) {
  photoResult_ = why;
  if (photo_.tries + 1 < PHOTO_TRIES && photos_.size() < PHOTOS_WAITING) {
    Photo again = photo_;
    again.tries++;
    again.after = now + PHOTO_RETRY_MS;
    photos_.push_back(again);
    return;
  }
  for (PhotoFailure& f : photoFailures_)
    if (f.channel == photo_.channel) {
      f.count++;
      f.why = why;
      return;
    }
  if (photoFailures_.size() >= 32) return;  // more cameras than an NVR has
  PhotoFailure f;
  f.channel = photo_.channel;
  f.count = 1;
  f.why = why;
  photoFailures_.push_back(f);
}

void CamCameras::service(fd_set& rd, fd_set& wr, uint32_t now) {
  if (job_ == NONE) nextPhoto(now);
  if (job_ == IMPORT)
    importStep(rd, wr, now);
  else if (job_ == TEST)
    testStep(rd, wr, now);
  else if (job_ == PHOTO)
    photoStep(rd, wr, now);
  else if (job_ == LOOK)
    lookStep(rd, wr, now);
  else if (job_ == STATS)
    statsStep(rd, wr, now);
}

std::string CamCameras::pageJson() const {
  std::string out;
  CamJson j(out);
  j.object().str("nvrUser", nvrUser_).flag("nvrPassword", !nvrPassword_.empty()).flag("busy", job_ != NONE).num("hubChannel", hubChannel_);
  j.num("testing", job_ == TEST ? testing_ : 0).str("import", importResult_).num("found", found_).str("photo", photoResult_);
  j.num("pictureChannel", picture_.empty() ? 0 : pictureChannel_).num("pictureSize", (long long)picture_.size()).array("cameras");
  for (const CamCamera& c : cameras_) {
    j.object().num("channel", c.channel).str("name", c.name).str("ip", c.ip).num("port", c.port).str("protocol", c.protocol);
    j.flag("login", !c.user.empty()).flag("picture", !c.picture.empty()).str("result", c.result);
    j.str("mainSize", c.mainSize).flag("subStream", !c.pictureSub.empty()).str("subSize", c.subSize).end();
  }
  j.end().end().finish();
  return out;
}
