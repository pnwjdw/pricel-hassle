#include "hud.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace sight {
namespace {

constexpr auto no_socket = ~std::uintptr_t{0};

std::string base64(const std::uint8_t* data, size_t size) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    for (size_t i = 0; i < size; i += 3) {
        const unsigned value = (data[i] << 16) | (i + 1 < size ? data[i + 1] << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
        out += alphabet[(value >> 18) & 63];
        out += alphabet[(value >> 12) & 63];
        out += i + 1 < size ? alphabet[(value >> 6) & 63] : '=';
        out += i + 2 < size ? alphabet[value & 63] : '=';
    }
    return out;
}

std::string json_string(const std::string& value) {
    std::string out = "\"";
    for (const char c : value) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        default: out += c;
        }
    }
    out += '"';
    return out;
}

void close_socket(std::uintptr_t raw) {
    if (raw != no_socket) closesocket(static_cast<SOCKET>(raw));
}

std::uintptr_t connect_to(const std::string& host, unsigned short port) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    const auto service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &found) != 0) return no_socket;
    std::uintptr_t result = no_socket;
    for (auto* it = found; it; it = it->ai_next) {
        const auto raw = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (raw == INVALID_SOCKET) continue;
        if (::connect(raw, it->ai_addr, static_cast<int>(it->ai_addrlen)) == 0) {
            result = raw;
            break;
        }
        closesocket(raw);
    }
    freeaddrinfo(found);
    return result;
}

bool http_get(unsigned short port, const char* path, std::string& body) {
    const auto raw = connect_to("127.0.0.1", port);
    if (raw == no_socket) return false;
    DWORD timeout = 400;
    setsockopt(raw, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    char request[256];
    const int length = snprintf(request, sizeof(request),
        "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nConnection: close\r\n\r\n", path, port);
    send(raw, request, length, 0);
    char buffer[8192];
    for (;;) {
        const int got = recv(raw, buffer, sizeof(buffer), 0);
        if (got <= 0) break;
        body.append(buffer, static_cast<size_t>(got));
        if (body.size() > 65536) break;
    }
    close_socket(raw);
    return body.find("200") != std::string::npos;
}

bool json_field(const std::string& text, const char* key, std::string& out) {
    const std::string pattern = std::string("\"") + key + "\":\"";
    const auto at = text.find(pattern);
    if (at == std::string::npos) return false;
    const auto start = at + pattern.size();
    const auto end = text.find('"', start);
    if (end == std::string::npos) return false;
    out = text.substr(start, end - start);
    return true;
}

std::string payload();

}

std::string hud_filter(float r, float g, float b) {
    const float high = (std::max)({r, g, b}), low = (std::min)({r, g, b});
    if (high - low < 0.02f) return high > 0.5f ? "brightness(0) invert(1)" : "brightness(0)";
    float hue = 0.0f;
    if (high == r) hue = std::fmod((g - b) / (high - low), 6.0f);
    else if (high == g) hue = (b - r) / (high - low) + 2.0f;
    else hue = (r - g) / (high - low) + 4.0f;
    hue *= 60.0f;
    if (hue < 0.0f) hue += 360.0f;
    const float saturation = high > 0.0f ? (high - low) / high : 0.0f;
    char text[192];
    snprintf(text, sizeof(text),
             "brightness(0) invert(1) sepia(1) saturate(%.1f) hue-rotate(%.0fdeg) brightness(%.2f)",
             4.0f + saturation * 12.0f, hue - 35.0f, 0.55f + high * 0.6f);
    return text;
}

Hud::~Hud() { stop(); }

void Hud::start(unsigned short port, std::function<bool()> alive) {
    port_ = port;
    alive_ = std::move(alive);
    stopping_ = false;
    error_.clear();
    worker_ = std::thread([this] { loop(); });
}

void Hud::stop() {
    stopping_ = true;
    if (worker_.joinable()) worker_.join();
    close_socket(socket_);
    socket_ = no_socket;
}

std::string Hud::error() {
    std::lock_guard lock(guard_);
    return error_;
}

void Hud::apply(const HudState& state) {
    char buffer[2048];
    snprintf(buffer, sizeof(buffer),
        "({enabled:%s,url:%s,size:%.2f,gap:%.2f,hole:%.2f,dot:%.2f,opacity:%.2f,arm:%s,dotColor:%s,outline:%.2f,"
        "offsetX:%d,offsetY:%d,hitFlash:%s,hitArm:%s,hitDot:%s,killOnly:%s,port:%u})",
        state.enabled ? "true" : "false", json_string(state.url).c_str(), state.size, state.gap, state.hole,
        state.dot, state.opacity, json_string(state.arm_filter).c_str(), json_string(state.dot_color).c_str(),
        state.outline, state.offset_x, state.offset_y, state.hit_flash ? "true" : "false",
        json_string(state.hit_arm_filter).c_str(), json_string(state.hit_dot_color).c_str(),
        state.kill_only ? "true" : "false", static_cast<unsigned>(port_));
    std::lock_guard lock(guard_);
    state_ = buffer;
    pending_ = true;
}

bool Hud::loop() {
    ULONGLONG retry_at = 0, refresh_at = 0;
    while (!stopping_) {
        if (!connected_) {
            if (GetTickCount64() < retry_at) {
                Sleep(120);
                continue;
            }
            std::string url, page;
            if (discover(url, page) && connect(url)) {
                connected_ = true;
                std::lock_guard lock(guard_);
                error_.clear();
            } else {
                retry_at = GetTickCount64() + 2000;
                {
                    std::lock_guard lock(guard_);
                    error_ = "Ожидание HUD игры";
                }
                continue;
            }
        }
        if (GetTickCount64() >= refresh_at) {
            std::string state;
            {
                std::lock_guard lock(guard_);
                state = state_;
            }
            install(state);
            refresh_at = GetTickCount64() + 3000;
        }
        {
            bool pending = false;
            std::string next;
            {
                std::lock_guard lock(guard_);
                pending = pending_;
                pending_ = false;
                next = state_;
            }
            if (pending && !next.empty())
                evaluate(std::string("window.__sightApply&&window.__sightApply(") + next + ")");
        }
        const ULONGLONG until = GetTickCount64() + 900;
        bool live = true;
        while (!stopping_ && GetTickCount64() < until) {
            if (!pump(140)) {
                live = false;
                break;
            }
            {
                std::lock_guard lock(guard_);
                if (pending_) break;
            }
            if (alive_ && !alive_()) break;
        }
        if (!live) {
            connected_ = false;
            close_socket(socket_);
            socket_ = no_socket;
        }
    }
    close_socket(socket_);
    socket_ = no_socket;
    return true;
}

bool Hud::discover(std::string& socket_url, std::string& page_id) {
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER)
        return false;
    std::vector<std::uint8_t> buffer(size);
    if (GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR)
        return false;
    const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
    const DWORD process = GetCurrentProcessId();
    std::vector<unsigned short> ports;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        if (row.dwOwningPid != process) continue;
        const unsigned short port = ntohs(static_cast<unsigned short>(row.dwLocalPort));
        if (port >= 1024) ports.push_back(port);
    }
    std::sort(ports.begin(), ports.end());
    for (const auto port : ports) {
        std::string list;
        if (!http_get(port, "/json/list", list)) continue;
        std::string url;
        if (!json_field(list, "webSocketDebuggerUrl", url)) continue;
        std::string page;
        if (!json_field(list, "id", page)) {
            const auto slash = url.rfind('/');
            if (slash == std::string::npos) continue;
            page = url.substr(slash + 1);
        }
        if (url.find("ws://") != 0) continue;
        socket_url = url;
        page_id = page;
        port_ = port;
        return true;
    }
    return false;
}

bool Hud::connect(std::string& socket_url) {
    const auto scheme = socket_url.find("://");
    const auto colon = socket_url.find(':', scheme + 3);
    const auto path_at = socket_url.find('/', scheme + 3);
    if (scheme == std::string::npos || colon == std::string::npos) return false;
    const std::string host = socket_url.substr(scheme + 3, colon - scheme - 3);
    unsigned short port = 0;
    try { port = static_cast<unsigned short>(std::stoul(socket_url.substr(colon + 1, path_at - colon - 1))); }
    catch (...) { return false; }
    socket_ = connect_to(host, port);
    if (socket_ == no_socket) return false;
    DWORD timeout = 1500;
    setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    const std::string path = path_at == std::string::npos ? "/" : socket_url.substr(path_at);
    return handshake(host, port, path);
}

bool Hud::handshake(const std::string& host, unsigned short port, const std::string& path) {
    std::uint8_t key[16];
    for (auto& byte : key) byte = static_cast<std::uint8_t>(rand() & 0xff);
    char request[512];
    const int length = snprintf(request, sizeof(request),
        "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
        path.c_str(), host.c_str(), port, base64(key, sizeof(key)).c_str());
    if (send(socket_, request, length, 0) != length) return false;
    std::string reply;
    char buffer[1024];
    while (reply.find("\r\n\r\n") == std::string::npos && reply.size() < 8192) {
        const int got = recv(socket_, buffer, sizeof(buffer), 0);
        if (got <= 0) return false;
        reply.append(buffer, static_cast<size_t>(got));
    }
    return reply.find("101") != std::string::npos;
}

bool Hud::send_text(const std::string& value) {
    if (socket_ == no_socket) return false;
    std::vector<std::uint8_t> frame;
    frame.push_back(0x81);
    const size_t size = value.size();
    if (size < 126) {
        frame.push_back(0x80 | static_cast<std::uint8_t>(size));
    } else if (size <= 0xffff) {
        frame.push_back(0x80 | 126);
        frame.push_back(static_cast<std::uint8_t>(size >> 8));
        frame.push_back(static_cast<std::uint8_t>(size));
    } else {
        frame.push_back(0x80 | 127);
        for (int shift = 56; shift >= 0; shift -= 8)
            frame.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(size) >> shift));
    }
    std::uint8_t mask[4];
    for (auto& byte : mask) byte = static_cast<std::uint8_t>(rand() & 0xff);
    frame.insert(frame.end(), mask, mask + 4);
    const size_t offset = frame.size();
    frame.resize(offset + size);
    for (size_t i = 0; i < size; ++i) frame[offset + i] = static_cast<std::uint8_t>(value[i]) ^ mask[i & 3];
    size_t sent = 0;
    while (sent < frame.size()) {
        const int got = send(socket_, reinterpret_cast<const char*>(frame.data() + sent),
                             static_cast<int>((std::min<size_t>)(frame.size() - sent, 65536)), 0);
        if (got <= 0) return false;
        sent += static_cast<size_t>(got);
    }
    return true;
}

bool Hud::pump(int timeout_ms) {
    if (socket_ == no_socket) return false;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(static_cast<SOCKET>(socket_), &set);
    timeval wait{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    if (select(0, &set, nullptr, nullptr, &wait) <= 0) return true;
    std::uint8_t header[2];
    if (recv(socket_, reinterpret_cast<char*>(header), 2, MSG_PEEK) != 2) return false;
    const int length = header[1] & 0x7f;
    bool masked = (header[1] & 0x80) != 0;
    if (recv(socket_, reinterpret_cast<char*>(header), 2, 0) != 2) return false;
    size_t size = static_cast<size_t>(length);
    if (length == 126) {
        std::uint8_t extended[2];
        if (recv(socket_, reinterpret_cast<char*>(extended), 2, 0) != 2) return false;
        size = (static_cast<size_t>(extended[0]) << 8) | extended[1];
    } else if (length == 127) {
        std::uint8_t extended[8];
        if (recv(socket_, reinterpret_cast<char*>(extended), 8, 0) != 8) return false;
        size = 0;
        for (const auto byte : extended) size = (size << 8) | byte;
    }
    if (masked && recv(socket_, reinterpret_cast<char*>(header), 4, 0) != 4) return false;
    std::vector<std::uint8_t> body(size);
    size_t read = 0;
    while (read < size) {
        const int part = recv(socket_, reinterpret_cast<char*>(body.data() + read),
                              static_cast<int>((std::min<size_t>)(size - read, 65536)), 0);
        if (part <= 0) return false;
        read += static_cast<size_t>(part);
    }
    return true;
}

bool Hud::evaluate(const std::string& script) {
    const int id = ++sequence_;
    const std::string message = "{\"id\":" + std::to_string(id) +
        ",\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":" + json_string(script) +
        ",\"returnByValue\":true,\"awaitPromise\":false}}";
    if (!send_text(message)) return false;
    pump(40);
    return true;
}

void Hud::install(const std::string& state) {
    evaluate(payload());
    if (!state.empty()) evaluate(std::string("window.__sightApply&&window.__sightApply(") + state + ")");
}

namespace {

std::string payload() {
    static const char* script = R"JS((function(){
if (window.__sightApply) { window.__sightMount && window.__sightMount(); return 1; }
var old = document.getElementById('__sight');
if (old) old.remove();
var css = document.getElementById('__sight_css');
if (!css) {
  css = document.createElement('style');
  css.id = '__sight_css';
  css.textContent = '#__sight{pointer-events:none}#__sight .piece{position:absolute;width:50%;height:50%;overflow:hidden}' +
    '#__sight .piece img{position:absolute;width:200%;height:200%}';
  document.head.appendChild(css);
}
var root = document.createElement('div');
root.id = '__sight';
var sight = document.createElement('div');
sight.style.cssText = 'position:absolute;left:0;top:0;transform:translate(-50%,-50%)';
var boxes = [], images = [];
for (var i = 0; i < 4; ++i) {
  var box = document.createElement('div');
  box.className = 'piece';
  var image = document.createElement('img');
  box.appendChild(image);
  sight.appendChild(box);
  boxes.push(box); images.push(image);
}
var dot = document.createElement('div');
sight.appendChild(dot);
root.appendChild(sight);
var spread = 0, state = null, hot = false, armed = false, current = '', port = 0, test = false, layer = null;

function mount() {
  var wrap = document.querySelector('.hud-aim-crosshair__crosshair-wrapper');
  if (!wrap) {
    if (!test) return false;
    if (!layer || !layer.isConnected) {
      layer = document.createElement('div');
      layer.id = '__sight_aim';
      layer.style.cssText = 'position:fixed;left:0;top:0;width:100%;height:100%;z-index:2147483000;pointer-events:none';
      var hub = document.createElement('div');
      hub.style.cssText = 'position:absolute;left:50%;top:50%;width:0;height:0';
      layer.appendChild(hub);
      document.body.appendChild(layer);
    }
    wrap = layer.firstChild;
  }
  if (root.parentNode !== wrap) wrap.appendChild(root);
  var ids = ['.hud-aim-crosshair__crosshair', '.hud-aim-crosshair__spread-container', '.hud-aim-crosshair__arrows'];
  for (var i = 0; i < ids.length; ++i) {
    var node = wrap.querySelector(ids[i]);
    if (node) node.style.setProperty('visibility', 'hidden', 'important');
  }
  return true;
}

function paint() {
  if (!state || !mount()) return;
  var k = window.innerHeight / 1080;
  var size = state.size * k, gap = size * state.gap / 200;
  var push = gap + spread;
  var dotSize = Math.max(state.dot * k, size * state.hole / 100), outline = state.outline * k;
  var active = document.querySelector('.hud-aim-crosshair__active');
  var hidden = !state.enabled || !state.url || (active && active.className.indexOf('_hidden') >= 0);
  root.style.cssText = 'position:absolute;left:50%;top:50%;width:0;height:0;z-index:5;' +
    'transform:translate(' + (state.offsetX * k) + 'px,' + (state.offsetY * k) + 'px);' +
    'opacity:' + state.opacity + ';' + (hidden ? 'display:none;' : 'display:block;') +
    (outline > 0 ? 'filter:drop-shadow(0 0 ' + outline + 'px rgba(0,0,0,.85)) drop-shadow(0 0 ' + outline + 'px rgba(0,0,0,.85));' : '');
  sight.style.cssText = 'position:absolute;left:0;top:0;transform:translate(-50%,-50%);width:' + size + 'px;height:' + size + 'px';
  var filter = hot && state.hitFlash ? state.hitArm : state.arm;
  for (var i = 0; i < 4; ++i) {
    var left = i % 2 === 0, top = i < 2;
    var x = left ? -push : push, y = top ? -push : push;
    boxes[i].style.cssText = 'position:absolute;width:50%;height:50%;overflow:hidden;' +
      'left:' + (left ? 0 : '50%') + ';top:' + (top ? 0 : '50%') + ';' +
      'transform:translate(' + x + 'px,' + y + 'px)';
    var img = images[i];
    img.style.cssText = 'position:absolute;width:200%;height:200%;' +
      (left ? 'left:0;' : 'right:0;') + (top ? 'top:0;' : 'bottom:0;');
    img.style.setProperty('filter', filter, 'important');
    if (img.getAttribute('src') !== state.url) img.src = state.url;
  }
  dot.style.cssText = 'position:absolute;left:50%;top:50%;transform:translate(-50%,-50%);border-radius:50%;z-index:2;' +
    'width:' + dotSize + 'px;height:' + dotSize + 'px;' + (dotSize > 0 ? '' : 'display:none;') +
    'background:' + (hot && state.hitFlash ? state.hitDot : state.dotColor);
}

function report(kill) {
  try {
    var request = new XMLHttpRequest();
    request.open('POST', 'http://127.0.0.1:' + port + '/hit', true);
    request.setRequestHeader('Content-Type', 'text/plain');
    request.send('kill=' + (kill ? 1 : 0));
  } catch (error) {}
  if (!state || !state.hitFlash) return;
  hot = true;
  paint();
  setTimeout(function () { hot = false; paint(); }, 150);
}

var watching = null;

function classes() {
  var node = document.querySelector('.hud-aim-crosshair');
  if (!node || watching === node) return;
  watching = node;
  current = node.className;
  new MutationObserver(function () {
    var now = node.className;
    if (now === current) return;
    var added = now.replace(current, '');
    current = now;
    if (added.indexOf('_kill') >= 0) report(true);
    else if (added.indexOf('_hit') >= 0 && (!state || !state.killOnly)) report(false);
  }).observe(node, { attributes: true, attributeFilter: ['class'] });
}

function frame() {
  var node = document.querySelector('.hud-aim-crosshair__spread-container');
  if (node && state) {
    var width = node.getBoundingClientRect().width;
    var rest = 0.0067 * window.innerHeight;
    var offset = width > 0 ? Math.max(0, width / 2 - rest) : 0;
    if (Math.abs(offset - spread) > 0.05) { spread = offset; paint(); }
  }
  requestAnimationFrame(frame);
}

function beat() { classes(); if (state) paint(); }

window.__sightMount = beat;
window.__sightAim = {
  setAim: function (value) {
    test = !!value;
    if (!test && layer) { layer.remove(); layer = null; }
    paint();
  },
  setSpread: function (value) { spread = Number(value) || 0; paint(); }
};
window.__sightApply = function (next) {
  state = next;
  port = next.port;
  if (!armed) { armed = true; frame(); setInterval(beat, 1000); }
  beat();
};
window.__sightApply({ enabled: true, url: '', size: 26, gap: 18, hole: 18, dot: 0, opacity: 1,
  arm: 'brightness(0) invert(1)', dotColor: 'rgba(255,255,255,1)', outline: 1,
  offsetX: 0, offsetY: 0, hitFlash: true, hitArm: 'brightness(0) invert(1)',
  hitDot: 'rgba(255,71,56,1)', killOnly: false, port: 0 });
return 1;
})())JS";
    static const std::string value = script;
    return value;
}

}
}
