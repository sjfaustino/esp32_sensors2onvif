// Reads JSON, as Telegram answers it: values in a small tree, whole numbers (a fraction or exponent is read and
// dropped, but centi keeps two decimals), strings in UTF-8 with their escapes read. Nesting deeper than CAM_JSON_DEPTH is refused, so a reply cannot
// use up the stack.
#pragma once
#include <string>
#include <utility>
#include <vector>

const int CAM_JSON_DEPTH = 16;

struct CamJsonValue {
  enum Type { NONE, BOOL, NUMBER, TEXT, LIST, OBJECT };
  Type type = NONE;  // NONE is JSON's null, and what get() gives for a member that is not there
  bool flag = false;
  long long number = 0;
  long long centi = 0;  // the number a hundred times over, its fraction cut after two digits: 8.127 is 812
  std::string text;
  std::vector<CamJsonValue> items;                            // a list's
  std::vector<std::pair<std::string, CamJsonValue>> members;  // an object's, in order

  // The member of an object, or a value of type NONE when there is none or this is not an object.
  const CamJsonValue& get(const char* key) const;
};

// False for anything that is not one whole JSON value, with only white space around it.
bool camJsonParse(const std::string& text, CamJsonValue& out);
