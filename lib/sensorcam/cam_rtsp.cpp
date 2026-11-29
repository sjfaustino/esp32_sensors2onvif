#include "cam_rtsp.h"
#include "cam_number.h"
#include "cam_soap.h"

static std::string printable(const std::string& s) {
  std::string out;
  for (char ch : s)
    if ((unsigned char)ch >= 0x20 && ch != 0x7F) out += ch;
  return out;
}

CamRtspRequest camParseRtsp(const std::string& text) {
  CamRtspRequest q;
  std::string line = text.substr(0, text.find("\r\n"));
  size_t a = line.find(' '), b = line.rfind(' ');
  q.method = line.substr(0, a);
  q.uri = printable(a != std::string::npos && b > a ? line.substr(a + 1, b - a - 1) : "");
  q.cseq = printable(headerValue(text, "cseq"));
  q.authorization = headerValue(text, "authorization");
  std::string t = headerValue(text, "transport");
  q.tcp = t.find("TCP") != std::string::npos || t.find("tcp") != std::string::npos;
  size_t at = t.find("interleaved=");
  if (at != std::string::npos) {
    size_t from = at + 12;
    q.channelBad = !camNumberIn(t.substr(from, t.find_first_of("-;", from) - from), 0, 254, q.channel);
    if (q.channelBad) q.channel = 0;
  }
  return q;
}
