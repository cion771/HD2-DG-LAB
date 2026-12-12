#include "device.hpp"
#include "version.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <random>
#include <sstream>

namespace hd2 {

namespace {

inline constexpr const char* QR_PREFIX = "https://www.dungeon-lab.com/app-download.php#DGLAB-SOCKET#";
inline constexpr size_t SAFE_FRAME_CHARS = 1880;
inline constexpr size_t MAX_HTTP_HEADER_BYTES = 8192;
inline constexpr uint64_t MAX_WS_PAYLOAD_BYTES = 65536;
inline constexpr size_t MAX_RECV_BUF_BYTES = 131072;
inline constexpr size_t MAX_WS_CLIENTS = 8;

void ensure_wsa() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}

// Minimal RFC 3174 SHA-1 for RFC 6455 WebSocket Sec-WebSocket-Accept
std::array<uint8_t, 20> sha1(const std::string& input) {
    auto rol = [](uint32_t v, int bits) -> uint32_t { return (v << bits) | (v >> (32 - bits)); };
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;

    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bit_len = (uint64_t)msg.size() * 8;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0x00);
    for (int i = 7; i >= 0; --i) msg.push_back((uint8_t)((bit_len >> (i * 8)) & 0xFF));

    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)msg[off + i * 4] << 24) |
                   ((uint32_t)msg[off + i * 4 + 1] << 16) |
                   ((uint32_t)msg[off + i * 4 + 2] << 8) |
                   ((uint32_t)msg[off + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t temp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    std::array<uint8_t, 20> out{};
    uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = (uint8_t)((hs[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (uint8_t)((hs[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((hs[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(hs[i] & 0xFF);
    }
    return out;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)data[i]) << 16;
        if (i + 1 < len) v |= ((uint32_t)data[i + 1]) << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(kTab[(v >> 18) & 63]);
        out.push_back(kTab[(v >> 12) & 63]);
        out.push_back(i + 1 < len ? kTab[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < len ? kTab[v & 63] : '=');
    }
    return out;
}

std::string cmd_strength(const std::string& ch, int value, int mode = 2) {
    int idx = (ch == "B" || ch == "b") ? 2 : 1;
    value = std::clamp(value, 0, 200);
    return "strength-" + std::to_string(idx) + "+" + std::to_string(mode) + "+" + std::to_string(value);
}

std::string cmd_clear(const std::string& ch) {
    int idx = (ch == "B" || ch == "b") ? 2 : 1;
    return "clear-" + std::to_string(idx);
}

std::string cmd_pulse(const std::string& ch, const std::vector<std::string>& units) {
    std::string tag = (ch == "B" || ch == "b") ? "B" : "A";
    std::string out = "pulse-" + tag + ":[";
    for (size_t i = 0; i < units.size(); ++i) {
        if (i > 0) out.push_back(',');
        out.push_back('"');
        out += units[i];
        out.push_back('"');
    }
    out.push_back(']');
    return out;
}

// Non-blocking aware send_all: waits on WSAEWOULDBLOCK up to a short deadline, returns false on failure
bool send_all(SOCKET s, const char* data, size_t len) {
    size_t sent = 0;
    double deadline = monotonic_now() + 0.5;
    while (sent < len) {
        int chunk = (int)std::min<size_t>(len - sent, 65536);
        int n = send(s, data + sent, chunk, 0);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        int werr = WSAGetLastError();
        if (n == SOCKET_ERROR && werr == WSAEWOULDBLOCK) {
            double rem = deadline - monotonic_now();
            if (rem <= 0.0) return false;
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{};
            tv.tv_sec = (long)rem;
            tv.tv_usec = (long)((rem - (double)tv.tv_sec) * 1000000.0);
            if (select(0, nullptr, &wfds, nullptr, &tv) <= 0) return false;
            continue;
        }
        return false;
    }
    return true;
}

std::string json_str_field(const nlohmann::json& j, const char* key, const std::string& def = {}) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_string()) return def;
    return j[key].get<std::string>();
}

} // namespace

std::string detect_lan_ip() {
    static std::mutex cache_mu;
    static std::string cached_ip = "127.0.0.1";
    static double cached_t = -100.0;

    double now = monotonic_now();
    {
        std::lock_guard<std::mutex> lk(cache_mu);
        if (now - cached_t < 3.0) {
            return cached_ip;
        }
    }

    ensure_wsa();
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    std::string result = "127.0.0.1";
    if (s != INVALID_SOCKET) {
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(80);
        inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);
        if (connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == 0) {
            sockaddr_in local{};
            int len = sizeof(local);
            if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
                char ip[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, &local.sin_addr, ip, sizeof(ip))) {
                    result = ip;
                }
            }
        }
        closesocket(s);
    }

    std::lock_guard<std::mutex> lk(cache_mu);
    cached_ip = result;
    cached_t = now;
    return result;
}

std::string generate_uuid_v4() {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dis;
    uint64_t a = dis(gen), b = dis(gen);
    a = (a & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    b = (b & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char buf[37];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                  (uint32_t)(a >> 32), (uint16_t)(a >> 16), (uint16_t)a,
                  (uint16_t)(b >> 48), (unsigned long long)(b & 0xFFFFFFFFFFFFULL));
    return buf;
}

// ------------------------------------------------------------------ MockDevice
bool MockDevice::start(std::string&) {
    std::lock_guard<std::mutex> lk(mu_);
    state_.connected = true;
    state_.status = "Mock 已就绪（无真实硬件）";
    state_.limit_a = 100;
    state_.limit_b = 100;
    state_.strength_a = 0;
    state_.strength_b = 0;
    state_.app_count = 1;
    return true;
}

void MockDevice::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    state_.connected = false;
    state_.status = "已停止";
    state_.strength_a = 0;
    state_.strength_b = 0;
    state_.app_count = 0;
}

void MockDevice::set_strength(const std::string& channel, int value) {
    std::lock_guard<std::mutex> lk(mu_);
    value = std::clamp(value, 0, 200);
    if (channel == "A" || channel == "both") state_.strength_a = std::min(value, state_.limit_a);
    if (channel == "B" || channel == "both") state_.strength_b = std::min(value, state_.limit_b);
}

void MockDevice::send_pulse(const std::string&, const std::vector<std::string>&) {}
void MockDevice::clear_queue(const std::string&) {}

void MockDevice::mute() {
    std::lock_guard<std::mutex> lk(mu_);
    state_.strength_a = 0;
    state_.strength_b = 0;
}

DeviceState MockDevice::state() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_;
}

// ----------------------------------------------------------- DgLabSocketDevice
DgLabSocketDevice::DgLabSocketDevice(std::string host, int port, std::string advertise_ip, EventCallback on_event)
    : host_(std::move(host)),
      port_(port),
      advertise_ip_(std::move(advertise_ip)),
      client_id_(generate_uuid_v4()),
      on_event_(std::move(on_event)) {
    state_.status = "未启动";
    state_.limit_a = 100;
    state_.limit_b = 100;
}

std::string DgLabSocketDevice::ws_url() const {
    std::string ip = advertise_ip_.empty() ? detect_lan_ip() : advertise_ip_;
    return "ws://" + ip + ":" + std::to_string(port_) + "/" + client_id_;
}

std::string DgLabSocketDevice::qr_payload() const {
    return std::string(QR_PREFIX) + ws_url();
}

DeviceState DgLabSocketDevice::state() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    return state_;
}

bool DgLabSocketDevice::start(std::string& err) {
    if (running_.load()) return true;
    ensure_wsa();

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        err = "无法创建 WebSocket 套接字";
        return false;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port_);
    if (host_.empty() || host_ == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
        addr.sin_addr.s_addr = INADDR_ANY;
    }

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        err = "WebSocket 端口 " + std::to_string(port_) + " 绑定失败（可能被占用）";
        closesocket(s);
        return false;
    }
    if (listen(s, 8) == SOCKET_ERROR) {
        err = "WebSocket 监听失败";
        closesocket(s);
        return false;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    // Clear any stale outbound messages from previous session
    {
        std::lock_guard<std::mutex> lk(out_mu_);
        outbound_.clear();
    }

    listen_sock_ = (uintptr_t)s;
    stop_req_.store(false);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        state_.connected = false;
        state_.status = "等待手机 App 扫码连接";
        state_.app_count = 0;
    }
    thread_ = std::thread(&DgLabSocketDevice::run_loop, this);
    log_info("DG-LAB WebSocket 服务已启动：" + ws_url());
    return true;
}

void DgLabSocketDevice::stop() {
    if (!running_.load()) return;
    // Request loop exit: run_loop() synchronously flushes strength-0 + clear-1/2 before closing sockets
    stop_req_.store(true);
    if (thread_.joinable()) thread_.join();
    if (listen_sock_ != ~uintptr_t(0)) {
        closesocket((SOCKET)listen_sock_);
        listen_sock_ = ~uintptr_t(0);
    }
    {
        std::lock_guard<std::mutex> lk(out_mu_);
        outbound_.clear();
    }
    running_.store(false);
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        state_.connected = false;
        state_.status = "已停止";
        state_.strength_a = 0;
        state_.strength_b = 0;
        state_.app_count = 0;
    }
}

void DgLabSocketDevice::queue_outbound(const std::string& type, const std::string& msg) {
    std::lock_guard<std::mutex> lk(out_mu_);
    if (outbound_.size() > 512) outbound_.erase(outbound_.begin(), outbound_.begin() + 256);
    outbound_.emplace_back(type, msg);
}

void DgLabSocketDevice::set_strength(const std::string& channel, int value) {
    value = std::clamp(value, 0, 200);
    if (channel == "A" || channel == "both") {
        queue_outbound("msg", cmd_strength("A", value, 2));
        std::lock_guard<std::mutex> lk(state_mu_);
        state_.strength_a = value;
    }
    if (channel == "B" || channel == "both") {
        queue_outbound("msg", cmd_strength("B", value, 2));
        std::lock_guard<std::mutex> lk(state_mu_);
        state_.strength_b = value;
    }
}

void DgLabSocketDevice::send_pulse(const std::string& channel, const std::vector<std::string>& units) {
    if (units.empty()) return;
    auto send_ch = [&](const std::string& ch) {
        std::vector<std::string> batch;
        for (const auto& u : units) {
            batch.push_back(u);
            if (batch.size() >= 80 || cmd_pulse(ch, batch).size() > SAFE_FRAME_CHARS - 200) {
                queue_outbound("msg", cmd_pulse(ch, batch));
                batch.clear();
            }
        }
        if (!batch.empty()) queue_outbound("msg", cmd_pulse(ch, batch));
    };
    if (channel == "both") {
        send_ch("A");
        send_ch("B");
    } else {
        send_ch(channel);
    }
}

void DgLabSocketDevice::clear_queue(const std::string& channel) {
    if (channel == "A" || channel == "both") queue_outbound("msg", cmd_clear("A"));
    if (channel == "B" || channel == "both") queue_outbound("msg", cmd_clear("B"));
}

void DgLabSocketDevice::mute() {
    set_strength("A", 0);
    set_strength("B", 0);
    clear_queue("A");
    clear_queue("B");
}

bool DgLabSocketDevice::send_ws_frame(uintptr_t sock, uint8_t opcode, const std::string& payload) {
    if (sock == ~uintptr_t(0)) return false;
    std::string frame;
    frame.push_back((char)(0x80 | (opcode & 0x0F)));
    size_t len = payload.size();
    if (len < 126) {
        frame.push_back((char)len);
    } else if (len <= 0xFFFF) {
        frame.push_back((char)126);
        frame.push_back((char)((len >> 8) & 0xFF));
        frame.push_back((char)(len & 0xFF));
    } else {
        frame.push_back((char)127);
        for (int i = 7; i >= 0; --i) frame.push_back((char)((len >> (i * 8)) & 0xFF));
    }
    frame += payload;
    return send_all((SOCKET)sock, frame.data(), frame.size());
}

bool DgLabSocketDevice::send_raw_json(uintptr_t sock, const std::string& json_str) {
    return send_ws_frame(sock, 0x1, json_str);
}

void DgLabSocketDevice::handle_http_upgrade(Client& c) {
    auto pos = c.recv_buf.find("\r\n\r\n");
    if (pos == std::string::npos) {
        if (c.recv_buf.size() > MAX_HTTP_HEADER_BYTES) {
            closesocket((SOCKET)c.sock);
            c.sock = ~uintptr_t(0);
        }
        return;
    }
    if (pos > MAX_HTTP_HEADER_BYTES) {
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
        return;
    }
    std::string req = c.recv_buf.substr(0, pos);
    c.recv_buf.erase(0, pos + 4);

    std::istringstream iss(req);
    std::string req_line;
    if (!std::getline(iss, req_line)) {
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
        return;
    }
    if (!req_line.empty() && req_line.back() == '\r') req_line.pop_back();

    // Validate request line: GET /<client_id_> HTTP/1.1
    std::string method, target_path;
    {
        std::istringstream rl(req_line);
        rl >> method >> target_path;
    }
    auto qpos = target_path.find('?');
    if (qpos != std::string::npos) target_path.resize(qpos);
    std::string expected_path = "/" + client_id_;
    if (method != "GET" || target_path != expected_path) {
        const char* deny = "HTTP/1.1 403 Forbidden\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
        send_all((SOCKET)c.sock, deny, std::strlen(deny));
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
        return;
    }

    std::string ws_key;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string k = line.substr(0, colon);
        for (auto& ch : k) ch = (char)std::tolower((unsigned char)ch);
        if (k == "sec-websocket-key") {
            ws_key = line.substr(colon + 1);
            while (!ws_key.empty() && ws_key.front() == ' ') ws_key.erase(ws_key.begin());
            while (!ws_key.empty() && ws_key.back() == ' ') ws_key.pop_back();
        }
    }
    if (ws_key.empty()) {
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
        return;
    }
    auto digest = sha1(ws_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    std::string accept = base64_encode(digest.data(), digest.size());
    std::string resp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
    if (!send_all((SOCKET)c.sock, resp.data(), resp.size())) {
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
        return;
    }
    c.upgraded = true;
    c.target_id = generate_uuid_v4();

    nlohmann::json bind_msg = {
        {"type", "bind"},
        {"clientId", client_id_},
        {"targetId", c.target_id},
        {"message", "targetId"},
    };
    if (!send_raw_json(c.sock, bind_msg.dump())) {
        closesocket((SOCKET)c.sock);
        c.sock = ~uintptr_t(0);
    }
}

void DgLabSocketDevice::handle_json_message(Client& c, const std::string& text) {
    try {
        auto data = nlohmann::json::parse(text);
        if (!data.is_object()) return;

        std::string mtype = json_str_field(data, "type");
        std::string message = json_str_field(data, "message");

        if (mtype == "bind") {
            if (message == "DGLAB") {
                std::string app_target = json_str_field(data, "targetId", c.target_id);
                if (!app_target.empty()) c.target_id = app_target;
                nlohmann::json ok = {
                    {"type", "bind"},
                    {"clientId", client_id_},
                    {"targetId", c.target_id},
                    {"message", "200"},
                };
                if (!send_raw_json(c.sock, ok.dump())) {
                    closesocket((SOCKET)c.sock);
                    c.sock = ~uintptr_t(0);
                    return;
                }
                c.bound = true;
                // Zero channels to prompt App to report channel limits
                for (const char* ch : {"A", "B"}) {
                    nlohmann::json z = {
                        {"type", "msg"},
                        {"clientId", client_id_},
                        {"targetId", c.target_id},
                        {"message", cmd_strength(ch, 0, 2)},
                    };
                    if (!send_raw_json(c.sock, z.dump())) {
                        closesocket((SOCKET)c.sock);
                        c.sock = ~uintptr_t(0);
                        return;
                    }
                }
                log_info("DG-LAB App 已绑定 targetId=" + c.target_id);
            }
            return;
        }

        if (mtype == "msg") {
            if (message.rfind("strength-", 0) == 0) {
                int sa = 0, sb = 0, la = 100, lb = 100;
                if (std::sscanf(message.c_str(), "strength-%d+%d+%d+%d", &sa, &sb, &la, &lb) == 4) {
                    std::lock_guard<std::mutex> lk(state_mu_);
                    state_.strength_a = std::clamp(sa, 0, 200);
                    state_.strength_b = std::clamp(sb, 0, 200);
                    state_.limit_a = std::clamp(la, 0, 200);
                    state_.limit_b = std::clamp(lb, 0, 200);
                }
            } else if (message.rfind("feedback-", 0) == 0) {
                int btn = 0;
                if (std::sscanf(message.c_str(), "feedback-%d", &btn) == 1 && on_event_) {
                    Event ev;
                    ev.kind = EventKind::FeedbackButton;
                    ev.t = monotonic_now();
                    ev.button = btn;
                    ev.source = "dglab";
                    on_event_(ev);
                }
            }
        }
    } catch (...) {
        // Ignore malformed JSON / type errors without crashing the WebSocket thread
    }
}

void DgLabSocketDevice::handle_ws_frames(Client& c) {
    while (c.sock != ~uintptr_t(0) && c.recv_buf.size() >= 2) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(c.recv_buf.data());
        uint8_t opcode = p[0] & 0x0F;
        bool masked = (p[1] & 0x80) != 0;
        uint64_t plen = p[1] & 0x7F;
        size_t hdr = 2;
        if (plen == 126) {
            if (c.recv_buf.size() < 4) return;
            plen = ((uint64_t)p[2] << 8) | p[3];
            hdr = 4;
        } else if (plen == 127) {
            if (c.recv_buf.size() < 10) return;
            plen = 0;
            for (int i = 0; i < 8; ++i) plen = (plen << 8) | p[2 + i];
            hdr = 10;
        }
        // Check hard payload limit BEFORE computing hdr + mask_len + plen to prevent uint64 overflow & bad_alloc!
        if (plen > MAX_WS_PAYLOAD_BYTES) {
            send_ws_frame(c.sock, 0x8, {});
            closesocket((SOCKET)c.sock);
            c.sock = ~uintptr_t(0);
            return;
        }
        size_t mask_len = masked ? 4 : 0;
        size_t frame_total = hdr + mask_len + (size_t)plen;
        if (c.recv_buf.size() < frame_total) return;

        std::string payload;
        payload.resize((size_t)plen);
        const uint8_t* mask = masked ? (p + hdr) : nullptr;
        const uint8_t* body = p + hdr + mask_len;
        for (size_t i = 0; i < (size_t)plen; ++i) {
            payload[i] = masked ? (char)(body[i] ^ mask[i % 4]) : (char)body[i];
        }
        c.recv_buf.erase(0, frame_total);

        if (opcode == 0x8) { // Close
            send_ws_frame(c.sock, 0x8, {});
            closesocket((SOCKET)c.sock);
            c.sock = ~uintptr_t(0);
            return;
        } else if (opcode == 0x9) { // Ping -> Pong
            if (!send_ws_frame(c.sock, 0xA, payload)) {
                closesocket((SOCKET)c.sock);
                c.sock = ~uintptr_t(0);
                return;
            }
        } else if (opcode == 0x1) { // Text
            handle_json_message(c, payload);
        }
    }
}

void DgLabSocketDevice::run_loop() {
    std::vector<Client> clients;
    double last_hb = monotonic_now();

    try {
        while (!stop_req_.load()) {
            // Accept new connections (enforce MAX_WS_CLIENTS < FD_SETSIZE)
            SOCKET cs = accept((SOCKET)listen_sock_, nullptr, nullptr);
            if (cs != INVALID_SOCKET) {
                if (clients.size() >= MAX_WS_CLIENTS) {
                    closesocket(cs);
                } else {
                    u_long nb = 1;
                    ioctlsocket(cs, FIONBIO, &nb);
                    Client c;
                    c.sock = (uintptr_t)cs;
                    clients.push_back(std::move(c));
                }
            }

            // Poll sockets
            fd_set rfds;
            FD_ZERO(&rfds);
            for (const auto& c : clients) {
                if (c.sock != ~uintptr_t(0)) FD_SET((SOCKET)c.sock, &rfds);
            }
            timeval tv{0, 20000}; // 20ms
            if (!clients.empty()) {
                select(0, &rfds, nullptr, nullptr, &tv);
            } else {
                Sleep(20);
            }

            char buf[4096];
            for (auto& c : clients) {
                if (c.sock == ~uintptr_t(0)) continue;
                if (FD_ISSET((SOCKET)c.sock, &rfds)) {
                    int n = recv((SOCKET)c.sock, buf, sizeof(buf), 0);
                    if (n <= 0) {
                        int werr = WSAGetLastError();
                        if (n == 0 || werr != WSAEWOULDBLOCK) {
                            closesocket((SOCKET)c.sock);
                            c.sock = ~uintptr_t(0);
                            continue;
                        }
                    } else {
                        if (c.recv_buf.size() + (size_t)n > MAX_RECV_BUF_BYTES) {
                            closesocket((SOCKET)c.sock);
                            c.sock = ~uintptr_t(0);
                            continue;
                        }
                        c.recv_buf.append(buf, (size_t)n);
                        if (!c.upgraded) handle_http_upgrade(c);
                        if (c.upgraded && c.sock != ~uintptr_t(0)) handle_ws_frames(c);
                    }
                }
            }

            // Drain outbound messages
            std::vector<std::pair<std::string, std::string>> to_send;
            {
                std::lock_guard<std::mutex> lk(out_mu_);
                to_send.swap(outbound_);
            }
            double now = monotonic_now();
            if (now - last_hb >= 25.0) {
                last_hb = now;
                to_send.emplace_back("heartbeat", "200");
            }
            for (const auto& [type, msg] : to_send) {
                for (auto& c : clients) {
                    if (!c.bound || c.sock == ~uintptr_t(0)) continue;
                    nlohmann::json pkt = {
                        {"type", type},
                        {"clientId", client_id_},
                        {"targetId", c.target_id},
                        {"message", msg},
                    };
                    if (!send_raw_json(c.sock, pkt.dump())) {
                        closesocket((SOCKET)c.sock);
                        c.sock = ~uintptr_t(0);
                    }
                }
            }

            // Remove closed clients
            clients.erase(std::remove_if(clients.begin(), clients.end(),
                                         [](const Client& c) { return c.sock == ~uintptr_t(0); }),
                          clients.end());

            // Update bound count & connected state
            int bound_count = 0;
            for (const auto& c : clients) if (c.bound) ++bound_count;
            {
                std::lock_guard<std::mutex> lk(state_mu_);
                state_.app_count = bound_count;
                state_.connected = bound_count > 0;
                state_.status = bound_count > 0 ? "App 已绑定" : "等待手机 App 扫码连接";
            }
        }
    } catch (const std::exception& ex) {
        log_error(std::string("DG-LAB WebSocket 循环异常：") + ex.what());
    } catch (...) {
        log_error("DG-LAB WebSocket 循环发生未知异常");
    }

    // SAFETY.md: synchronously deliver strength-0 and clear-1/2 to every bound App BEFORE Close frame!
    static const std::string kShutdownMuteMsgs[4] = {
        cmd_strength("A", 0, 2),
        cmd_strength("B", 0, 2),
        cmd_clear("A"),
        cmd_clear("B"),
    };
    for (auto& c : clients) {
        if (c.sock != ~uintptr_t(0)) {
            if (c.bound) {
                for (const auto& m : kShutdownMuteMsgs) {
                    nlohmann::json pkt = {
                        {"type", "msg"},
                        {"clientId", client_id_},
                        {"targetId", c.target_id},
                        {"message", m},
                    };
                    if (!send_raw_json(c.sock, pkt.dump())) break;
                }
            }
            send_ws_frame(c.sock, 0x8, {});
            closesocket((SOCKET)c.sock);
        }
    }
}

} // namespace hd2
