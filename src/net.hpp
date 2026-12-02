#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sight {

class Server {
public:
    using Event = std::function<void(bool kill)>;
    ~Server();

    bool start(Event event);
    void stop();
    unsigned short port() const noexcept { return port_; }
    bool put(const std::string& name, std::vector<std::uint8_t> data, const char* type);
    void clear();

private:
    struct File {
        std::vector<std::uint8_t> data;
        std::string type;
    };

    void run();
    void handle(std::uintptr_t socket);
    bool find(const std::string& name, File& out) const;

    mutable std::mutex guard_;
    std::map<std::string, File> files_;
    Event event_;
    std::thread worker_;
    std::uintptr_t listener_ = ~std::uintptr_t{0};
    unsigned short port_ = 0;
    bool stopping_ = false;
};

}
