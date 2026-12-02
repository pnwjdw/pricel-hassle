#pragma once

#include "settings.hpp"
#include <filesystem>

namespace sight {

Settings read_preferences(const std::filesystem::path &file);
bool write_preferences(const std::filesystem::path &file, const Settings &settings);

}
