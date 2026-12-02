#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace media {

struct Asset {
    std::string id;
    std::string label;
    std::filesystem::path path;
    float hole = 0.0f;
};

struct Image {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<std::uint8_t> rgba;
};

std::vector<Asset> scan(const std::filesystem::path& root);
std::vector<Asset> scan_bells(const std::filesystem::path& root);
Image decode_original(const Asset& asset);
Image decode(Asset& asset);
bool encode_png(const Image& image, std::vector<std::uint8_t>& out);

}
