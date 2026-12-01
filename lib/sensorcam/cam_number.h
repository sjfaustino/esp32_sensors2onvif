// Reading text that came from outside: a sensor, a node, a browser, an NVR, the MQTT broker or a file.
#pragma once
#include <charconv>
#include <string>
#include <system_error>

// Whole numbers: only digits, with a leading '-' when T is signed; no spaces, no '+', nothing after, and within T's
// range, so "257" is refused for a uint8_t rather than read as 1.
template <typename T>
bool camNumber(const char* begin, const char* end, T& out, int base = 10) {
  if (begin == end) return false;
  T v{};
  std::from_chars_result r = std::from_chars(begin, end, v, base);
  if (r.ec != std::errc() || r.ptr != end) return false;
  out = v;
  return true;
}

template <typename T>
bool camNumber(const std::string& s, T& out, int base = 10) {
  return camNumber(s.data(), s.data() + s.size(), out, base);
}

// The same, also refused outside lowest..highest.
template <typename T>
bool camNumberIn(const std::string& s, T lowest, T highest, T& out) {
  T v{};
  if (!camNumber(s, v) || v < lowest || v > highest) return false;
  out = v;
  return true;
}

// The next line from at, without its newline or a carriage return before it, moving at past it; false at the end:
//   for (size_t at = 0; camNextLine(text, at, line);) ...
inline bool camNextLine(const std::string& text, size_t& at, std::string& line) {
  if (at >= text.size()) return false;
  size_t end = text.find('\n', at);
  if (end == std::string::npos) end = text.size();
  line.assign(text, at, end - at);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  at = end + 1;
  return true;
}
