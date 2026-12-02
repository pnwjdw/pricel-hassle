#pragma once

#include <filesystem>
#include <memory>
#include <string>

namespace sight {

class Bell {
public:
    Bell();
    ~Bell();
    Bell(const Bell&) = delete;
    Bell& operator=(const Bell&) = delete;

    bool play(const std::filesystem::path& file, float volume);
    void close();
    const std::string& error() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
