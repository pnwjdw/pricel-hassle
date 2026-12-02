#include "media.hpp"

#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace media {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

std::string utf8(const fs::path& path) {
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

bool has_extension(const fs::path& file, const wchar_t* value) {
    return _wcsicmp(file.extension().c_str(), value) == 0;
}

std::vector<Asset> collect(const fs::path& folder, bool audio) {
    std::vector<Asset> result;
    std::error_code error;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
    for (; it != end; it.increment(error)) {
        const auto& path = it->path();
        const DWORD flags = GetFileAttributesW(path.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT)) {
            it.disable_recursion_pending();
            continue;
        }
        if (flags & FILE_ATTRIBUTE_DIRECTORY) continue;
        const bool match = audio ? (has_extension(path, L".mp3") || has_extension(path, L".wav"))
                                 : (has_extension(path, L".txd") || has_extension(path, L".png"));
        if (!match) continue;
        const fs::path relative = path.lexically_relative(folder);
        auto label = relative;
        if (!audio) label.replace_extension();
        if (!audio && _wcsicmp(relative.filename().c_str(), L"hud.txd") == 0 && relative.has_parent_path())
            label = relative.parent_path();
        result.push_back({utf8(relative), utf8(label), path});
    }
    std::sort(result.begin(), result.end(), [](const Asset& left, const Asset& right) {
        return StrCmpLogicalW(left.path.c_str(), right.path.c_str()) < 0;
    });
    return result;
}

Image allocate_image(unsigned width, unsigned height) {
    if (width == 0 || height == 0 || width > 4096 || height > 4096)
        throw std::runtime_error("Размер изображения должен быть от 1 до 4096 пикселей по каждой стороне.");
    return {width, height, std::vector<std::uint8_t>(static_cast<size_t>(width) * height * 4)};
}

class Apartment {
public:
    Apartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {
        if (FAILED(result_) && result_ != RPC_E_CHANGED_MODE)
            throw std::runtime_error("Не удалось открыть графический декодер.");
    }
    ~Apartment() { if (SUCCEEDED(result_)) CoUninitialize(); }

private:
    HRESULT result_;
};

Image read_png(const fs::path& path) {
    Apartment apartment;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)))
        throw std::runtime_error("Не удалось прочитать PNG.");
    unsigned width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)))
        throw std::runtime_error("Не удалось прочитать размер PNG.");
    Image image = allocate_image(width, height);
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
        FAILED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(image.rgba.size()), image.rgba.data())))
        throw std::runtime_error("Не удалось прочитать пиксели PNG.");
    return image;
}

struct Bytes {
    const std::uint8_t* data;
    size_t size;

    Bytes slice(size_t offset, size_t length) const {
        if (offset > size || length > size - offset) throw std::runtime_error("Повреждена структура TXD.");
        return {data + offset, length};
    }

    template <class T>
    T read(size_t offset) const {
        T value;
        std::memcpy(&value, slice(offset, sizeof(T)).data, sizeof(T));
        return value;
    }
};

struct Chunk {
    std::uint32_t type;
    Bytes content;
};

Chunk next_chunk(Bytes& bytes) {
    const auto type = bytes.read<std::uint32_t>(0);
    const auto length = bytes.read<std::uint32_t>(4);
    Bytes content = bytes.slice(12, length);
    bytes = bytes.slice(12ull + length, bytes.size - 12ull - length);
    return {type, content};
}

Image read_quadrant(Bytes data) {
    const unsigned width = data.read<std::uint16_t>(80);
    const unsigned height = data.read<std::uint16_t>(82);
    const auto format = data.read<std::uint32_t>(76);
    if (data.read<std::uint32_t>(0) != 9 || (format != 21 && format != 22))
        throw std::runtime_error("Нужна текстура siteM16 в формате TXD D3D9 BGRA8.");
    Image image = allocate_image(width * 2, height * 2);
    const auto pixels = data.slice(92, data.read<std::uint32_t>(88)).slice(0, size_t(width) * height * 4);
    for (unsigned y = 0; y < image.height; ++y) {
        const unsigned source_y = (std::min)(y, image.height - 1 - y);
        for (unsigned x = 0; x < image.width; ++x) {
            const unsigned source_x = (std::min)(x, image.width - 1 - x);
            const auto* bgra = pixels.data + (source_y * width + source_x) * 4;
            auto* rgba = image.rgba.data() + (y * image.width + x) * 4;
            rgba[0] = bgra[2];
            rgba[1] = bgra[1];
            rgba[2] = bgra[0];
            rgba[3] = format == 22 ? 255 : bgra[3];
        }
    }
    return image;
}

Image read_txd(const fs::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size < 12 || size > 128 * 1024 * 1024) throw std::runtime_error("Не удалось открыть TXD до 128 МБ.");
    std::vector<std::uint8_t> contents(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(contents.data()), contents.size()))
        throw std::runtime_error("Не удалось прочитать TXD.");
    Bytes bytes{contents.data(), contents.size()};
    auto dictionary = next_chunk(bytes);
    if (dictionary.type != 0x16) throw std::runtime_error("Файл не является словарём текстур TXD.");
    while (dictionary.content.size > 0) {
        auto texture = next_chunk(dictionary.content);
        if (texture.type != 0x15) continue;
        auto record = next_chunk(texture.content);
        if (record.type != 1) continue;
        const auto name = record.content.slice(8, 32);
        if (_strnicmp(reinterpret_cast<const char*>(name.data), "siteM16", 8) == 0)
            return read_quadrant(record.content);
    }
    throw std::runtime_error("В TXD не найдена текстура прицела siteM16.");
}

bool clear(const Image& image, float radius) {
    const float cx = image.width * 0.5f, cy = image.height * 0.5f;
    for (int step = 0; step < 24; ++step) {
        const float angle = step * 6.28318530718f / 24.0f;
        const auto x = static_cast<unsigned>(std::lround(cx + std::cos(angle) * radius));
        const auto y = static_cast<unsigned>(std::lround(cy + std::sin(angle) * radius));
        if (x >= image.width || y >= image.height) continue;
        if (image.rgba[(y * image.width + x) * 4 + 3] > 8) return false;
    }
    return true;
}

void tighten(Image& image, float& hole) {
    unsigned left = image.width, right = 0, top = image.height, bottom = 0;
    for (unsigned y = 0; y < image.height; ++y)
        for (unsigned x = 0; x < image.width; ++x)
            if (image.rgba[(y * image.width + x) * 4 + 3] > 8) {
                left = (std::min)(left, x); right = (std::max)(right, x);
                top = (std::min)(top, y); bottom = (std::max)(bottom, y);
            }
    if (left > right || top > bottom) throw std::runtime_error("Прицел пуст.");
    const float cx = image.width * 0.5f, cy = image.height * 0.5f;
    float radius = 0.0f;
    for (const unsigned value : {left, right}) radius = (std::max)(radius, std::fabs(value - cx));
    for (const unsigned value : {top, bottom}) radius = (std::max)(radius, std::fabs(value - cy));
    if (radius < 2.0f) throw std::runtime_error("Прицел слишком мал.");
    const int side = static_cast<int>(std::ceil(radius * 2.0f));
    Image result = allocate_image(static_cast<unsigned>(side), static_cast<unsigned>(side));
    const int base_x = static_cast<int>(std::lround(cx - radius)), base_y = static_cast<int>(std::lround(cy - radius));
    for (unsigned y = 0; y < result.height; ++y) {
        const int source_y = base_y + static_cast<int>(y);
        for (unsigned x = 0; x < result.width; ++x) {
            const int source_x = base_x + static_cast<int>(x);
            if (source_x < 0 || source_y < 0 || source_x >= static_cast<int>(image.width) ||
                source_y >= static_cast<int>(image.height)) continue;
            std::memcpy(&result.rgba[(y * result.width + x) * 4],
                        &image.rgba[(static_cast<size_t>(source_y) * image.width + source_x) * 4], 4);
        }
    }
    hole = 0.0f;
    for (float r = 0.5f; r < radius * 0.7f; r += 0.5f)
        if (clear(result, r)) { hole = r; break; }
    if (hole > 0.5f) {
        const float cx2 = side * 0.5f, cy2 = side * 0.5f;
        for (unsigned y = 0; y < result.height; ++y) {
            for (unsigned x = 0; x < result.width; ++x) {
                const float dx = static_cast<float>(x) + 0.5f - cx2;
                const float dy = static_cast<float>(y) + 0.5f - cy2;
                const float fade = std::clamp(std::sqrt(dx * dx + dy * dy) - hole + 1.0f, 0.0f, 1.0f);
                if (fade >= 1.0f) continue;
                auto &alpha = result.rgba[(static_cast<size_t>(y) * result.width + x) * 4 + 3];
                alpha = static_cast<std::uint8_t>(static_cast<float>(alpha) * fade);
            }
        }
    }
    image = std::move(result);
}

}

std::vector<Asset> scan(const fs::path& root) { return collect(root / L"прицелы", false); }
std::vector<Asset> scan_bells(const fs::path& root) { return collect(root / L"колоколы", true); }

Image decode_original(const Asset& asset) {
    if (has_extension(asset.path, L".txd")) return read_txd(asset.path);
    if (has_extension(asset.path, L".png")) return read_png(asset.path);
    throw std::runtime_error("Поддерживаются только файлы PNG и TXD.");
}

Image decode(Asset& asset) {
    Image image = decode_original(asset);
    float hole = 0.0f;
    tighten(image, hole);
    asset.hole = image.width ? hole / (image.width * 0.5f) * 100.0f : 0.0f;
    return image;
}

bool encode_png(const Image& image, std::vector<std::uint8_t>& out) {
    if (!image.width || !image.height || image.width > 4096 || image.height > 4096 ||
        image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4) return false;
    try {
        Apartment apartment;
        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))))
            return false;
        ComPtr<IStream> stream;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
            FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
            FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)))
            return false;
        auto format = GUID_WICPixelFormat32bppRGBA;
        if (FAILED(frame->SetSize(image.width, image.height)) || FAILED(frame->SetPixelFormat(&format)))
            return false;
        std::vector<BYTE> bgra;
        const auto *pixels = image.rgba.data();
        if (IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
            bgra = image.rgba;
            for (size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
            pixels = bgra.data();
        } else if (!IsEqualGUID(format, GUID_WICPixelFormat32bppRGBA)) {
            return false;
        }
        if (FAILED(frame->WritePixels(image.height, image.width * 4, static_cast<UINT>(image.rgba.size()),
                                      const_cast<BYTE*>(pixels))) ||
            FAILED(frame->Commit()) || FAILED(encoder->Commit()))
            return false;
        STATSTG stat{};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart == 0 ||
            stat.cbSize.QuadPart > (std::numeric_limits<ULONG>::max)()) return false;
        LARGE_INTEGER start{};
        if (FAILED(stream->Seek(start, STREAM_SEEK_SET, nullptr))) return false;
        std::vector<std::uint8_t> encoded(static_cast<size_t>(stat.cbSize.QuadPart));
        ULONG read = 0;
        if (FAILED(stream->Read(encoded.data(), static_cast<ULONG>(encoded.size()), &read)) ||
            read != encoded.size()) return false;
        out.swap(encoded);
        return true;
    } catch (...) {
        return false;
    }
}

}
