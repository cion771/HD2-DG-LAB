#include "sources.hpp"
#include "version.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace hd2 {

namespace {

inline constexpr int MAX_VISION_W = 4096;
inline constexpr int MAX_VISION_H = 2048;
inline constexpr size_t MAX_VISION_PIXELS = 4ULL * 1024ULL * 1024ULL; // 16 MB max BGRA buffer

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

std::string json_str(const nlohmann::json& j, const char* key, const std::string& def = {}) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_string()) return def;
    return j[key].get<std::string>();
}

double json_num(const nlohmann::json& j, const char* key, double def = 0.0) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return def;
    double v = j[key].get<double>();
    return std::isfinite(v) ? v : def;
}

int json_int(const nlohmann::json& j, const char* key, int def = 0) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return def;
    double v = j[key].get<double>();
    if (!std::isfinite(v)) return def;
    return (int)v;
}

bool json_bool(const nlohmann::json& j, const char* key, bool def = false) {
    if (!j.is_object() || !j.contains(key)) return def;
    if (j[key].is_boolean()) return j[key].get<bool>();
    if (j[key].is_number()) return j[key].get<double>() != 0.0;
    return def;
}

} // namespace

SourceManager::SourceManager(std::filesystem::path bridge_dir)
    : bridge_dir_(std::move(bridge_dir)) {}

void SourceManager::update_vision(const VisionConfig& vcfg) {
    std::lock_guard<std::mutex> lk(vision_mu_);
    vision_cfg_ = vcfg;
}

void SourceManager::start(const AppConfig& cfg, SampleCallback on_sample, DirectEventCallback on_event) {
    stop();
    on_sample_ = std::move(on_sample);
    on_event_ = std::move(on_event);
    update_vision(cfg.vision);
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
        threads_.emplace_back(&SourceManager::run_bridge_file, this, cfg.hook.timeout_s);
        threads_.emplace_back(&SourceManager::run_udp, this, cfg.hook.host, cfg.hook.port);
    }
    if (has_source(cfg.sources.enabled, "vision")) {
        threads_.emplace_back(&SourceManager::run_vision, this);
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
    try {
        auto j = nlohmann::json::parse(text);
        if (!j.is_object()) return;

        double now = monotonic_now();

        // MDL3 wire protocol: ev = "hello" | "heartbeat" | "bye" | "state"
        std::string wire_ev = json_str(j, "ev");
        if (wire_ev == "hello" || wire_ev == "heartbeat" || wire_ev == "bye") {
            // Invariant: heartbeat NEVER renews state freshness (does not update last_rx)
            std::string b = json_str(j, "build");
            std::string m = json_str(j, "mode");
            std::string tr = json_str(j, "transport");
            std::string det = json_str(j, "detail");
            std::lock_guard<std::mutex> lk(stat_mu_);
            auto& st = stats_[src_name];
            st.detail = wire_ev + " [" + b + "/" + m + (tr.empty() ? "" : ("/" + tr)) + "]" +
                        (det.empty() ? "" : (" " + det));
            return;
        }

        // Direct event format: {"event": "damage", "severity": 20} or {"kind": "death"}
        std::string ev_type = json_str(j, "event");
        if (ev_type.empty()) ev_type = json_str(j, "kind");
        if (!ev_type.empty() && ev_type != "state") {
            Event ev;
            ev.t = now;
            ev.source = src_name;
            if (ev_type == "damage") {
                ev.kind = EventKind::Damage;
                ev.severity = std::clamp(json_num(j, "severity", json_num(j, "value", 15.0)), 0.0, 100.0);
            } else if (ev_type == "limb_injury") {
                ev.kind = EventKind::LimbInjury;
                ev.slot = std::clamp(json_int(j, "slot", 0), 0, 15);
                ev.bleeding = json_bool(j, "bleeding", false);
                ev.limb_name = json_str(j, "name");
            } else if (ev_type == "death") {
                ev.kind = EventKind::Death;
            } else if (ev_type == "revive") {
                ev.kind = EventKind::Revive;
            } else if (ev_type == "low_health") {
                ev.kind = EventKind::LowHealth;
                ev.ratio = std::clamp(json_num(j, "ratio", 0.25), 0.0, 1.0);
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
            if (std::isfinite(hp)) {
                if (j.contains("hp_max") && j["hp_max"].is_number()) {
                    double mhp = j["hp_max"].get<double>();
                    if (std::isfinite(mhp) && mhp > 0.0) hp = hp / mhp;
                } else if (j.contains("max_hp") && j["max_hp"].is_number()) {
                    double mhp = j["max_hp"].get<double>();
                    if (std::isfinite(mhp) && mhp > 0.0) hp = hp / mhp;
                } else if (hp > 1.0) {
                    hp = hp / 100.0;
                }
                sample.hp = std::clamp(hp, 0.0, 1.0);
            }
        }
        if (j.contains("injuries") && j["injuries"].is_array()) {
            for (const auto& v : j["injuries"]) {
                if (v.is_number()) {
                    double dv = v.get<double>();
                    sample.injuries.push_back(std::isfinite(dv) ? dv : 0.0);
                } else if (v.is_boolean()) {
                    sample.injuries.push_back(v.get<bool>() ? 1.0 : 0.0);
                }
            }
        } else if (j.contains("limbs") && j["limbs"].is_array()) {
            for (const auto& v : j["limbs"]) {
                if (v.is_number()) {
                    double dv = v.get<double>();
                    sample.injuries.push_back(std::isfinite(dv) ? dv : 0.0);
                } else if (v.is_boolean()) {
                    sample.injuries.push_back(v.get<bool>() ? 1.0 : 0.0);
                }
            }
        }
        if (j.contains("bleeding")) {
            if (j["bleeding"].is_boolean()) sample.bleeding = j["bleeding"].get<bool>() ? 1.0 : 0.0;
            else if (j["bleeding"].is_number()) {
                double bv = j["bleeding"].get<double>();
                sample.bleeding = std::isfinite(bv) ? bv : 0.0;
            }
        }
        sample.life = json_str(j, "life");
        if (sample.life.empty() && json_bool(j, "downed", false)) {
            sample.life = "downed";
        }
        if (j.contains("effects") && j["effects"].is_array()) {
            sample.has_effects = true;
            for (const auto& ef : j["effects"]) {
                if (ef.is_string()) sample.effects.push_back(ef.get<std::string>());
            }
        } else if (src_name == "mdl3") {
            // MDL3 omits "effects" when empty, so mdl3 packets always carry authoritative buff state
            sample.has_effects = true;
        }
        sample.build_tag = json_str(j, "build");
        if (j.contains("dead")) {
            if (j["dead"].is_boolean()) sample.death_score = j["dead"].get<bool>() ? 1.0 : 0.0;
            else if (j["dead"].is_number()) {
                double dv = j["dead"].get<double>();
                sample.death_score = std::isfinite(dv) ? dv : 0.0;
            }
        } else if (!sample.life.empty()) {
            sample.death_score = (sample.life == "dead") ? 1.0 : 0.0;
        } else if (j.contains("alive") && j["alive"].is_boolean()) {
            sample.death_score = j["alive"].get<bool>() ? 0.0 : 1.0;
        } else if (j.contains("death") && j["death"].is_number()) {
            double dv = j["death"].get<double>();
            sample.death_score = std::isfinite(dv) ? dv : 0.0;
        }

        // Only real state samples renew freshness!
        {
            std::lock_guard<std::mutex> lk(stat_mu_);
            auto& st = stats_[src_name];
            st.last_rx = now;
            st.packets++;
        }
        if (on_sample_) on_sample_(sample);
    } catch (...) {
        // Ignore malformed telemetry packets without terminating worker threads
    }
}

void SourceManager::run_udp(std::string host, int port) {
    try {
        ensure_wsa_sources();
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) {
            std::lock_guard<std::mutex> lk(stat_mu_);
            stats_["mdl3"].detail = "UDP 套接字创建失败（仍监听 bridge_state.json）";
            log_warn("SourceManager: UDP 套接字创建失败");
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
            std::lock_guard<std::mutex> lk(stat_mu_);
            stats_["mdl3"].detail = "UDP " + std::to_string(port) + " 绑定失败（仅监听 bridge_state.json）";
            log_warn("SourceManager: UDP 端口 " + std::to_string(port) + " 绑定失败");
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
    } catch (const std::exception& ex) {
        log_error(std::string("SourceManager::run_udp 异常：") + ex.what());
    } catch (...) {
        log_error("SourceManager::run_udp 发生未知异常");
    }
}

void SourceManager::run_bridge_file(double timeout_s) {
    try {
        auto primary_path = bridge_dir_ / L"bridge_state.json";
        auto legacy_path = bridge_dir_ / L"state.json";
        double fresh_window_s = std::max(2.0, timeout_s + 1.0);
        {
            std::lock_guard<std::mutex> lk(stat_mu_);
            auto& st = stats_["mdl3"];
            st.running = true;
            if (st.detail.empty()) st.detail = "监听 bridge_state.json + UDP";
        }
        std::string last_content;
        bool initialized = false;
        while (!stop_req_.load()) {
            std::error_code ec;
            auto target = std::filesystem::exists(primary_path, ec) ? primary_path : legacy_path;
            if (std::filesystem::exists(target, ec)) {
                auto ft = std::filesystem::last_write_time(target, ec);
                bool is_fresh = false;
                if (!ec) {
                    auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::filesystem::file_time_type::clock::now() - ft).count();
                    is_fresh = (age_ms >= -5000 && (double)age_ms <= fresh_window_s * 1000.0);
                }
                std::ifstream ifs(target, std::ios::binary);
                if (ifs) {
                    std::ostringstream oss;
                    oss << ifs.rdbuf();
                    std::string body = oss.str();
                    if (!body.empty() && body != last_content) {
                        last_content = body;
                        // Skip stale residual bridge_state.json left over from previous game sessions on startup
                        if (initialized || is_fresh) {
                            parse_json_payload(body, "mdl3");
                        } else {
                            log_info("SourceManager: 忽略启动前遗留的过旧 bridge_state.json");
                        }
                    }
                }
            }
            initialized = true;
            Sleep(50);
        }
    } catch (const std::exception& ex) {
        log_error(std::string("SourceManager::run_bridge_file 异常：") + ex.what());
    } catch (...) {
        log_error("SourceManager::run_bridge_file 发生未知异常");
    }
}

bool SourceManager::sample_hp_bar_gdi(const Box& box, double brightness_threshold, double& out_hp) {
    if (!box.is_valid()) return false;
    if (box.w > MAX_VISION_W || box.h > MAX_VISION_H) return false;
    size_t pixel_count = (size_t)box.w * (size_t)box.h;
    if (pixel_count == 0 || pixel_count > MAX_VISION_PIXELS) return false;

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

    std::vector<uint8_t> pixels;
    try {
        pixels.resize(pixel_count * 4);
    } catch (...) {
        DeleteObject(hbm);
        DeleteDC(hdc_mem);
        ReleaseDC(nullptr, hdc_screen);
        return false;
    }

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

void SourceManager::run_vision() {
    try {
        int consecutive_errors = 0;
        while (!stop_req_.load()) {
            VisionConfig vcfg;
            {
                std::lock_guard<std::mutex> lk(vision_mu_);
                vcfg = vision_cfg_;
            }
            {
                std::lock_guard<std::mutex> lk(stat_mu_);
                auto& st = stats_["vision"];
                st.running = true;
                if (vcfg.hp_bar && vcfg.hp_bar->is_valid()) {
                    st.detail = "GDI 血条采样 " + std::to_string(vcfg.hp_bar->w) + "x" + std::to_string(vcfg.hp_bar->h);
                } else {
                    st.detail = "尚未设置血条区域（请在事件源页配置）";
                }
            }

            int interval_ms = std::clamp((int)(1000.0 / std::max(1.0, vcfg.fps)), 33, 1000);
            if (vcfg.hp_bar && vcfg.hp_bar->is_valid()) {
                double hp = 0.0;
                if (sample_hp_bar_gdi(*vcfg.hp_bar, vcfg.brightness, hp)) {
                    consecutive_errors = 0;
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
                    sample.has_effects = false;
                    if (on_sample_) on_sample_(sample);
                } else {
                    ++consecutive_errors;
                    if (vcfg.error_limit > 0 && consecutive_errors >= vcfg.error_limit) {
                        std::lock_guard<std::mutex> lk(stat_mu_);
                        stats_["vision"].detail = "GDI 连续采样失败次数达到上限，已暂停";
                        stats_["vision"].running = false;
                        log_warn("SourceManager::run_vision 连续失败达到上限，停止视觉源");
                        break;
                    }
                }
            }
            Sleep((DWORD)interval_ms);
        }
    } catch (const std::exception& ex) {
        log_error(std::string("SourceManager::run_vision 异常：") + ex.what());
    } catch (...) {
        log_error("SourceManager::run_vision 发生未知异常");
    }
}

} // namespace hd2
