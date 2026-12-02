#include "net.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace sight {
namespace {

constexpr auto socket_error = ~std::uintptr_t{0};

void close_socket(std::uintptr_t value) {
    if (value != socket_error) closesocket(static_cast<SOCKET>(value));
}

bool send_all(SOCKET socket, const char* data, size_t size) {
    while (size) {
        const int sent = send(socket, data, static_cast<int>((std::min<size_t>)(size, 65536)), 0);
        if (sent <= 0) return false;
        data += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

struct Request {
    std::string method;
    std::string target;
    std::string body;
    bool ranged = false;
    long long from = 0;
    long long to = 0;
};

bool parse(std::uintptr_t raw, Request& request) {
    const auto socket = static_cast<SOCKET>(raw);
    std::string data;
    char buffer[4096];
    while (data.find("\r\n\r\n") == std::string::npos && data.size() < 32768) {
        const int got = recv(socket, buffer, sizeof(buffer), 0);
        if (got <= 0) return false;
        data.append(buffer, static_cast<size_t>(got));
    }
    const auto head_end = data.find("\r\n\r\n");
    if (head_end == std::string::npos) return false;
    const auto line_end = data.find("\r\n");
    if (line_end == std::string::npos) return false;
    const std::string first = data.substr(0, line_end);
    const auto method_end = first.find(' ');
    if (method_end == std::string::npos) return false;
    const auto target_end = first.find(' ', method_end + 1);
    if (target_end == std::string::npos) return false;
    request.method = first.substr(0, method_end);
    request.target = first.substr(method_end + 1, target_end - method_end - 1);

    const auto header_start = line_end + 2;
    std::string headers = data.substr(header_start, head_end - header_start);
    std::transform(headers.begin(), headers.end(), headers.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto range = headers.find("range: bytes=");
    if (range != std::string::npos) {
        const auto start = range + 13;
        const auto end = headers.find("\r\n", start);
        const std::string value = headers.substr(start, end == std::string::npos ? std::string::npos : end - start);
        const auto dash = value.find('-');
        if (dash != std::string::npos) {
            request.ranged = true;
            try {
                if (dash > 0) request.from = std::stoll(value.substr(0, dash));
                if (dash + 1 < value.size()) request.to = std::stoll(value.substr(dash + 1));
            } catch (...) { request.ranged = false; }
        }
    }

    std::string length_text;
    const auto length_at = headers.find("content-length: ");
    if (length_at != std::string::npos) {
        const auto end = headers.find("\r\n", length_at);
        length_text = headers.substr(length_at + 16, end == std::string::npos ? std::string::npos : end - length_at - 16);
    }
    size_t length = 0;
    try { length = length_text.empty() ? 0 : std::stoul(length_text); } catch (...) { length = 0; }
    request.body = data.substr(head_end + 4);
    while (request.body.size() < length) {
        const int got = recv(socket, buffer, sizeof(buffer), 0);
        if (got <= 0) break;
        request.body.append(buffer, static_cast<size_t>(got));
    }
    return true;
}

}

Server::~Server() { stop(); }

bool Server::start(Event event) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
    const auto raw = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (raw == INVALID_SOCKET) return false;
    BOOL yes = TRUE;
    setsockopt(raw, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = 0;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(raw, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(raw, SOMAXCONN) != 0) {
        closesocket(raw);
        return false;
    }
    sockaddr_in actual{};
    int size = sizeof(actual);
    if (getsockname(raw, reinterpret_cast<sockaddr*>(&actual), &size) != 0) {
        closesocket(raw);
        return false;
    }
    listener_ = raw;
    port_ = ntohs(actual.sin_port);
    event_ = std::move(event);
    stopping_ = false;
    worker_ = std::thread([this] { run(); });
    return true;
}

void Server::stop() {
    stopping_ = true;
    if (worker_.joinable()) worker_.join();
    close_socket(listener_);
    listener_ = socket_error;
}

bool Server::put(const std::string& name, std::vector<std::uint8_t> data, const char* type) {
    std::lock_guard lock(guard_);
    auto [it, inserted] = files_.insert_or_assign(name, File{std::move(data), type});
    return it != files_.end();
}

void Server::clear() {
    std::lock_guard lock(guard_);
    files_.clear();
}

bool Server::find(const std::string& name, File& out) const {
    std::lock_guard lock(guard_);
    const auto it = files_.find(name);
    if (it == files_.end()) return false;
    out = it->second;
    return true;
}

void Server::run() {
    while (!stopping_) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(static_cast<SOCKET>(listener_), &set);
        timeval wait{0, 50000};
        const int ready = select(0, &set, nullptr, nullptr, &wait);
        if (ready <= 0) continue;
        const auto client = accept(static_cast<SOCKET>(listener_), nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        handle(client);
        closesocket(client);
    }
}

void Server::handle(std::uintptr_t raw) {
    const auto socket = static_cast<SOCKET>(raw);
    DWORD timeout = 800;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    Request request;
    if (!parse(raw, request)) return;

    auto respond = [&](const char* status, const char* type, const char* extra, const void* body, size_t size) {
        char head[512];
        const int written = snprintf(head, sizeof(head),
            "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
            "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Headers: *\r\n"
            "Access-Control-Allow-Private-Network: true\r\n"
            "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n%s\r\n",
            status, type, size, extra);
        if (written <= 0) return;
        send_all(socket, head, static_cast<size_t>(written));
        if (size) send_all(socket, static_cast<const char*>(body), size);
    };

    if (request.method == "OPTIONS") {
        respond("204 No Content", "text/plain", "", nullptr, 0);
        return;
    }

    if (request.method == "POST" && request.target.rfind("/hit", 0) == 0) {
        const auto mark = request.body.find("kill=");
        const bool kill = mark != std::string::npos && mark + 5 < request.body.size() &&
                          request.body[mark + 5] == '1';
        if (event_) event_(kill);
        respond("200 OK", "text/plain", "", "ok", 2);
        return;
    }

    if (request.method != "GET") {
        respond("405 Method Not Allowed", "text/plain", "", "no", 2);
        return;
    }

    std::string name = request.target.substr(1);
    const auto mark = name.find('?');
    if (mark != std::string::npos) name.resize(mark);
    File file;
    if (!find(name, file)) {
        respond("404 Not Found", "text/plain", "", "no", 2);
        return;
    }

    const auto total = static_cast<long long>(file.data.size());
    if (request.ranged && total > 0) {
        const long long from = (std::max)(0ll, (std::min)(request.from, total - 1));
        const long long to = request.to > 0 ? (std::min)(request.to, total - 1) : total - 1;
        const long long length = (std::max)(0ll, to - from + 1);
        char extra[128];
        snprintf(extra, sizeof(extra), "Content-Range: bytes %lld-%lld/%lld\r\nAccept-Ranges: bytes\r\n",
                 from, to, total);
        respond("206 Partial Content", file.type.c_str(), extra, file.data.data() + from,
                static_cast<size_t>(length));
        return;
    }
    respond("200 OK", file.type.c_str(), "", file.data.data(), file.data.size());
}

}
