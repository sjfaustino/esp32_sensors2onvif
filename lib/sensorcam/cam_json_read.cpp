#include "cam_json_read.h"
#include <string.h>

const CamJsonValue& CamJsonValue::get(const char* key) const {
  static const CamJsonValue NOTHING;
  for (const auto& m : members)
    if (m.first == key) return m.second;
  return NOTHING;
}

namespace {
struct Reader {
  const std::string& s;
  size_t at = 0;

  void space() {
    while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r')) at++;
  }
  bool word(const char* w) {
    size_t n = strlen(w);
    if (s.compare(at, n, w) != 0) return false;
    at += n;
    return true;
  }
  static void utf8(std::string& out, unsigned long c) {
    if (c < 0x80) {
      out += (char)c;
    } else if (c < 0x800) {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    } else {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  bool hex4(unsigned long& out) {
    if (at + 4 > s.size()) return false;
    out = 0;
    for (int i = 0; i < 4; i++) {
      char ch = s[at++];
      int v = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
      if (v < 0) return false;
      out = out << 4 | (unsigned long)v;
    }
    return true;
  }
  bool string(std::string& out) {
    if (at >= s.size() || s[at] != '"') return false;
    at++;
    while (at < s.size()) {
      char ch = s[at++];
      if (ch == '"') return true;
      if ((unsigned char)ch < 0x20) return false;
      if (ch != '\\') {
        out += ch;
        continue;
      }
      if (at >= s.size()) return false;
      char e = s[at++];
      const char* plain = strchr("\"\\/bfnrt", e);
      if (e && plain) {
        static const char TO[] = "\"\\/\b\f\n\r\t";
        out += TO[plain - "\"\\/bfnrt"];
        continue;
      }
      unsigned long c = 0, low = 0;
      if (e != 'u' || !hex4(c)) return false;
      // A character beyond the first 65536 comes as two halves; one alone is not a character.
      if (c >= 0xD800 && c < 0xDC00) {
        if (!word("\\u") || !hex4(low) || low < 0xDC00 || low >= 0xE000) return false;
        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
      } else if (c >= 0xDC00 && c < 0xE000) {
        return false;
      }
      utf8(out, c);
    }
    return false;
  }
  bool number(CamJsonValue& v) {
    bool negative = at < s.size() && s[at] == '-';
    if (negative) at++;
    size_t start = at;
    unsigned long long n = 0;
    while (at < s.size() && s[at] >= '0' && s[at] <= '9') {
      unsigned d = (unsigned)(s[at++] - '0');
      if (n > (9223372036854775807ULL - d) / 10) return false;  // beyond a long long
      n = n * 10 + d;
    }
    if (at == start) return false;
    long long cents = 0;                  // the fraction's first two digits, kept in centi
    if (at < s.size() && s[at] == '.') {  // the fraction, dropped from number
      size_t digits = ++at;
      while (at < s.size() && s[at] >= '0' && s[at] <= '9') {
        if (at - digits < 2) cents += (s[at] - '0') * (at == digits ? 10 : 1);
        at++;
      }
      if (at == digits) return false;
    }
    if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {  // the exponent, dropped
      at++;
      if (at < s.size() && (s[at] == '+' || s[at] == '-')) at++;
      size_t digits = at;
      while (at < s.size() && s[at] >= '0' && s[at] <= '9') at++;
      if (at == digits) return false;
    }
    v.type = CamJsonValue::NUMBER;
    v.number = negative ? -(long long)n : (long long)n;
    v.centi = n > 92233720368547757ULL ? 0 : (negative ? -1 : 1) * ((long long)n * 100 + cents);  // 0 past what fits
    return true;
  }
  bool value(CamJsonValue& v, int depth) {
    space();
    if (at >= s.size() || depth > CAM_JSON_DEPTH) return false;
    char ch = s[at];
    if (ch == '"') {
      v.type = CamJsonValue::TEXT;
      return string(v.text);
    }
    if (ch == '{' || ch == '[') {
      bool object = ch == '{';
      v.type = object ? CamJsonValue::OBJECT : CamJsonValue::LIST;
      at++;
      space();
      if (at < s.size() && s[at] == (object ? '}' : ']')) {
        at++;
        return true;
      }
      for (;;) {
        if (object) {
          space();
          v.members.emplace_back();
          if (!string(v.members.back().first)) return false;
          space();
          if (at >= s.size() || s[at] != ':') return false;
          at++;
          if (!value(v.members.back().second, depth + 1)) return false;
        } else {
          v.items.emplace_back();
          if (!value(v.items.back(), depth + 1)) return false;
        }
        space();
        if (at >= s.size()) return false;
        char next = s[at++];
        if (next == (object ? '}' : ']')) return true;
        if (next != ',') return false;
      }
    }
    if (word("true") || word("false")) {
      v.type = CamJsonValue::BOOL;
      v.flag = s[at - 4] == 't';  // "true" was the word just read
      return true;
    }
    if (word("null")) return true;
    return number(v);
  }
};
}  // namespace

bool camJsonParse(const std::string& text, CamJsonValue& out) {
  Reader r{text};
  CamJsonValue v;
  if (!r.value(v, 0)) return false;
  r.space();
  if (r.at != text.size()) return false;
  out = std::move(v);
  return true;
}
