#include "library.hpp"
#include "preferences.hpp"

#include <algorithm>
#include <cstdio>

namespace sight {
namespace {

const media::Asset *find_asset(const std::vector<media::Asset> &assets, const std::string &id) {
    const auto it = std::find_if(assets.begin(), assets.end(), [&](const auto &asset) { return asset.id == id; });
    return it == assets.end() ? nullptr : &*it;
}

std::vector<Choice> choices(const std::vector<media::Asset> &assets) {
    std::vector<Choice> result;
    result.reserve(assets.size());
    for (const auto &asset : assets) result.push_back({asset.id, asset.label});
    return result;
}

std::string css_color(const std::array<float, 4> &value) {
    char text[64];
    std::snprintf(text, sizeof(text), "rgba(%.0f,%.0f,%.0f,%.3f)",
                  value[0] * 255.0f, value[1] * 255.0f, value[2] * 255.0f, value[3]);
    return text;
}

}

Library::Library(std::filesystem::path root) : root_(std::move(root)) {
    const auto file = root_ / L"settings.ini";
    std::error_code error;
    const bool fresh = !std::filesystem::exists(file, error);
    settings = read_preferences(file);
    refresh();
    if (fresh) {
        dirty_ = true;
        save_at_ = Clock::now();
    }
}

Library::~Library() {
    for (const auto watch : watches_) {
        if (watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch);
    }
}

void Library::attach(std::function<void()> push) {
    push_ = std::move(push);
    if (push_) push_();
}

void Library::refresh() {
    auto found_sights = media::scan(root_);
    auto found_bells = media::scan_bells(root_);
    this->sights = choices(found_sights);
    this->bells = choices(found_bells);
    sights_ = std::move(found_sights);
    bells_ = std::move(found_bells);
    if (settings.sight.empty() && !this->sights.empty()) settings.sight = this->sights.front().id;
    if (settings.bell.empty() && !this->bells.empty()) settings.bell = this->bells.front().id;
    status = "Библиотека обновлена";
    ++revision;
    if (push_) push_();
}

void Library::poll() {
    const auto now = Clock::now();
    if (now < next_poll_) return;
    next_poll_ = now + std::chrono::milliseconds(120);
    constexpr const wchar_t* folders[] = {L"прицелы", L"колоколы"};
    const bool retry = now >= retry_watch_at_;
    if (retry) retry_watch_at_ = now + std::chrono::seconds(1);
    for (size_t i = 0; i < watches_.size(); ++i) {
        auto &watch = watches_[i];
        if (watch == INVALID_HANDLE_VALUE) {
            if (retry) {
                watch = FindFirstChangeNotificationW((root_ / folders[i]).c_str(), TRUE,
                    FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
                if (watch != INVALID_HANDLE_VALUE) refresh_at_ = now + std::chrono::milliseconds(400);
            }
            continue;
        }
        const DWORD signal = WaitForSingleObject(watch, 0);
        if (signal != WAIT_TIMEOUT) {
            refresh_at_ = now + std::chrono::milliseconds(400);
            if (signal != WAIT_OBJECT_0 || !FindNextChangeNotification(watch)) {
                FindCloseChangeNotification(watch);
                watch = INVALID_HANDLE_VALUE;
            }
        }
    }
    if (refresh_at_ != Clock::time_point{} && now >= refresh_at_) {
        refresh_at_ = {};
        refresh();
    }
    if (dirty_ && now >= save_at_) flush();
}

void Library::settings_changed() {
    if (dirty_) return;
    dirty_ = true;
    save_at_ = Clock::now() + std::chrono::milliseconds(400);
    status = "Сохранение...";
    if (push_) push_();
}

void Library::flush() {
    if (!dirty_) return;
    if (write_preferences(root_ / L"settings.ini", settings)) {
        dirty_ = false;
        status = "Настройки сохранены";
    } else {
        status = "Не удалось сохранить settings.ini";
        save_at_ = Clock::now() + std::chrono::seconds(5);
    }
}

const media::Asset *Library::selected_sight() const {
    return find_asset(sights_, settings.sight);
}

const media::Asset *Library::selected_bell() const {
    return find_asset(bells_, settings.bell);
}

void Library::preview_bell() {
    const auto *selected = selected_bell();
    if (!selected) {
        status = "Выберите файл колокола";
        return;
    }
    status = bell_preview_.play(selected->path, settings.volume)
        ? "Прослушивание: " + selected->label : bell_preview_.error();
}

HudState Library::hud(unsigned short port, float hole) const {
    HudState state;
    state.enabled = settings.enabled;
    state.size = settings.size;
    state.gap = settings.gap_auto ? hole : settings.gap;
    state.hole = hole;
    state.dot = settings.dot;
    state.opacity = settings.opacity;
    state.arm_filter = hud_filter(settings.color[0], settings.color[1], settings.color[2]);
    state.dot_color = css_color(settings.color);
    state.outline = settings.outline;
    state.offset_x = settings.offset_x;
    state.offset_y = settings.offset_y;
    state.hit_flash = settings.hit_flash;
    state.hit_arm_filter = hud_filter(settings.hit_color[0], settings.hit_color[1], settings.hit_color[2]);
    state.hit_dot_color = css_color(settings.hit_color);
    state.kill_only = settings.kill_only;
    const auto *sight = selected_sight();
    if (sight && port)
        state.url = "http://127.0.0.1:" + std::to_string(port) + "/sight.png?v=" + std::to_string(revision);
    return state;
}

}
