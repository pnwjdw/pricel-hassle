#include "paths.hpp"
#include <windows.h>
#include <shlobj.h>
#include <array>
#include <stdexcept>

extern "C" IMAGE_DOS_HEADER __ImageBase;
namespace sight {
namespace fs = std::filesystem;
namespace {
fs::path module_folder(HMODULE module) {
    std::wstring path(32768, L'\0');
    auto size = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!size || size >= path.size()) throw std::runtime_error("Неизвестная папка модуля");
    path.resize(size);
    return fs::path(path).parent_path();
}

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR value = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &value))) return {};
    fs::path result(value);
    CoTaskMemFree(value);
    return result;
}
}

fs::path data_directory() {
    std::array<wchar_t, 32768> override_path{};
    const DWORD size = GetEnvironmentVariableW(L"SIGHT_DATA_DIR", override_path.data(),
                                               static_cast<DWORD>(override_path.size()));
    if (size > 0 && size < override_path.size()) {
        const fs::path custom = override_path.data();
        if (custom.is_absolute()) return custom;
    }
    return module_folder(reinterpret_cast<HMODULE>(&__ImageBase));
}

fs::path interface_font() {
    const auto folder = known_folder(FOLDERID_Fonts);
    for (const auto *name : {L"segoeui.ttf", L"arial.ttf"}) {
        std::error_code error;
        if (!folder.empty() && fs::is_regular_file(folder / name, error)) return folder / name;
    }
    return {};
}
}
