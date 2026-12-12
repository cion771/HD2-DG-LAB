#include "safety.hpp"
#include "device.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace hd2 {

int vk_code_for_name(const std::string& raw) {
    std::string s = raw;
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    if (s == "ESC") return VK_ESCAPE;
    if (s == "F1") return VK_F1;
    if (s == "F2") return VK_F2;
    if (s == "F3") return VK_F3;
    if (s == "F4") return VK_F4;
    if (s == "F5") return VK_F5;
    if (s == "F6") return VK_F6;
    if (s == "F7") return VK_F7;
    if (s == "F8") return VK_F8;
    if (s == "F9") return VK_F9;
    if (s == "F10") return VK_F10;
    if (s == "F11") return VK_F11;
    if (s == "F12") return VK_F12;
    if (s == "SPACE") return VK_SPACE;
    if (s == "PAUSE") return VK_PAUSE;
    if (s == "HOME") return VK_HOME;
    if (s == "END") return VK_END;
    return 0;
}

std::string foreground_window_title() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return {};
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(len + 1, L'\0');
    int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(std::max(0, copied));
    return wide_to_utf8(buf);
}

bool system_prefers_dark() {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1;
    DWORD sz = sizeof(val);
    DWORD type = 0;
    bool dark = false;
    if (RegQueryValueExW(hkey, L"AppsUseLightTheme", nullptr, &type,
                         reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS &&
        type == REG_DWORD) {
        dark = (val == 0);
    }
    RegCloseKey(hkey);
    return dark;
}

bool SingleInstance::acquire(const wchar_t* name) {
    close();
    handle_ = CreateMutexW(nullptr, FALSE, name);
    if (!handle_) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        close();
        return false;
    }
    return true;
}

void SingleInstance::close() {
    if (handle_) {
        CloseHandle(handle_);
        handle_ = nullptr;
    }
}

void HotkeyWatcher::start(const std::map<std::string, Callback>& bindings) {
    stop();
    stop_.store(false);
    std::map<int, Callback> vk_map;
    for (const auto& [name, cb] : bindings) {
        int vk = vk_code_for_name(name);
        if (vk != 0 && cb) vk_map[vk] = cb;
    }
    thread_ = std::thread([this, vk_map = std::move(vk_map)]() {
        std::map<int, bool> down;
        while (!stop_.load()) {
            for (const auto& [vk, cb] : vk_map) {
                bool pressed = (GetAsyncKeyState(vk) & 0x8000) != 0;
                if (pressed && !down[vk]) {
                    down[vk] = true;
                    try {
                        cb();
                    } catch (...) {
                    }
                } else if (!pressed) {
                    down[vk] = false;
                }
            }
            Sleep(40);
        }
    });
}

void HotkeyWatcher::stop() {
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
}

SafetyGuard::SafetyGuard(const SafetyConfig& cfg) : cfg_(cfg) {}

void SafetyGuard::reconfigure(const SafetyConfig& cfg) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    cfg_ = cfg;
}

void SafetyGuard::attach(Device* device) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    device_ = device;
}

bool SafetyGuard::armed() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return armed_;
}

std::string SafetyGuard::mute_reason() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return mute_reason_;
}

double SafetyGuard::session_seconds() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return session_seconds_;
}

void SafetyGuard::arm() {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (std::isfinite(cfg_.max_session_seconds) && cfg_.max_session_seconds > 0.0 &&
        session_seconds_ >= cfg_.max_session_seconds) {
        session_seconds_ = 0.0;
        log_info("SafetyGuard: 重新武装时已自动重置会话累计时长");
    }
    armed_ = true;
    mute_reason_.clear();
    log_info("SafetyGuard: 已武装，允许输出");
}

void SafetyGuard::disarm(const std::string& reason) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    armed_ = false;
    mute_reason_ = reason;
    log_warn("SafetyGuard: 已解除武装 - " + reason);
}

void SafetyGuard::trip(const std::string& reason) {
    disarm(reason);
    silence();
}

void SafetyGuard::silence() {
    Device* dev = nullptr;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        dev = device_;
    }
    if (dev) dev->mute();
}

double SafetyGuard::effective_pct(double pct, double channel_multiplier) const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (!armed_) return 0.0;
    if (!std::isfinite(pct) || !std::isfinite(channel_multiplier) ||
        !std::isfinite(cfg_.master_multiplier) || !std::isfinite(cfg_.max_pct)) {
        return 0.0;
    }
    double v = std::max(0.0, pct) * std::max(0.0, cfg_.master_multiplier) * std::max(0.0, channel_multiplier);
    double max_p = std::clamp(cfg_.max_pct, 0.0, 100.0);
    return std::min(v, max_p);
}

int SafetyGuard::strength_for(double pct, int channel_limit, const std::string& channel) const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (!armed_) return 0;
    double ch_mul = (channel == "B") ? cfg_.channel_b_multiplier : cfg_.channel_a_multiplier;
    double eff = effective_pct(pct, ch_mul);
    if (!std::isfinite(eff) || eff <= 0.0 || channel_limit <= 0) return 0;
    int raw = (int)std::lround((eff / 100.0) * (double)channel_limit);
    int cap = std::min(channel_limit, std::clamp(cfg_.max_absolute, 0, 200));
    return std::clamp(raw, 0, cap);
}

bool SafetyGuard::record_output_time(double dt_seconds) {
    bool tripped = false;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (std::isfinite(dt_seconds) && dt_seconds > 0.0) {
            session_seconds_ += dt_seconds;
        }
        if (std::isfinite(cfg_.max_session_seconds) && cfg_.max_session_seconds > 0.0 &&
            session_seconds_ >= cfg_.max_session_seconds) {
            armed_ = false;
            mute_reason_ = "已达到单次会话累计输出上限";
            tripped = true;
        }
    }
    if (tripped) {
        log_warn("SafetyGuard: 已解除武装 - 已达到单次会话累计输出上限");
        silence();
        return false;
    }
    return true;
}

bool SafetyGuard::check_focus_allowed() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (!cfg_.mute_on_focus_loss || cfg_.game_window_title.empty()) return true;
    std::string title = foreground_window_title();
    auto to_upper = [](std::string s) {
        for (auto& c : s) c = (char)std::toupper((unsigned char)c);
        return s;
    };
    return to_upper(title).find(to_upper(cfg_.game_window_title)) != std::string::npos;
}

void SafetyGuard::reset_session_time() {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    session_seconds_ = 0.0;
}

} // namespace hd2
