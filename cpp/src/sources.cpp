#include "sources.hpp"
#include "version.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace hd2 {

namespace {

void ensure_wsa_sources() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
}

bool has_source(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

} // namespace

SourceManager::SourceManager(std::filesystem::path bridge_dir)
    : bridge_dir_(std::move(bridge_dir)) {}

void SourceManager::start(const AppConfig& cfg, SampleCallback on_sample, DirectEventCallback on_event) {
    stop();
    on_sample_ = std::move(on_sample);
    on_event_ = std::move(on_event);
    stop_req_.store(false);
    running_.store(true);

    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        stats_.clear();
    }

    bool mdl3_on = has_source(cfg.sources.enabled, "mdl3") ||
                   has_source(cfg.sources.enabled, "game_bridge") ||
                   has_source(cfg.sources.enabled, "bridge_file");
    if (mdl3_on) {
        threads_.emplace_back(&SourceManager::run_bridge_file, this);
        threads_.emplace_back(&SourceManager::run_udp, this, cfg.hook.host, cfg.hook.port);
    }
    if (has_source(cfg.sources.enabled, "vision")) {
        threads_.emplace_back(&SourceManager::run_vision, this, cfg.vision);
    }
}

void SourceManager::stop() {
    if (!running_.load()) return;
    stop_req_.store(true);
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
    running_.store(false);
    std::lock_guard<std::mutex> lk(stat_mu_);
    for (auto& [_, st] : stats_) {
        st.running = false;
        st.receiving = false;
    }
}

std::vector<SourceStatus> SourceManager::statuses(const AppConfig& cfg) const {
    struct Meta { const char* id; const char* name; const char* desc; };
    static constexpr Meta kCatalog[] = {
        {"mdl3", "MDL3 游戏内桥", "自动监听 bridge_state.json 与 UDP 47777（优先 HD2Data）"},
        {"vision", "HUD 视觉识别", "只读截屏采样指定血条区域（不注入游戏进程）"},
    };
    double now = monotonic_now();
    std::lock_guard<std::mutex> lk(stat_mu_);
    std::vector<SourceStatus> out;
    for (const auto& m : kCatalog) {
        SourceStatus st;
        st.id = m.id;
        st.name = m.name;
        st.description = m.desc;
        if (std::string(m.id) == "mdl3") {
            st.enabled = has_source(cfg.sources.enabled, "mdl3") ||
                         has_source(cfg.sources.enabled, "game_bridge") ||
                         has_source(cfg.sources.enabled, "bridge_file");
        } else {
            st.enabled = has_source(cfg.sources.enabled, m.id);
        }
        auto it = stats_.find(m.id);
        if (it != stats_.end()) {
            st.running = it->second.running;
            st.last_rx = it->second.last_rx;
            st.packets = it->second.packets;
            st.detail = it->second.detail;
            st.receiving = st.running && st.last_rx > 0.0 && (now - st.last_rx) <= cfg.hook.timeout_s;
        }
        if (!st.running) {
            bool bridge_file_live = false;
            if (std::string(m.id) == "mdl3") {
                std::error_code ec;
                auto p = bridge_dir_ / L"bridge_state.json";
                if (std::filesystem::exists(p, ec)) {
                    auto ft = std::filesystem::last_write_time(p, ec);
                    if (!ec) {
                        auto age = std::chrono::duration_cast<std::chrono::seconds>(
                            std::filesystem::file_time_type::clock::now() - ft).count();
                        if (age >= -5 && age <= 5) bridge_file_live = true;
                    }
                }
            }
            if (bridge_file_live) {
                st.detail = "游戏桥已在线（bridge_state.json 实时更新中），请点击「开始检测」";
            } else {
                st.detail = st.enabled ? "未启动检测（请在概览页或下方点击「开始检测」）" : "未启用";
            }
        }
        out.push_back(std::move(st));
    }
    return out;
}

void SourceManager::parse_json_payload(const std::string& text, const std::string& src_name) {
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text);
    } catch (...) {
        return;
    }
    if (!j.is_object()) return;

    double now = monotonic_now();

    // MDL3 wire protocol: ev = "hello" | "heartbeat" | "bye" | "state"
    std::string wire_ev = j.value("ev", "");
    if (wire_ev == "hello" || wire_ev == "heartbeat" || wire_ev == "bye") {
        // Invariant: heartbeat NEVER renews state freshness (does not update last_rx)
        std::string b = j.value("build", "");
        std::string m = j.value("mode", "");
        std::string tr = j.value("transport", "");
        std::string det = j.value("detail", "");
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_[src_name];
        st.detail = wire_ev + " [" + b + "/" + m + (tr.empty() ? "" : ("/" + tr)) + "]" +
                    (det.empty() ? "" : (" " + det));
        return;
    }

    // Direct event format: {"event": "damage", "severity": 20} or {"kind": "death"}
    std::string ev_type = j.value("event", j.value("kind", ""));
    if (!ev_type.empty() && ev_type != "state") {
        Event ev;
        ev.t = now;
        ev.source = src_name;
        if (ev_type == "damage") {
            ev.kind = EventKind::Damage;
            ev.severity = j.value("severity", j.value("value", 15.0));
        } else if (ev_type == "limb_injury") {
            ev.kind = EventKind::LimbInjury;
            ev.slot = j.value("slot", 0);
            ev.bleeding = j.value("bleeding", false);
            ev.limb_name = j.value("name", "");
        } else if (ev_type == "death") {
            ev.kind = EventKind::Death;
        } else if (ev_type == "revive") {
            ev.kind = EventKind::Revive;
        } else if (ev_type == "low_health") {
            ev.kind = EventKind::LowHealth;
            ev.ratio = j.value("ratio", 0.25);
        } else {
            return;
        }
        if (on_event_) on_event_(ev);
        return;
    }

    // State telemetry format (from Lua bridge / fake_addon / state packet)
    StateSample sample;
    sample.t = now;
    sample.source = src_name;

    if (j.contains("hp") && j["hp"].is_number()) {
        double hp = j["hp"].get<double>();
        if (j.contains("hp_max") && j["hp_max"].is_number()) {
            double mhp = j["hp_max"].get<double>();
            if (mhp > 0.0) hp = hp / mhp;
        } else if (j.contains("max_hp") && j["max_hp"].is_number()) {
            double mhp = j["max_hp"].get<double>();
            if (mhp > 0.0) hp = hp / mhp;
        } else if (hp > 1.0) {
            hp = hp / 100.0;
        }
        sample.hp = std::clamp(hp, 0.0, 1.0);
    }
    if (j.contains("injuries") && j["injuries"].is_array()) {
        for (const auto& v : j["injuries"]) {
            if (v.is_number()) sample.injuries.push_back(v.get<double>());
            else if (v.is_boolean()) sample.injuries.push_back(v.get<bool>() ? 1.0 : 0.0);
        }
    } else if (j.contains("limbs") && j["limbs"].is_array()) {
        for (const auto& v : j["limbs"]) {
            if (v.is_number()) sample.injuries.push_back(v.get<double>());
            else if (v.is_boolean()) sample.injuries.push_back(v.get<bool>() ? 1.0 : 0.0);
        }
    }
    if (j.contains("bleeding")) {
        if (j["bleeding"].is_boolean()) sample.bleeding = j["bleeding"].get<bool>() ? 1.0 : 0.0;
        else if (j["bleeding"].is_number()) sample.bleeding = j["bleeding"].get<double>();
    }
    if (j.contains("life") && j["life"].is_string()) {
        sample.life = j["life"].get<std::string>();
    }
    if (j.contains("effects") && j["effects"].is_array()) {
        for (const auto& ef : j["effects"]) {
            if (ef.is_string()) sample.effects.push_back(ef.get<std::string>());
        }
    }
    if (j.contains("build") && j["build"].is_string()) {
        sample.build_tag = j["build"].get<std::string>();
    }
    if (j.contains("dead")) {
        if (j["dead"].is_boolean()) sample.death_score = j["dead"].get<bool>() ? 1.0 : 0.0;
        else if (j["dead"].is_number()) sample.death_score = j["dead"].get<double>();
    } else if (!sample.life.empty()) {
        sample.death_score = (sample.life == "dead") ? 1.0 : 0.0;
    } else if (j.contains("alive") && j["alive"].is_boolean()) {
        sample.death_score = j["alive"].get<bool>() ? 0.0 : 1.0;
    } else if (j.contains("death") && j["death"].is_number()) {
        sample.death_score = j["death"].get<double>();
    }

    // Only real state samples renew freshness!
    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_[src_name];
        st.last_rx = now;
        st.packets++;
    }
    if (on_sample_) on_sample_(sample);
}

void SourceManager::run_udp(std::string host, int port) {
    ensure_wsa_sources();
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        std::lock_guard<std::mutex> lk(stat_mu_);
        stats_["game_bridge"].detail = "UDP 套接字创建失败";
        return;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_["mdl3"];
        st.running = true;
        if (st.detail.empty()) st.detail = "监听 bridge_state.json + UDP " + std::to_string(port);
    }

    char buf[8192];
    while (!stop_req_.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{0, 50000};
        if (select(0, &rfds, nullptr, nullptr, &tv) > 0 && FD_ISSET(s, &rfds)) {
            int n = recvfrom(s, buf, sizeof(buf) - 1, 0, nullptr, nullptr);
            if (n > 0) {
                buf[n] = '\0';
                parse_json_payload(std::string(buf, (size_t)n), "mdl3");
            }
        }
    }
    closesocket(s);
}

void SourceManager::run_bridge_file() {
    auto primary_path = bridge_dir_ / L"bridge_state.json";
    auto legacy_path = bridge_dir_ / L"state.json";
    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_["mdl3"];
        st.running = true;
        st.detail = "监听 bridge_state.json + UDP";
    }
    std::string last_content;
    while (!stop_req_.load()) {
        std::error_code ec;
        auto target = std::filesystem::exists(primary_path, ec) ? primary_path : legacy_path;
        if (std::filesystem::exists(target, ec)) {
            std::ifstream ifs(target, std::ios::binary);
            if (ifs) {
                std::ostringstream oss;
                oss << ifs.rdbuf();
                std::string body = oss.str();
                if (!body.empty() && body != last_content) {
                    last_content = body;
                    parse_json_payload(body, "mdl3");
                }
            }
        }
        Sleep(50);
    }
}

void SourceManager::run_http(int port) {
    ensure_wsa_sources();
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return;
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(s, 4) == SOCKET_ERROR) {
        closesocket(s);
        std::lock_guard<std::mutex> lk(stat_mu_);
        stats_["http"].detail = "HTTP 端口 " + std::to_string(port) + " 绑定失败";
        return;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_["http"];
        st.running = true;
        st.detail = "监听 http://127.0.0.1:" + std::to_string(port) + "/event";
    }

    while (!stop_req_.load()) {
        SOCKET c = accept(s, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            Sleep(40);
            continue;
        }
        DWORD timeout = 500;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        char buf[8192];
        int n = recv(c, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
            buf[n] = '\0';
            std::string req(buf, (size_t)n);
            auto body_pos = req.find("\r\n\r\n");
            if (body_pos != std::string::npos) {
                std::string body = req.substr(body_pos + 4);
                {
                    std::lock_guard<std::mutex> lk(stat_mu_);
                    auto& st = stats_["http"];
                    st.last_rx = monotonic_now();
                    st.packets++;
                }
                parse_json_payload(body, "http");
            }
            const char* resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\n\r\n{\"ok\":true}";
            send(c, resp, (int)std::strlen(resp), 0);
        }
        closesocket(c);
    }
    closesocket(s);
}

bool SourceManager::sample_hp_bar_gdi(const Box& box, double brightness_threshold, double& out_hp) {
    if (!box.is_valid()) return false;
    HDC hdc_screen = GetDC(nullptr);
    if (!hdc_screen) return false;
    HDC hdc_mem = CreateCompatibleDC(hdc_screen);
    HBITMAP hbm = CreateCompatibleBitmap(hdc_screen, box.w, box.h);
    if (!hdc_mem || !hbm) {
        if (hbm) DeleteObject(hbm);
        if (hdc_mem) DeleteDC(hdc_mem);
        ReleaseDC(nullptr, hdc_screen);
        return false;
    }
    HGDIOBJ old = SelectObject(hdc_mem, hbm);
    BOOL ok = BitBlt(hdc_mem, 0, 0, box.w, box.h, hdc_screen, box.x, box.y, SRCCOPY);
    SelectObject(hdc_mem, old);

    std::vector<uint8_t> pixels((size_t)box.w * (size_t)box.h * 4);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = box.w;
    bi.bmiHeader.biHeight = -box.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    if (ok && GetDIBits(hdc_mem, hbm, 0, (UINT)box.h, pixels.data(), &bi, DIB_RGB_COLORS)) {
        int filled_cols = 0;
        for (int x = 0; x < box.w; ++x) {
            double col_lum = 0.0;
            for (int y = 0; y < box.h; ++y) {
                size_t idx = ((size_t)y * (size_t)box.w + (size_t)x) * 4;
                double b = pixels[idx + 0];
                double g = pixels[idx + 1];
                double r = pixels[idx + 2];
                col_lum += (0.299 * r + 0.587 * g + 0.114 * b);
            }
            col_lum /= (double)box.h;
            if (col_lum >= brightness_threshold) ++filled_cols;
        }
        out_hp = (double)filled_cols / (double)box.w;
    } else {
        ok = FALSE;
    }

    DeleteObject(hbm);
    DeleteDC(hdc_mem);
    ReleaseDC(nullptr, hdc_screen);
    return ok != FALSE;
}

void SourceManager::run_vision(VisionConfig vcfg) {
    {
        std::lock_guard<std::mutex> lk(stat_mu_);
        auto& st = stats_["vision"];
        st.running = true;
        st.detail = (vcfg.hp_bar && vcfg.hp_bar->is_valid())
            ? ("GDI 血条采样 " + std::to_string(vcfg.hp_bar->w) + "x" + std::to_string(vcfg.hp_bar->h))
            : "尚未设置血条区域（请在事件源页配置）";
    }
    int interval_ms = std::clamp((int)(1000.0 / std::max(1.0, vcfg.fps)), 33, 1000);
    while (!stop_req_.load()) {
        if (vcfg.hp_bar && vcfg.hp_bar->is_valid()) {
            double hp = 0.0;
            if (sample_hp_bar_gdi(*vcfg.hp_bar, vcfg.brightness, hp)) {
                {
                    std::lock_guard<std::mutex> lk(stat_mu_);
                    auto& st = stats_["vision"];
                    st.last_rx = monotonic_now();
                    st.packets++;
                }
                StateSample sample;
                sample.t = monotonic_now();
                sample.hp = hp;
                sample.source = "vision";
                if (on_sample_) on_sample_(sample);
            }
        }
        Sleep((DWORD)interval_ms);
    }
}

} // namespace hd2
