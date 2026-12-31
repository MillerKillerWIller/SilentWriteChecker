// Central temp-path resolver. Every file produced by SilentWriteChecker lives
// below WORKSPACE_TEMP; process TEMP/TMP/TMPDIR variables are never consulted.
#pragma once

#include <string>

namespace swc::temp_path {

// Fixed workspace temp directory (literal, intentionally ignores %TEMP%).
extern const wchar_t* const WORKSPACE_TEMP;

std::wstring temp_root();
bool ensure_temp_root(std::wstring& err);
std::wstring temp_subdir(const std::wstring& name);
std::wstring config_path();
std::wstring join(const std::wstring& dir, const std::wstring& name);

std::string to_utf8(const std::wstring& w);
std::wstring from_utf8(const std::string& s);

// Lexically normalises a user supplied path (resolves "." and "..") and
// requires the result to stay inside WORKSPACE_TEMP.
bool normalize_and_check(const std::wstring& raw, std::wstring& normalized, std::wstring& err);

} // namespace swc::temp_path
