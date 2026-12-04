#include "cam_cameras.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <map>
#include "cam_backup.h"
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

static bool readText(const std::string& text, std::vector<CamCamera>& cameras, std::string& user, std::string& password) {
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
  for (const CamCamera& c : cameras_) {
    std::string n = std::to_string(c.channel) + ".";
    out += n + "name=" + camBackupEscape(c.name) + "\n" + n + "ip=" + camBackupEscape(c.ip) + "\n" + n + "port=" + std::to_string(c.port) + "\n";
    out += n + "protocol=" + camBackupEscape(c.protocol) + "\n" + n + "user=" + camBackupEscape(c.user) + "\n";
    out += n + "password=" + camBackupEscape(c.password) + "\n";
    if (!c.picture.empty()) out += n + "picture=" + camBackupEscape(c.picture) + "\n";
  }
  return out;
}

void CamCameras::begin() {
  std::string text;
  if (storage_.readFile(FILE, text, 32768)) readText(text, cameras_, nvrUser_, nvrPassword_);
}

bool CamCameras::save() {
  std::string text = fileText();
  return storage_.writeFile(FILE, text.data(), text.size());
}

bool CamCameras::restore(const std::string& text) {
  std::vector<CamCamera> cameras;
  std::string user = "admin", password;
  if (!readText(text, cameras, user, password)) return false;
  cameras_.swap(cameras);
  nvrUser_ = user;
  nvrPassword_ = password;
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
  if (job_ == IMPORT) x_.watch(rd, wr, maxFd);
  if (job_ == TEST || job_ == PHOTO) fetch_.watch(rd, wr, maxFd);
}

// ---- bringing the cameras in from the NVR ----

bool CamCameras::startImport(const std::string& nvrIp, const std::string& hubIp, const std::string& user, const std::string& password,
                             bool keepPassword, uint32_t now) {
  if (job_ != NONE) return false;
  hubIp_ = hubIp;
  nvrUser_ = user;
  if (!keepPassword) nvrPassword_ = password;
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
  importResult_ = "looking";
  job_ = IMPORT;
  step_ = LOGIN;
  if (!x_.start(nvrIp, NVR_PORT, camNetIpMessage(0, 0, CAM_NETIP_LOGIN, login), now, NVR_WAIT_MS))
    finishImport("the hub had no connection free; try again");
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
    long long ret = v.get("Ret").number;
    if (ret != 100 && ret != 515) {
      finishImport("the NVR refused the login: check its user and password");
      return;
    }
    sessionId_ = v.get("SessionID").text;
    session_ = (uint32_t)strtoul(sessionId_.c_str(), nullptr, 16);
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
  for (const CamNvrCamera& f : found) {
    if (f.ip == hubIp_) continue;
    CamCamera c;
    c.channel = f.channel;
    c.name = f.name;
    c.ip = f.ip;
    c.port = f.port;
    c.protocol = f.protocol;
    c.user = f.user;
    c.password = f.password;
    const CamCamera* old = find(f.channel);
    if (old && old->ip == f.ip && old->port == f.port) c.picture = old->picture;  // the same camera: its address still holds
    next.push_back(c);
  }
  cameras_.swap(next);
  found_ = (int)cameras_.size();
  finishImport(save() ? "found" : "found the cameras, but could not save them; storage may be full");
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
  deadPorts_.clear();
  media_.clear();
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
    out.push_back(base + "/ISAPI/Streaming/channels/101/picture");                                 // Hikvision
    out.push_back(base + "/snapshot.cgi?user=" + u + "&pwd=" + pw);                                // Vstarcam, Foscam
    out.push_back(base + "/webcapture.jpg?command=snap&channel=1&user=" + u + "&password=" + pw);  // Xiongmai
    out.push_back(base + "/snapshot.jpg");
    out.push_back(base + "/snapshot.cgi");  // GoAhead cameras (measured: the NVR's channel 6, on port 81)
  }
}

void CamCameras::nextCandidate(uint32_t now) {
  const CamCamera* c = find(testing_);
  if (!c) {
    finishTest("no such camera");
    return;
  }
  if (step_ != PICTURE) {  // the first time: the address it worked at before, then ONVIF's, then each make's
    if (!c->picture.empty()) candidates_.insert(candidates_.begin(), c->picture);
    knownAddresses(*c, candidates_);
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
  finishTest("no picture address answered: this camera may give none");
}

// ONVIF's three questions, then each picture address in turn, until one gives a JPEG.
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
    std::string token = ok ? camOnvifFirstProfile(body) : std::string();
    bool plain = !token.empty() && token.size() <= 64;  // written into the next request, so nothing that could change it
    for (char ch : token) plain = plain && (isalnum((unsigned char)ch) || ch == '_' || ch == '-' || ch == '.');
    step_ = SNAPSHOT_URI;
    if (!plain || !startSoap(media_, "<trt:GetSnapshotUri><trt:ProfileToken>" + token + "</trt:ProfileToken></trt:GetSnapshotUri>", true, now))
      nextCandidate(now);
    return;
  }
  if (step_ == SNAPSHOT_URI) {
    std::string uri = ok ? camOnvifSnapshotUri(body) : std::string();
    if (!uri.empty()) candidates_.push_back(uri);  // first, before each make's usual ones
    nextCandidate(now);
    return;
  }
  std::string tried = candidates_.empty() ? std::string() : candidates_.front();
  if (!candidates_.empty()) candidates_.erase(candidates_.begin());
  HttpUrl u;
  if (fetch_.status() == 0 && std::string(fetch_.why()) == "could not connect" && parseHttpUrl(tried, u))
    deadPorts_.push_back(u.host + ":" + std::to_string(u.port));
  bool jpeg = ok && body.size() > 3 && (uint8_t)body[0] == 0xFF && (uint8_t)body[1] == 0xD8 && (uint8_t)body[2] == 0xFF;
  if (!jpeg) {
    nextCandidate(now);
    return;
  }
  picture_.swap(body);
  std::string().swap(body);
  pictureChannel_ = testing_;
  for (CamCamera& k : cameras_)
    if (k.channel == testing_) k.picture = tried;
  finishTest(save() ? "found" : "found, but could not save its address; storage may be full");
}

void CamCameras::finishTest(const std::string& result) {
  for (CamCamera& k : cameras_)
    if (k.channel == testing_) k.result = result;
  candidates_.clear();
  job_ = NONE;
}

// ---- each pass ----

// ---- a photo with an alert ----

bool CamCameras::photo(const std::string& camera, const std::string& caption, uint32_t now) {
  const CamCamera* c = nullptr;
  for (const CamCamera& k : cameras_)
    if (k.name == camera && !k.picture.empty()) c = &k;
  if (!c || photos_.size() >= PHOTOS_WAITING) return false;
  for (Asked& a : asked_) {
    if (a.channel != c->channel) continue;
    if (now - a.at < PHOTO_GAP_MS) return false;  // one already shows what this alert would
    a.at = now;
    photos_.push_back({c->channel, caption});
    return true;
  }
  asked_.push_back({c->channel, now});
  photos_.push_back({c->channel, caption});
  return true;
}

void CamCameras::nextPhoto(uint32_t now) {
  while (job_ == NONE && !photos_.empty()) {
    Photo p = photos_.front();
    photos_.erase(photos_.begin());
    const CamCamera* c = find(p.channel);
    HttpUrl u;
    uint32_t ip = 0;
    if (!c || c->picture.empty() || !parseHttpUrl(c->picture, u) || !parseIpv4(u.host, ip)) continue;
    if (!fetch_.start(u, c->user, c->password, "", "", camHex((const uint8_t*)randomText(8).data(), 8), now)) {
      photos_.insert(photos_.begin(), p);  // no socket free: on a later pass
      return;
    }
    job_ = PHOTO;
    testing_ = p.channel;
    photoCaption_ = p.caption;
  }
}

void CamCameras::photoStep(fd_set& rd, fd_set& wr, uint32_t now) {
  int fd = fetch_.fd();
  if (!fetch_.service(fd >= 0 && FD_ISSET(fd, &rd), fd >= 0 && FD_ISSET(fd, &wr), now)) return;
  std::string& body = fetch_.body();
  bool jpeg = fetch_.status() == 200 && body.size() > 3 && (uint8_t)body[0] == 0xFF && (uint8_t)body[1] == 0xD8 && (uint8_t)body[2] == 0xFF;
  job_ = NONE;
  if (!jpeg) {
    photoResult_ = fetch_.status() ? "the camera did not give a picture" : "could not reach the camera";
    return;
  }
  photoResult_ = "sent";
  if (onPhoto) onPhoto(photoCaption_, body);
  picture_.swap(body);  // the page shows it too, as the last picture
  pictureChannel_ = testing_;
  std::string().swap(body);
}

void CamCameras::service(fd_set& rd, fd_set& wr, uint32_t now) {
  if (job_ == NONE) nextPhoto(now);
  if (job_ == IMPORT)
    importStep(rd, wr, now);
  else if (job_ == TEST)
    testStep(rd, wr, now);
  else if (job_ == PHOTO)
    photoStep(rd, wr, now);
}

std::string CamCameras::pageJson() const {
  std::string out;
  CamJson j(out);
  j.object().str("nvrUser", nvrUser_).flag("nvrPassword", !nvrPassword_.empty()).flag("busy", job_ != NONE);
  j.num("testing", job_ == TEST ? testing_ : 0).str("import", importResult_).num("found", found_).str("photo", photoResult_);
  j.num("pictureChannel", picture_.empty() ? 0 : pictureChannel_).num("pictureSize", (long long)picture_.size()).array("cameras");
  for (const CamCamera& c : cameras_) {
    j.object().num("channel", c.channel).str("name", c.name).str("ip", c.ip).num("port", c.port).str("protocol", c.protocol);
    j.flag("login", !c.user.empty()).flag("picture", !c.picture.empty()).str("result", c.result).end();
  }
  j.end().end().finish();
  return out;
}
