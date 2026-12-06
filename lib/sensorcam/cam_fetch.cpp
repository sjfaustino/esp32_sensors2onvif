#include "cam_fetch.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cam_auth.h"
#include "cam_json_read.h"
#include "cam_number.h"
#include "cam_rtp.h"
#include "cam_web_checks.h"

// ---- one request and its answer ----

bool CamExchange::start(const std::string& ip, uint16_t port, std::string request, uint32_t now, uint32_t timeoutMs) {
  close();
  uint32_t addr = 0;
  if (!parseIpv4(ip, addr)) {
    fail("not an IPv4 address");
    return true;
  }
  int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  netNonblock(fd);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = htonl(addr);  // parseIpv4 gives it as a number, a.b.c.d as a << 24 | ...
  fd_ = fd;
  if (connect(fd, (sockaddr*)&to, sizeof(to)) != 0 && !netWouldBlock()) {
    fail("could not connect");
    return true;
  }
  out_.swap(request);
  outPos_ = 0;
  in_.clear();
  deadline_ = now + timeoutMs;
  state_ = CONNECTING;
  return true;
}

void CamExchange::again(std::string request, uint32_t now, uint32_t timeoutMs) {
  out_.swap(request);
  outPos_ = 0;
  in_.clear();
  state_ = SENDING;
  deadline_ = now + timeoutMs;
}

void CamExchange::watch(fd_set& rd, fd_set& wr, int& maxFd) const {
  if (state_ == CONNECTING || state_ == SENDING) netWatch(fd_, wr, maxFd);
  if (state_ == READING) netWatch(fd_, rd, maxFd);
}

void CamExchange::fail(const char* why) {
  close();
  why_ = why;
  state_ = FAILED;
}

void CamExchange::close() {
  if (fd_ >= 0) netClose(fd_);
  fd_ = -1;
  std::string().swap(out_);
  state_ = IDLE;
}

CamExchange::State CamExchange::service(bool readable, bool writable, uint32_t now, size_t (*complete)(const std::string&)) {
  if (state_ == CONNECTING && writable) {
    int err = 0;
    socklen_t len = sizeof(err);
    getsockopt(fd_, SOL_SOCKET, SO_ERROR, (char*)&err, &len);
    if (err) {
      fail("could not connect");
      return state_;
    }
    state_ = SENDING;
  }
  if (state_ == SENDING && writable) {
    int sent = (int)send(fd_, out_.data() + outPos_, (int)(out_.size() - outPos_), 0);
    if (sent < 0 && !netWouldBlock()) {
      fail("the connection failed");
      return state_;
    }
    if (sent > 0) outPos_ += (size_t)sent;
    if (outPos_ >= out_.size()) {
      std::string().swap(out_);
      state_ = READING;
    }
  }
  if (state_ == READING && readable) {
    char buf[1024];
    int got = (int)recv(fd_, buf, sizeof(buf), 0);
    if (got > 0) in_.append(buf, (size_t)got);
    bool closed = got == 0 || (got < 0 && !netWouldBlock());
    size_t whole = complete ? complete(in_) : 0;
    if (whole) {
      in_.resize(whole);
      state_ = DONE;
      return state_;
    }
    if (closed && !complete) {
      close();
      state_ = DONE;
      return state_;
    }
    if (closed) {
      fail("the connection closed before the answer was whole");
      return state_;
    }
    if (in_.size() > CamFetch::ANSWER_MOST) {
      fail("the answer is too large");
      return state_;
    }
  }
  if ((state_ == CONNECTING || state_ == SENDING || state_ == READING) && (int32_t)(now - deadline_) >= 0)
    fail(state_ == READING ? "no answer in time" : "could not connect");
  return state_;
}

// ---- logins ----

std::string camHttpAuthorization(const std::string& challenge, const std::string& method, const std::string& uri, const std::string& user,
                                 const std::string& password, const std::string& cnonce) {
  if (challenge.compare(0, 6, "Basic ") == 0 || challenge == "Basic") {
    std::string both = user + ":" + password;
    return "Basic " + base64((const uint8_t*)both.data(), both.size());
  }
  if (challenge.compare(0, 7, "Digest ") != 0) return std::string();
  // The header's parameters, as camAuthParam reads them after the scheme.
  std::string params = challenge.substr(7);
  std::string realm = camAuthParam(params, "realm"), nonce = camAuthParam(params, "nonce"), qop = camAuthParam(params, "qop"),
              opaque = camAuthParam(params, "opaque");
  bool withQop = qop.find("auth") != std::string::npos;
  std::string ha1 = camMd5Hex(user + ":" + realm + ":" + password), ha2 = camMd5Hex(method + ":" + uri);
  std::string response = withQop ? camMd5Hex(ha1 + ":" + nonce + ":00000001:" + cnonce + ":auth:" + ha2) : camMd5Hex(ha1 + ":" + nonce + ":" + ha2);
  std::string out = "Digest username=\"" + user + "\", realm=\"" + realm + "\", nonce=\"" + nonce + "\", uri=\"" + uri + "\", response=\"" +
                    response + "\", algorithm=MD5";
  if (withQop) out += ", qop=auth, nc=00000001, cnonce=\"" + cnonce + "\"";
  if (!opaque.empty()) out += ", opaque=\"" + opaque + "\"";
  return out;
}

std::string camWsseHeader(const std::string& user, const std::string& password, const std::string& nonce, const std::string& created) {
  std::string digest = camSha1(nonce + created + password);
  return "<s:Header><Security xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd\"><UsernameToken>"
         "<Username>" +
         user +
         "</Username><Password Type=\"http://docs.oasis-open.org/wss/2004/01/"
         "oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">" +
         base64((const uint8_t*)digest.data(), digest.size()) +
         "</Password><Nonce EncodingType=\"http://docs.oasis-open.org/wss/2004/01/"
         "oasis-200401-wss-soap-message-security-1.0#Base64Binary\">" +
         base64((const uint8_t*)nonce.data(), nonce.size()) +
         "</Nonce><Created xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd\">" + created +
         "</Created></UsernameToken></Security></s:Header>";
}

// ---- an HTTP request to a camera ----

std::string CamFetch::request(const std::string& authorization) const {
  std::string r = std::string(sendBody_.empty() ? "GET " : "POST ") + url_.path + " HTTP/1.0\r\nHost: " + url_.host + ":" +
                  std::to_string(url_.port) + "\r\nConnection: close\r\n";
  if (!authorization.empty()) r += "Authorization: " + authorization + "\r\n";
  if (!sendBody_.empty()) r += "Content-Type: " + sendType_ + "\r\nContent-Length: " + std::to_string(sendBody_.size()) + "\r\n";
  return r + "\r\n" + sendBody_;
}

bool CamFetch::start(const HttpUrl& url, const std::string& user, const std::string& password, const std::string& body, const std::string& type,
                     const std::string& cnonce, uint32_t now) {
  url_ = url;
  user_ = user;
  password_ = password;
  sendBody_ = body;
  sendType_ = type;
  cnonce_ = cnonce;
  body_.clear();
  type_.clear();
  status_ = 0;
  answered_ = false;
  why_ = "";
  started_ = now;
  if (!x_.start(url.host, url.port, request(""), now, 8000)) return false;
  busy_ = true;
  return true;
}

bool camHttpHeadEnd(const std::string& in, size_t& head, size_t& body) {
  for (size_t i = in.find('\n'); i != std::string::npos; i = in.find('\n', i + 1)) {
    size_t next = i + 1;
    if (next < in.size() && in[next] == '\r') next++;
    if (next < in.size() && in[next] == '\n') {
      head = i > 0 && in[i - 1] == '\r' ? i - 1 : i;
      body = next + 1;
      return true;
    }
  }
  return false;
}

bool CamFetch::service(bool readable, bool writable, uint32_t now) {
  if (!busy_) return false;
  CamExchange::State s = x_.service(readable, writable, now, nullptr);
  if (s == CamExchange::FAILED) {
    why_ = x_.why();
    busy_ = false;
    return true;
  }
  if (s != CamExchange::DONE) return false;
  std::string& in = x_.answer();
  size_t head = std::string::npos, body = 0;
  camHttpHeadEnd(in, head, body);
  if (in.compare(0, 7, "HTTP/1.") != 0 || in.size() < 12 || head == std::string::npos) {
    why_ = "the answer was not HTTP";
    busy_ = false;
    return true;
  }
  int status = 0;
  camNumber(in.substr(9, 3), status);
  std::string headers = in.substr(0, head);
  // A login it asks for is answered once, on a new connection; Digest when it offers both.
  if (status == 401 && !answered_) {
    std::string challenge, line;
    for (size_t at = 0; camNextLine(headers, at, line);) {
      static const char NAME[] = "www-authenticate:";
      bool named = line.size() > sizeof(NAME) - 1;
      for (size_t i = 0; named && i < sizeof(NAME) - 1; i++) named = tolower((unsigned char)line[i]) == NAME[i];
      if (!named) continue;
      std::string offered = line.substr(17);
      while (!offered.empty() && offered[0] == ' ') offered.erase(0, 1);
      if (challenge.empty() || offered.compare(0, 6, "Digest") == 0) challenge = offered;
    }
    std::string authorization = camHttpAuthorization(challenge, sendBody_.empty() ? "GET" : "POST", url_.path, user_, password_, cnonce_);
    if (!authorization.empty() && !user_.empty()) {
      answered_ = true;
      std::string().swap(in);
      if (x_.start(url_.host, url_.port, request(authorization), now, 8000)) return false;
    }
  }
  status_ = status;
  type_ = headerValue(headers, "content-type");
  body_.assign(in, body, std::string::npos);
  std::string().swap(in);
  busy_ = false;
  return true;
}

// ---- NetIP ----

std::string camNetIpHash(const std::string& password) {
  std::string md5 = camMd5Hex(password), out;
  for (int i = 0; i < 8; i++) {
    uint8_t a = 0, b = 0;
    camParseHex(md5.substr(4 * i, 2), &a, 1);
    camParseHex(md5.substr(4 * i + 2, 2), &b, 1);
    int n = (a + b) % 62;
    out += (char)(n < 10 ? '0' + n : n < 36 ? 'A' + n - 10 : 'a' + n - 36);
  }
  return out;
}

static void put32(std::string& s, uint32_t v) {
  for (int i = 0; i < 4; i++) s += (char)(v >> (8 * i));
}

std::string camNetIpMessage(uint32_t session, uint32_t seq, uint16_t id, const std::string& json) {
  if (id != CAM_NETIP_LOGIN && id != CAM_NETIP_INFO_GET && id != CAM_NETIP_CONFIG_GET && id != CAM_NETIP_TITLES_GET && id != CAM_NETIP_FILES_GET &&
      id != CAM_NETIP_LOG_GET && id != CAM_NETIP_TIME_GET)
    return std::string();  // reading only: never anything that changes the NVR
  std::string m;
  m += (char)0xFF;
  m += (char)0x01;
  m += std::string(2, '\0');
  put32(m, session);
  put32(m, seq);
  m += std::string(2, '\0');
  m += (char)(id & 0xFF);
  m += (char)(id >> 8);
  put32(m, (uint32_t)json.size() + 2);
  return m + json + std::string("\n\0", 2);
}

static uint32_t get32(const std::string& s, size_t at) {
  return (uint8_t)s[at] | (uint32_t)(uint8_t)s[at + 1] << 8 | (uint32_t)(uint8_t)s[at + 2] << 16 | (uint32_t)(uint8_t)s[at + 3] << 24;
}

size_t camNetIpComplete(const std::string& in) {
  if (in.size() < 20 || (uint8_t)in[0] != 0xFF) return 0;
  uint32_t len = get32(in, 16);
  if (len > CamFetch::ANSWER_MOST) return 0;  // past this the exchange fails as too large
  return in.size() >= 20 + (size_t)len ? 20 + (size_t)len : 0;
}

bool camNetIpRead(const std::string& message, uint16_t& id, std::string& json) {
  size_t whole = camNetIpComplete(message);
  if (!whole) return false;
  id = (uint16_t)((uint8_t)message[14] | (uint8_t)message[15] << 8);
  json.assign(message, 20, whole - 20);
  while (!json.empty() && (json.back() == '\0' || json.back() == '\n' || json.back() == ' ')) json.pop_back();
  return true;
}

bool camNvrCameras(const std::string& devices, const std::string& titles, std::vector<CamNvrCamera>& out) {
  out.clear();
  CamJsonValue d, t;
  if (!camJsonParse(devices, d) || d.get("NetWork.RemoteDeviceV3").type != CamJsonValue::LIST) return false;
  if (!titles.empty()) camJsonParse(titles, t);
  const std::vector<CamJsonValue>& names = t.get("ChannelTitle").items;
  const std::vector<CamJsonValue>& channels = d.get("NetWork.RemoteDeviceV3").items;
  for (size_t i = 0; i < channels.size(); i++) {
    const CamJsonValue& c = channels[i];
    const CamJsonValue& dec = c.get("Decoder").items.empty() ? c : c.get("Decoder").items[0];
    uint32_t addr = 0;
    if (!c.get("Enable").flag || !parseIpv4(dec.get("IPAddress").text, addr) || dec.get("Port").number <= 0 || dec.get("Port").number > 65535)
      continue;
    CamNvrCamera cam;
    cam.channel = (int)i + 1;
    cam.name = i < names.size() && !names[i].text.empty() ? names[i].text : "Channel " + std::to_string(i + 1);
    cam.ip = dec.get("IPAddress").text;
    cam.port = (uint16_t)dec.get("Port").number;
    cam.protocol = dec.get("Protocol").text;
    cam.user = dec.get("UserName").text;
    cam.password = dec.get("PassWord").text;
    out.push_back(cam);
  }
  return true;
}

// Days since 1970-01-01 of a date in the proleptic Gregorian calendar (Howard Hinnant's days_from_civil).
static long long daysFromCivil(long long y, unsigned m, unsigned d) {
  y -= m <= 2;
  long long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long long)doe - 719468;
}

bool camNvrTimeRead(const std::string& text, time_t& t) {
  static const char SHAPE[] = "0000-00-00 00:00:00";
  if (text.size() != sizeof(SHAPE) - 1) return false;
  for (size_t i = 0; i < text.size(); i++)
    if (SHAPE[i] == '0' ? !isdigit((unsigned char)text[i]) : text[i] != SHAPE[i]) return false;
  auto field = [&](size_t at, size_t len) {
    int v = 0;
    for (size_t i = at; i < at + len; i++) v = v * 10 + (text[i] - '0');
    return v;
  };
  int year = field(0, 4), month = field(5, 2), day = field(8, 2), hour = field(11, 2), minute = field(14, 2), second = field(17, 2);
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) return false;
  t = (time_t)(daysFromCivil(year, (unsigned)month, (unsigned)day) * 86400 + hour * 3600 + minute * 60 + second);
  return true;
}

std::string camNvrTimeText(time_t t) {
  struct tm* u = gmtime(&t);
  char b[32];
  if (!u || !strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", u)) return std::string();
  return b;
}

bool camNvrRecordings(const std::string& answer, std::vector<CamNvrRecording>& out) {
  out.clear();
  CamJsonValue v;
  if (!camJsonParse(answer, v)) return false;
  // None: measured, the real NVR then answers {"Name": "", "Ret": 119}, without its name.
  if (v.get("Ret").type == CamJsonValue::NUMBER && v.get("Ret").number == 119) return true;
  if (v.get("Name").text != "OPFileQuery") return false;
  for (const CamJsonValue& f : v.get("OPFileQuery").items) {
    CamNvrRecording r;
    if (!camNvrTimeRead(f.get("BeginTime").text, r.begin) || !camNvrTimeRead(f.get("EndTime").text, r.end) || r.end < r.begin) continue;
    r.motion = f.get("FileName").text.find("[M]") != std::string::npos;
    out.push_back(r);
  }
  return true;
}

bool camNvrLog(const std::string& answer, std::vector<CamNvrMotion>& out, size_t& entries, long long& last) {
  CamJsonValue v;
  entries = 0;
  if (!camJsonParse(answer, v) || v.get("Name").text != "OPLogQuery") return false;
  for (const CamJsonValue& e : v.get("OPLogQuery").items) {
    entries++;
    if (e.get("Position").type == CamJsonValue::NUMBER && e.get("Position").number > last) last = e.get("Position").number;
    const std::string& data = e.get("Data").text;
    const std::string& type = e.get("Type").text;
    static const char MOTION[] = "MotionDetect,";
    int channel = 0;
    CamNvrMotion m;
    if (data.compare(0, sizeof(MOTION) - 1, MOTION) != 0 || !camNumber(data.substr(sizeof(MOTION) - 1), channel) || channel < 1 || channel > 64 ||
        (type != "EventStart" && type != "EventStop") || !camNvrTimeRead(e.get("Time").text, m.at))
      continue;
    m.channel = channel;
    m.start = type == "EventStart";
    out.push_back(m);
  }
  return true;
}

CamNvrChannelStats& CamNvrStats::channel(int n) {
  for (CamNvrChannelStats& c : channels)
    if (c.channel == n) return c;
  channels.push_back(CamNvrChannelStats());
  channels.back().channel = n;
  return channels.back();
}

// A start opens, its stop adds the time between; a stop with no start read began before the span, so counts from it.
static void statsEdge(time_t at, bool start, time_t from, uint32_t& count, uint32_t& secs, time_t& open, bool& seen) {
  if (start) {
    if (!open) count++;
    if (!open) open = at;
  } else if (open) {
    if (at > open) secs += (uint32_t)(at - open);
    open = 0;
  } else if (!seen && at > from) {
    count++;
    secs += (uint32_t)(at - from);
  }
  seen = true;
}

bool camNvrLogStats(const std::string& answer, CamNvrStats& s, size_t& entries, long long& last) {
  CamJsonValue v;
  entries = 0;
  if (!camJsonParse(answer, v) || v.get("Name").text != "OPLogQuery") return false;
  for (const CamJsonValue& e : v.get("OPLogQuery").items) {
    entries++;
    if (e.get("Position").type == CamJsonValue::NUMBER && e.get("Position").number > last) last = e.get("Position").number;
    const std::string& type = e.get("Type").text;
    time_t at = 0;
    if (!camNvrTimeRead(e.get("Time").text, at)) continue;
    if (type == "Reboot") s.restarts++;
    if (type == "ClearDriver") s.diskCleared++;
    if (type != "EventStart" && type != "EventStop") continue;
    const std::string& data = e.get("Data").text;
    size_t comma = data.find(',');
    int n = 0;
    if (comma == std::string::npos || !camNumber(data.substr(comma + 1), n) || n < 1 || n > 64) continue;
    std::string kind = data.substr(0, comma);
    bool start = type == "EventStart";
    if (kind == "LossDetect" || kind == "VideoLoss") {
      CamNvrChannelStats& c = s.channel(n);
      if (start && c.lossOpen && s.doubts.size() < CamNvrStats::DOUBTS_MOST) {
        CamNvrDoubt d;
        d.channel = n;
        d.lost = c.lossLast;
        d.again = at;
        s.doubts.push_back(d);
      }
      if (start) c.lossLast = at;
      statsEdge(at, start, s.from, c.lossCount, c.lossS, c.lossOpen, c.lossSeen);
    } else if (kind == "BlindDetect" || kind == "VideoBlind") {
      CamNvrChannelStats& c = s.channel(n);
      statsEdge(at, start, s.from, c.blindCount, c.blindS, c.blindOpen, c.blindSeen);
    } else if (kind == "MotionDetect" && start) {
      s.channel(n).motionCount++;
    }
  }
  return true;
}

void camNvrStatsEnd(CamNvrStats& s) {
  for (CamNvrChannelStats& c : s.channels) {
    if (c.lossOpen && s.to > c.lossOpen) c.lossS += (uint32_t)(s.to - c.lossOpen);
    if (c.blindOpen && s.to > c.blindOpen) c.blindS += (uint32_t)(s.to - c.blindOpen);
  }
}

void camNvrStatsBack(CamNvrStats& s, const CamNvrDoubt& d, const std::vector<CamNvrRecording>& recordings) {
  // The file the loss cut short ends a few seconds after it began; one beginning later is the video back.
  time_t back = 0;
  for (const CamNvrRecording& r : recordings)
    if (r.begin > d.lost + 5 && r.begin <= d.again && (!back || r.begin < back)) back = r.begin;
  if (!back) return;
  CamNvrChannelStats& c = s.channel(d.channel);
  uint32_t notLost = (uint32_t)(d.again - back);
  c.lossS = c.lossS > notLost ? c.lossS - notLost : 0;
  c.lossCount++;
}

// "0x001D1C11": the NVR gives sizes in MB as hexadecimal text.
static long long hexText(const std::string& t) {
  return t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X') ? strtoll(t.c_str() + 2, nullptr, 16) : 0;
}

bool camNvrStorage(const std::string& answer, CamNvrStats& s) {
  CamJsonValue v;
  if (!camJsonParse(answer, v) || v.get("Name").text != "StorageInfo") return false;
  s.storageRead = true;
  s.totalMb = s.freeMb = 0;
  s.oldest = 0;
  s.disks = s.diskErrors = 0;
  for (const CamJsonValue& disk : v.get("StorageInfo").items) {
    bool any = false;
    for (const CamJsonValue& p : disk.get("Partition").items) {
      long long total = hexText(p.get("TotalSpace").text);
      if (total <= 0) continue;
      any = true;
      s.totalMb += total;
      s.freeMb += hexText(p.get("RemainSpace").text);
      if (p.get("Status").type == CamJsonValue::NUMBER && p.get("Status").number != 0) s.diskErrors++;
      for (const char* k : {"OldStartTime", "NewStartTime"}) {
        time_t t = 0;  // "2000-00-00 00:00:00" and the like read as no time
        if (camNvrTimeRead(p.get(k).text, t) && t > 1577836800 && (!s.oldest || t < s.oldest)) s.oldest = t;
      }
    }
    s.disks += any;
  }
  return true;
}

bool camNvrWorkState(const std::string& answer, CamNvrStats& s) {
  CamJsonValue v;
  if (!camJsonParse(answer, v) || v.get("Name").text != "WorkState") return false;
  const CamJsonValue& w = v.get("WorkState");
  s.stateRead = true;
  s.recording.clear();
  s.lossNow.clear();
  int n = 0;
  for (const CamJsonValue& c : w.get("ChannelState").items) {
    n++;
    if (c.get("Record").flag) s.recording.push_back(n);
  }
  const CamJsonValue& loss = w.get("AlarmState").get("VideoLoss");
  uint32_t bits = loss.type == CamJsonValue::NUMBER ? (uint32_t)loss.number : (uint32_t)hexText(loss.text);
  for (int b = 0; b < 32; b++)
    if (bits & (1u << b)) s.lossNow.push_back(b + 1);
  return true;
}

// ---- ONVIF ----

std::string camOnvifSnapshotUri(const std::string& answer) { return xmlFirstText(answer, "Uri"); }
std::string camOnvifMediaAddress(const std::string& capabilities) { return xmlFirstText(capabilities, "XAddr"); }

std::vector<std::string> camOnvifProfiles(const std::string& profiles, size_t most) {
  // Each element itself, <trt:Profiles ...>, and not a name with the word in it, such as GetProfilesResponse; a closing
  // </trt:Profiles> has no token before its end, so it is passed by.
  std::vector<std::string> out;
  for (size_t at = 0; out.size() < most && (at = profiles.find("Profiles", at)) != std::string::npos; at += 8) {
    char before = at ? profiles[at - 1] : 0, after = at + 8 < profiles.size() ? profiles[at + 8] : 0;
    if (!(before == ':' || before == '<') || !(after == ' ' || after == '>' || after == '/')) continue;
    size_t end = profiles.find('>', at), token = profiles.find("token=\"", at);
    if (end == std::string::npos || token == std::string::npos || token > end) continue;
    size_t close = profiles.find('"', token + 7);
    if (close == std::string::npos) break;
    out.push_back(profiles.substr(token + 7, close - token - 7));
  }
  return out;
}

bool camJpegSize(const std::string& jpeg, int& width, int& height) {
  const uint8_t* d = (const uint8_t*)jpeg.data();
  size_t n = jpeg.size(), i = 2;
  if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
  while (i + 4 <= n) {
    if (d[i] != 0xFF) return false;
    uint8_t m = d[i + 1];
    if (m == 0xFF) {  // fill
      i++;
      continue;
    }
    if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {  // markers with no length
      i += 2;
      continue;
    }
    size_t len = (size_t)d[i + 2] << 8 | d[i + 3];
    if (len < 2) return false;
    // Any start of frame: C0 to CF, but for C4 (Huffman tables), C8 (reserved) and CC (arithmetic coding).
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
      if (i + 9 > n || len < 7) return false;
      height = d[i + 5] << 8 | d[i + 6];
      width = d[i + 7] << 8 | d[i + 8];
      return width > 0 && height > 0;
    }
    if (m == 0xDA || m == 0xD9) return false;  // the picture's data, or its end, before any frame
    i += 2 + len;
  }
  return false;
}
