// Time formatting and human-readable size helpers.
#pragma once

#include <cstdint>
#include <string>

namespace swc::util {

double now_unix();
uint64_t now_unix_secs();
std::string format_utc(uint64_t unix_secs);
std::string compact_utc(uint64_t unix_secs);
std::string human_bytes(uint64_t bytes);
std::string human_rate(double bytes_per_sec);

std::string fmt0(double v);
std::string fmt1(double v);
std::string fmt2(double v);

std::wstring widen_ascii(const std::string& s);
std::string narrow_ascii(const std::wstring& w);

} // namespace swc::util
