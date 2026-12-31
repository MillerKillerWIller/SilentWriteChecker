#include "temp_path.hpp"

#include <windows.h>

#include <cwctype>
#include <filesystem>
#include <vector>

namespace swc::temp_path {

const wchar_t* const WORKSPACE_TEMP = L"G:\\KI Projekte\\Local Projekt\\SilentWriteChecker\\TEMP";

std::wstring temp_root() {
    return std::wstring(WORKSPACE_TEMP);
}

bool ensure_temp_root(std::wstring& err) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(temp_root()), ec);
    if (ec) {
        err = L"cannot create workspace TEMP: " + from_utf8(ec.message());
        return false;
    }
    return true;
}

std::wstring join(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) {
        return name;
    }
    wchar_t last = dir.back();
    if (last == L'\\' || last == L'/') {
        return dir + name;
    }
    return dir + L"\\" + name;
}

std::wstring temp_subdir(const std::wstring& name) {
    return join(temp_root(), name);
}

std::wstring config_path() {
    return temp_subdir(L"config.json");
}

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) {
        return std::string();
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return std::string();
    }
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring from_utf8(const std::string& s) {
    if (s.empty()) {
        return std::wstring();
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        return std::wstring();
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

namespace {

std::vector<std::wstring> split_components(const std::wstring& path) {
    std::vector<std::wstring> parts;
    std::wstring cur;
    for (wchar_t c : path) {
        if (c == L'\\' || c == L'/') {
            if (!cur.empty()) {
                parts.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) {
        parts.push_back(cur);
    }
    return parts;
}

bool is_drive(const std::wstring& token) {
    return token.size() == 2 && token[1] == L':';
}

bool iequals(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace

bool normalize_and_check(const std::wstring& raw, std::wstring& normalized, std::wstring& err) {
    std::vector<std::wstring> parts;
    for (const auto& token : split_components(raw)) {
        if (token == L".") {
            continue;
        }
        if (token == L"..") {
            if (parts.size() > 1 || (parts.size() == 1 && !is_drive(parts[0]))) {
                parts.pop_back();
            }
            continue;
        }
        parts.push_back(token);
    }

    std::wstring result;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i == 0) {
            result = parts[i];
        } else if (i == 1 && is_drive(parts[0])) {
            result += L"\\" + parts[i];
        } else {
            result += L"\\" + parts[i];
        }
    }

    const auto root_parts = split_components(temp_root());
    bool inside = parts.size() >= root_parts.size() && !parts.empty() && is_drive(parts[0]) &&
                  is_drive(root_parts[0]);
    if (inside) {
        for (size_t i = 0; i < root_parts.size(); ++i) {
            if (!iequals(parts[i], root_parts[i])) {
                inside = false;
                break;
            }
        }
    }
    if (!inside) {
        err = L"refusing path outside workspace TEMP (" + temp_root() + L"): " + raw;
        return false;
    }
    normalized = result;
    return true;
}

} // namespace swc::temp_path
