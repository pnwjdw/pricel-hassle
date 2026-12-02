#include "preferences.hpp"
#include "menu.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>

namespace sight {
namespace {

using namespace std::string_view_literals;
constexpr auto max_file_bytes = 64 * 1024;

template<class Model, class Visitor>
void visit_fields(Model &s, Visitor field) {
    field("enabled", s.enabled);
    field("sight", s.sight);
    field("bell", s.bell);
    field("size", s.size, 2.0f, 400.0f);
    field("gap_auto", s.gap_auto);
    field("gap", s.gap, 0.0f, 90.0f);
    field("dot", s.dot, 0.0f, 40.0f);
    field("opacity", s.opacity, 0.05f, 1.0f);
    field("color_r", s.color[0], 0.0f, 1.0f);
    field("color_g", s.color[1], 0.0f, 1.0f);
    field("color_b", s.color[2], 0.0f, 1.0f);
    field("color_a", s.color[3], 0.0f, 1.0f);
    field("hit_flash", s.hit_flash);
    field("hit_color_r", s.hit_color[0], 0.0f, 1.0f);
    field("hit_color_g", s.hit_color[1], 0.0f, 1.0f);
    field("hit_color_b", s.hit_color[2], 0.0f, 1.0f);
    field("outline", s.outline, 0.0f, 6.0f);
    field("offset_x", s.offset_x, -2048, 2048);
    field("offset_y", s.offset_y, -2048, 2048);
    field("menu_key", s.menu_key, 0, 255);
    field("volume", s.volume, 0.0f, 1.0f);
    field("kill_only", s.kill_only);
    field("light_preview", s.light_preview);
    field("menu_page", s.menu_page, 0, 2);
}

bool valid_id(std::string_view value) {
    if (value.empty()) return true;
    if (value.size() > 4096 || std::any_of(value.begin(), value.end(),
        [](unsigned char c) { return c < 32 || c == 127; })) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                               static_cast<int>(value.size()), nullptr, 0) != 0;
}

void parse_field(std::string_view text, std::string &value) {
    if (valid_id(text)) value.assign(text);
}

void parse_field(std::string_view text, bool &value) {
    if (text == "1" || text == "true") value = true;
    if (text == "0" || text == "false") value = false;
}

template<class Number>
void parse_field(std::string_view text, Number &value, Number low, Number high) {
    Number parsed{};
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (error == std::errc{} && end == text.data() + text.size() && std::isfinite(parsed))
        value = std::clamp(parsed, low, high);
}

template<class T>
const T &printable(const T &value) { return value; }

std::string read_file(const std::filesystem::path &file) {
    HANDLE raw = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<void, decltype(&CloseHandle)> handle(raw, CloseHandle);
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(raw, &length) || length.QuadPart <= 0 || length.QuadPart > max_file_bytes) return {};
    std::string data(static_cast<size_t>(length.QuadPart), '\0');
    DWORD bytes{};
    if (!ReadFile(raw, data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr) || bytes != data.size()) return {};
    return data;
}

bool replace_file(const std::filesystem::path &file, const std::string &data) {
    static std::atomic<unsigned long long> sequence{};
    auto folder = file.parent_path();
    std::error_code error;
    if (!folder.empty()) std::filesystem::create_directories(folder, error);
    if (error) return false;

    for (int attempt = 0; attempt < 32; ++attempt) {
        const auto temp = folder / (L".sight-" + std::to_wstring(GetCurrentProcessId()) + L"-"
                                    + std::to_wstring(sequence.fetch_add(1)) + L".tmp");
        HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return false;
        }
        DWORD bytes{};
        bool written = WriteFile(handle, data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr)
                       && bytes == data.size() && FlushFileBuffers(handle);
        bool closed = CloseHandle(handle) != FALSE;
        if (written && closed && MoveFileExW(temp.c_str(), file.c_str(),
                                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(temp.c_str());
        return false;
    }
    return false;
}

}

Settings read_preferences(const std::filesystem::path &file) {
    const auto bytes = read_file(file);
    std::string_view rest(bytes);
    if (rest.substr(0, 3) == "\xef\xbb\xbf") rest.remove_prefix(3);
    std::map<std::string_view, std::string_view> entries;
    while (!rest.empty()) {
        auto next = rest.find('\n');
        auto line = rest.substr(0, next);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        auto split = line.find('=');
        if (split != line.npos && split != 0) entries[line.substr(0, split)] = line.substr(split + 1);
        if (next == rest.npos) break;
        rest.remove_prefix(next + 1);
    }
    Settings settings;
    visit_fields(settings, [&](const char *key, auto &value, auto... limits) {
        auto entry = entries.find(key);
        if (entry != entries.end()) parse_field(entry->second, value, limits...);
    });
    if (!valid_menu_key(settings.menu_key)) settings.menu_key = Settings{}.menu_key;
    return settings;
}

bool write_preferences(const std::filesystem::path &file, const Settings &settings) {
    if (!valid_id(settings.sight) || !valid_id(settings.bell)) return false;
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream.precision(std::numeric_limits<float>::max_digits10);
    visit_fields(settings, [&](const char *key, const auto &value, auto...) {
        stream << key << '=' << printable(value) << '\n';
    });
    return stream && replace_file(file, stream.str());
}

}
