#include "bell.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <xaudio2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace sight {
namespace {

using Microsoft::WRL::ComPtr;

const std::string no_error;
const std::string file_error = "Не удалось открыть выбранный файл.";
const std::string decode_error = "Не удалось декодировать файл WAV или MP3.";
const std::string size_error = "Звук превышает 32 МБ после декодирования.";
const std::string device_error = "Недоступно устройство воспроизведения Windows.";
const std::string play_error = "Не удалось воспроизвести выбранный звук.";

struct AudioError {
    const std::string& message;
};

void check(HRESULT result, const std::string& message = decode_error) {
    if (FAILED(result)) throw AudioError{message};
}

class Apartment {
public:
    Apartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {
        if (result_ != RPC_E_CHANGED_MODE) check(result_, play_error);
    }
    ~Apartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
private:
    HRESULT result_;
};

class MediaFoundation {
public:
    MediaFoundation() { check(MFStartup(MF_VERSION, MFSTARTUP_LITE)); }
    ~MediaFoundation() { MFShutdown(); }
};

struct Recording {
    WAVEFORMATEXTENSIBLE format{};
    std::vector<BYTE> pcm;
};

Recording decode(const std::filesystem::path& file) {
    MediaFoundation session;
    ComPtr<IMFByteStream> stream;
    check(MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                       file.c_str(), &stream), file_error);
    std::array<BYTE, 12> header{};
    ULONG length = 0;
    check(stream->Read(header.data(), static_cast<ULONG>(header.size()), &length), file_error);
    check(stream->SetCurrentPosition(0), file_error);
    const bool wave = length == header.size() && std::memcmp(header.data(), "RIFF", 4) == 0 &&
                      std::memcmp(header.data() + 8, "WAVE", 4) == 0;
    ComPtr<IMFAttributes> attributes;
    check(stream.As(&attributes));
    check(attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, wave ? L"audio/wav" : L"audio/mpeg"));
    check(attributes->SetString(MF_BYTESTREAM_ORIGIN_NAME, wave ? L"bell.wav" : L"bell.mp3"));
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromByteStream(stream.Get(), nullptr, &reader));
    constexpr DWORD audio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
    check(reader->SetStreamSelection(audio, TRUE));
    ComPtr<IMFMediaType> request, actual;
    check(MFCreateMediaType(&request));
    check(request->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    check(request->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
    check(reader->SetCurrentMediaType(audio, nullptr, request.Get()));
    check(reader->GetCurrentMediaType(audio, &actual));
    WAVEFORMATEX* raw_format = nullptr;
    UINT32 format_bytes = 0;
    check(MFCreateWaveFormatExFromMFMediaType(actual.Get(), &raw_format, &format_bytes));
    std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> format(raw_format, &CoTaskMemFree);
    Recording result;
    if (format_bytes < sizeof(PCMWAVEFORMAT) || format_bytes > sizeof(result.format))
        throw AudioError{decode_error};
    std::memcpy(&result.format, format.get(), format_bytes);

    for (;;) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        check(reader->ReadSample(audio, 0, nullptr, &flags, nullptr, &sample));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
            throw AudioError{decode_error};
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            check(sample->ConvertToContiguousBuffer(&buffer));
            DWORD size = 0;
            check(buffer->GetCurrentLength(&size));
            const auto offset = result.pcm.size();
            if (size > 32 * 1024 * 1024 - offset) throw AudioError{size_error};
            result.pcm.resize(offset + size);
            BYTE* bytes = nullptr;
            check(buffer->Lock(&bytes, nullptr, nullptr));
            if (size) std::memcpy(result.pcm.data() + offset, bytes, size);
            check(buffer->Unlock());
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    if (result.pcm.empty()) throw AudioError{decode_error};
    return result;
}

struct DestroyVoice {
    void operator()(IXAudio2Voice* voice) const { voice->DestroyVoice(); }
};

}

struct Bell::State {
    std::mutex guard;
    std::atomic<const std::string*> error{&no_error};
    std::filesystem::path file;
    std::filesystem::file_time_type modified{};
    Recording recording;
    ComPtr<IXAudio2> engine;
    std::unique_ptr<IXAudio2MasteringVoice, DestroyVoice> output;
    std::unique_ptr<IXAudio2SourceVoice, DestroyVoice> source;

    void select(const std::filesystem::path& selected) {
        std::error_code ec;
        const auto timestamp = std::filesystem::last_write_time(selected, ec);
        if (ec) throw AudioError{file_error};
        if (selected == file && timestamp == modified) return;
        Recording decoded = decode(selected);
        source.reset();
        file = selected;
        modified = timestamp;
        recording = std::move(decoded);
    }

    void start(float volume) {
        if (!engine) check(XAudio2Create(&engine), device_error);
        if (!output) {
            IXAudio2MasteringVoice* voice = nullptr;
            check(engine->CreateMasteringVoice(&voice), device_error);
            output.reset(voice);
        }
        if (source) {
            XAUDIO2_VOICE_STATE status{};
            source->GetState(&status, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (status.BuffersQueued) source.reset();
        }
        if (!source) {
            IXAudio2SourceVoice* voice = nullptr;
            check(engine->CreateSourceVoice(&voice, &recording.format.Format, XAUDIO2_VOICE_NOPITCH), play_error);
            source.reset(voice);
        }
        XAUDIO2_BUFFER buffer{};
        buffer.Flags = XAUDIO2_END_OF_STREAM;
        buffer.AudioBytes = static_cast<UINT32>(recording.pcm.size());
        buffer.pAudioData = recording.pcm.data();
        check(source->SetVolume(volume), play_error);
        check(source->SubmitSourceBuffer(&buffer), play_error);
        check(source->Start(), play_error);
    }

    void release_output() {
        source.reset();
        output.reset();
        engine.Reset();
    }
};

Bell::Bell() : state_(std::make_unique<State>()) {}
Bell::~Bell() = default;

bool Bell::play(const std::filesystem::path& file, float volume) {
    std::lock_guard lock(state_->guard);
    try {
        if (!std::isfinite(volume)) throw AudioError{play_error};
        Apartment apartment;
        state_->select(file);
        state_->start(std::clamp(volume, 0.0f, 1.0f));
        state_->error = &no_error;
        return true;
    } catch (const AudioError& error) {
        state_->error = &error.message;
        if (&error.message == &device_error || &error.message == &play_error) state_->release_output();
    } catch (const std::exception&) {
        state_->error = &play_error;
    }
    return false;
}

void Bell::close() {
    std::lock_guard lock(state_->guard);
    state_->release_output();
    state_->file.clear();
    state_->recording = {};
    state_->error = &no_error;
}

const std::string& Bell::error() const noexcept {
    return *state_->error.load();
}

}
