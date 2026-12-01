// Bytes as hex text and back: keys, nonces, MAC addresses and the like.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

std::string camHex(const uint8_t* data, size_t len);                  // lowercase
bool camParseHex(const std::string& text, uint8_t* out, size_t len);  // exactly len bytes' worth, in either case
