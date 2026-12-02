#include "menu.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sight {
namespace {

constexpr ImU32 ink = IM_COL32(235, 238, 240, 255);
constexpr ImU32 muted = IM_COL32(158, 173, 179, 255);
constexpr ImU32 surface = IM_COL32(21, 28, 32, 255);
constexpr ImU32 field = IM_COL32(38, 48, 53, 255);
constexpr ImU32 raised = IM_COL32(52, 66, 71, 255);
constexpr ImU32 border = IM_COL32(64, 78, 83, 255);
constexpr ImU32 accent = IM_COL32(126, 229, 200, 255);
constexpr ImU32 active = IM_COL32(41, 87, 78, 255);

class MenuStyle {
    int colors_ = 0;
    int metrics_ = 0;

    void color(ImGuiCol index, ImU32 value) {
        ImGui::PushStyleColor(index, value);
        ++colors_;
    }

    template<class T>
    void metric(ImGuiStyleVar index, T value) {
        ImGui::PushStyleVar(index, value);
        ++metrics_;
    }

public:
    explicit MenuStyle(float scale) {
        color(ImGuiCol_WindowBg, surface);
        color(ImGuiCol_PopupBg, surface);
        color(ImGuiCol_Text, ink);
        color(ImGuiCol_TextDisabled, muted);
        color(ImGuiCol_Border, border);
        color(ImGuiCol_Separator, border);
        color(ImGuiCol_FrameBg, field);
        color(ImGuiCol_FrameBgHovered, raised);
        color(ImGuiCol_FrameBgActive, active);
        color(ImGuiCol_Button, field);
        color(ImGuiCol_ButtonHovered, raised);
        color(ImGuiCol_ButtonActive, active);
        color(ImGuiCol_Header, active);
        color(ImGuiCol_HeaderHovered, raised);
        color(ImGuiCol_HeaderActive, active);
        color(ImGuiCol_CheckMark, accent);
        color(ImGuiCol_SliderGrab, accent);
        color(ImGuiCol_SliderGrabActive, ink);
        color(ImGuiCol_ScrollbarBg, surface);
        color(ImGuiCol_ScrollbarGrab, border);
        metric(ImGuiStyleVar_WindowPadding, ImVec2(18 * scale, 15 * scale));
        metric(ImGuiStyleVar_FramePadding, ImVec2(9 * scale, 5 * scale));
        metric(ImGuiStyleVar_ItemSpacing, ImVec2(9 * scale, 6 * scale));
        metric(ImGuiStyleVar_WindowRounding, 12 * scale);
        metric(ImGuiStyleVar_FrameRounding, 5 * scale);
        metric(ImGuiStyleVar_GrabRounding, 5 * scale);
        metric(ImGuiStyleVar_PopupRounding, 6 * scale);
        metric(ImGuiStyleVar_WindowBorderSize, 1.0f);
    }

    ~MenuStyle() {
        ImGui::PopStyleVar(metrics_);
        ImGui::PopStyleColor(colors_);
    }
};

void section(const char *label) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
}

void hint(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

bool choose(const char *label, const std::vector<Choice> &choices, std::string &id) {
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    const auto it = std::find_if(choices.begin(), choices.end(),
                                 [&](const Choice &choice) { return choice.id == id; });
    const char *preview = it != choices.end() ? it->label.c_str() : "Ничего не выбрано";
    if (choices.empty()) preview = "Папка пуста";
    bool changed = false;
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(choices.empty());
    if (ImGui::BeginCombo("##choice", preview)) {
        for (const auto &choice : choices) {
            ImGui::PushID(choice.id.c_str());
            const bool selected = choice.id == id;
            if (ImGui::Selectable(choice.label.c_str(), selected) && !selected) {
                id = choice.id;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}

bool slider(const char *label, float &value, float min, float max, const char *format) {
    ImGui::TextUnformatted(label);
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-1);
    const bool changed = ImGui::SliderFloat("##value", &value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
    return changed;
}

bool percent(const char *label, float &value, float min) {
    float display = value * 100;
    if (!slider(label, display, min * 100, 100, "%.0f %%")) return false;
    value = display / 100;
    return true;
}

std::string key_name(int vk) {
    UINT scan = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC_EX);
    if (scan != 0) {
        LONG bits = static_cast<LONG>((scan & 0xff) << 16);
        if ((scan & 0xff00) != 0) bits |= 1L << 24;
        wchar_t name[96] = {};
        int len = GetKeyNameTextW(bits, name, IM_ARRAYSIZE(name));
        if (len > 0) {
            char utf8[384] = {};
            const int count = WideCharToMultiByte(CP_UTF8, 0, name, len, utf8, sizeof(utf8), nullptr, nullptr);
            if (count > 0) return std::string(utf8, static_cast<size_t>(count));
        }
    }
    char text[24]{};
    std::snprintf(text, sizeof(text), "Клавиша %02X", vk);
    return text;
}

void preview(Settings &settings, const ImageView &image, MenuActions &actions, float scale) {
    ImGui::TextUnformatted("Оригинал файла");
    ImGui::SameLine();
    actions.changed |= ImGui::Checkbox("Светлый фон", &settings.light_preview);
    ImGui::NewLine();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = (std::max)(110 * scale, (std::min)(width, 230 * scale));
    const ImVec2 end = {origin.x + width, origin.y + height};
    ImDrawList &list = *ImGui::GetWindowDrawList();
    const ImU32 backdrop = settings.light_preview ? IM_COL32(186, 194, 194, 255) : IM_COL32(13, 20, 24, 255);
    const ImU32 grid = settings.light_preview ? IM_COL32(120, 134, 135, 110) : IM_COL32(60, 80, 84, 90);
    const ImVec2 center = {origin.x + width / 2, origin.y + height / 2};
    list.AddRectFilled(origin, end, backdrop, 6 * scale);
    list.PushClipRect(origin, end, true);
    const float step = 24 * scale;
    for (float x = center.x - std::floor(width / (2 * step)) * step; x < end.x; x += step)
        list.AddLine({x, origin.y + 2}, {x, end.y - 2}, grid);
    for (float y = center.y - std::floor(height / (2 * step)) * step; y < end.y; y += step)
        list.AddLine({origin.x + 2, y}, {end.x - 2, y}, grid);
    if (image.texture && image.width > 0 && image.height > 0 && width > 0) {
        const ImVec2 density = ImGui::GetIO().DisplayFramebufferScale;
        const float fit = std::min({1.0f, width * density.x / image.width, height * density.y / image.height});
        const ImVec2 size(image.width * fit / density.x, image.height * fit / density.y);
        const ImVec2 top_left(std::round((center.x - size.x * 0.5f) * density.x) / density.x,
                              std::round((center.y - size.y * 0.5f) * density.y) / density.y);
        list.AddImage(image.texture, top_left, {top_left.x + size.x, top_left.y + size.y},
                      {0, 0}, {1, 1}, IM_COL32_WHITE);
    } else {
        const char *label = "Нет изображения";
        const ImVec2 text_size = ImGui::CalcTextSize(label);
        list.AddText({center.x - text_size.x * 0.5f, center.y - text_size.y * 0.5f},
                     settings.light_preview ? surface : muted, label);
    }
    list.PopClipRect();
    ImGui::Dummy({width, height});
}

void sight_page(Settings &s, const std::vector<Choice> &sights, MenuActions &actions) {
    bool &changed = actions.changed;
    changed |= ImGui::Checkbox("Показывать прицел", &s.enabled);
    ImGui::Spacing();
    changed |= choose("Прицел", sights, s.sight);
    actions.refresh |= ImGui::Button("Обновить список файлов");
    hint("Файлы TXD или PNG кладутся в папку «прицелы» рядом с плагином.");

    section("Геометрия");
    changed |= slider("Размер", s.size, 4, 200, "%.0f px");
    hint("Размер считается для экрана 1080p и растёт вместе с разрешением.");
    changed |= ImGui::Checkbox("Зазор по размеру точки прицела", &s.gap_auto);
    if (!s.gap_auto) {
        changed |= slider("Зазор в центре", s.gap, 0, 60, "%.0f %%");
    }
    changed |= slider("Точка в центре", s.dot, 0, 20, "%.1f px");
    if (s.dot <= 0.01f)
        hint("При нуле точка берётся из самого прицела: она вырезается из картинки и остаётся "
             "того же размера. Своя нужна, только если её в файле нет.");

    section("Оформление");
    ImGui::TextUnformatted("Цвет");
    ImGui::SetNextItemWidth(-1);
    changed |= ImGui::ColorEdit3("##color", s.color.data(), ImGuiColorEditFlags_DisplayHex);
    changed |= percent("Прозрачность", s.opacity, 0.05f);
    changed |= slider("Обводка", s.outline, 0, 4, "%.1f px");

    section("Положение");
    int offsets[] = {s.offset_x, s.offset_y};
    ImGui::TextUnformatted("Смещение по X и Y");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::DragInt2("##offsets", offsets, 0.5f, -2048, 2048, "%d px", ImGuiSliderFlags_AlwaysClamp)) {
        s.offset_x = offsets[0];
        s.offset_y = offsets[1];
        changed = true;
    }
    if (s.offset_x || s.offset_y) {
        if (ImGui::Button("Сбросить смещение")) {
            s.offset_x = s.offset_y = 0;
            changed = true;
        }
    }
}

void sound_page(Settings &s, const std::vector<Choice> &bells, MenuActions &actions) {
    bool &changed = actions.changed;
    changed |= choose("Звук попадания", bells, s.bell);
    const bool selected = std::any_of(bells.begin(), bells.end(),
                                      [&](const Choice &bell) { return bell.id == s.bell; });
    ImGui::BeginDisabled(!selected);
    actions.preview_bell = ImGui::Button("Прослушать");
    ImGui::EndDisabled();
    ImGui::SameLine();
    actions.refresh |= ImGui::Button("Обновить список звуков");
    hint("MP3 или WAV кладутся в папку «колоколы» рядом с плагином.");
    section("Воспроизведение");
    changed |= percent("Громкость", s.volume, 0.0f);
    changed |= ImGui::Checkbox("Только за убийство", &s.kill_only);
    hint("Без этой галочки звук играет на любое попадание по человеку.");
    section("Подсветка");
    changed |= ImGui::Checkbox("Вспышка при попадании", &s.hit_flash);
    if (s.hit_flash) {
        ImGui::TextUnformatted("Цвет вспышки");
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::ColorEdit3("##hit", s.hit_color.data(), ImGuiColorEditFlags_DisplayHex);
    }
}

void controls_page(Settings &s, MenuState &state, MenuActions &actions) {
    ImGui::TextUnformatted("Клавиша открытия меню");
    ImGui::Spacing();
    const auto title = state.binding ? std::string("Нажмите клавишу...") : key_name(s.menu_key);
    const float width = (std::min)(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 16);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
    if (ImGui::Button(title.c_str(), ImVec2(width, ImGui::GetFrameHeight() * 1.45f))) state.binding = true;
    ImGui::PopFont();
    hint(state.binding ? "Esc отменяет выбор." : "Нажмите на кнопку и затем нужную клавишу.");
    if (state.binding && ImGui::Button("Отмена")) state.binding = false;
    if (!state.binding && s.menu_key != VK_INSERT && ImGui::Button("Вернуть Insert")) {
        s.menu_key = VK_INSERT;
        actions.changed = true;
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    hint("Меню работает поверх игры на её собственном DirectX. "
         "Пока меню открыто, управление персонажем и обзор мышью отключаются.");
}

}

bool valid_menu_key(int vk) {
    return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
           (vk >= VK_NUMPAD0 && vk <= VK_F24) || (vk >= VK_PRIOR && vk <= VK_DOWN) ||
           (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) ||
           vk == VK_INSERT || vk == VK_DELETE || vk == VK_SPACE || vk == VK_TAB ||
           vk == VK_BACK || vk == VK_RETURN || vk == VK_CAPITAL || vk == VK_OEM_102 ||
           vk == VK_SCROLL || vk == VK_NUMLOCK || vk == VK_PAUSE;
}

bool handle_menu_key(int vk, MenuState &state, Settings &settings) {
    if (state.open && state.binding) {
        if (vk == VK_ESCAPE) {
            state.binding = false;
        } else if (valid_menu_key(vk)) {
            const bool changed = settings.menu_key != vk;
            settings.menu_key = vk;
            state.binding = false;
            return changed;
        }
    } else if (vk == settings.menu_key || (state.open && vk == VK_ESCAPE)) {
        state.open = !state.open;
        state.binding = false;
    }
    return false;
}

MenuActions draw_menu(MenuState &state, Settings &settings, const ImageView &image,
                      const std::vector<Choice> &sights, const std::vector<Choice> &bells,
                      const std::string &status, const std::string &hud) {
    MenuActions actions;
    if (!state.open) return actions;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x < 20 || display.y < 20) return actions;
    const float scale = (std::max)(0.75f, ImGui::GetFontSize() / 15.0f);
    const ImVec2 window = {(std::min)(display.x - 8, 760 * scale), (std::min)(display.y - 8, 540 * scale)};
    MenuStyle style(scale);
    ImGui::SetNextWindowSize(window, ImGuiCond_Always);
    ImGui::SetNextWindowPos({display.x / 2, display.y / 2}, ImGuiCond_Appearing, {0.5f, 0.5f});
    const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                       ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (!ImGui::Begin("Мастерская прицела###sight_editor", nullptr, flags)) {
        ImGui::End();
        return actions;
    }
    const float icon = ImGui::GetFrameHeight();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const ImVec2 symbol = {top.x + icon / 2, top.y + icon / 2};
    ImDrawList &list = *ImGui::GetWindowDrawList();
    list.AddRectFilled(top, {top.x + icon, top.y + icon}, active, 6 * scale);
    list.AddCircle(symbol, icon * 0.25f, accent, 24, 1.5f * scale);
    list.AddCircleFilled(symbol, 2 * scale, accent);
    ImGui::Dummy({icon, icon});
    ImGui::SameLine();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.28f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Мастерская прицела");
    ImGui::PopFont();
    const char *close = "Закрыть";
    const float close_width = ImGui::CalcTextSize(close).x + 2 * ImGui::GetStyle().FramePadding.x;
    if (window.x > 340 * scale) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - close_width));
    }
    if (ImGui::Button(close)) {
        state.open = false;
        state.binding = false;
    }
    ImGui::Spacing();
    const char *pages[] = {"Прицел", "Звук", "Управление"};
    for (int i = 0; i < IM_ARRAYSIZE(pages); ++i) {
        if (i) ImGui::SameLine();
        if (settings.menu_page == i) ImGui::PushStyleColor(ImGuiCol_Button, active);
        const bool selected = ImGui::Button(pages[i]);
        if (settings.menu_page == i) ImGui::PopStyleColor();
        if (selected && settings.menu_page != i) {
            settings.menu_page = i;
            state.binding = false;
            actions.changed = true;
        }
    }
    ImGui::Separator();
    ImGui::Spacing();
    const float footer = ImGui::GetTextLineHeightWithSpacing() + 2 * ImGui::GetStyle().ItemSpacing.y;
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float height = (std::max)(ImGui::GetFrameHeight(), available.y - footer);
    const bool split = settings.menu_page == 0 && available.x > 500 * scale;
    const float panel_width = split ? available.x * 0.4f : available.x;
    if (split) {
        if (ImGui::BeginChild("##display", {panel_width, height})) preview(settings, image, actions, scale);
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::PushID(settings.menu_page);
    if (ImGui::BeginChild("##panel", {0, height})) {
        if (settings.menu_page == 0) {
            if (!split) preview(settings, image, actions, scale);
            sight_page(settings, sights, actions);
        } else if (settings.menu_page == 1) {
            sound_page(settings, bells, actions);
        } else {
            controls_page(settings, state, actions);
        }
        ImGui::Spacing();
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    if (!hud.empty()) {
        ImGui::TextUnformatted(hud.c_str());
        ImGui::SameLine(0, 14 * scale);
    }
    if (!status.empty()) {
        ImGui::TextUnformatted(status.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", status.c_str());
    }
    ImGui::PopStyleColor();
    ImGui::End();
    return actions;
}

}
