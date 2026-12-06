#pragma once

#include "config.hpp"
#include "version.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace hd2 {

class Device;

int vk_code_for_name(const std::string& name);
std::string foreground_window_title();
bool system_prefers_dark();

class SingleInstance {
public:
    SingleInstance() = default;
    ~SingleInstance() { close(); }
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    bool acquire(const wchar_t* name = L"Local\\hd2-DG-LAB.desktop");
    void close();

private:
    HANDLE handle_ = nullptr;
};

class HotkeyWatcher {
public:
    using Callback = std::function<void()>;

    HotkeyWatcher() = default;
    ~HotkeyWatcher() { stop(); }

    void start(const std::map<std::string, Callback>& bindings);
    void stop();

private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

class SafetyGuard {
public:
    explicit SafetyGuard(const SafetyConfig& cfg);

    void reconfigure(const SafetyConfig& cfg);
    void attach(Device* device);

    bool armed() const;
    std::string mute_reason() const;
    double session_seconds() const;

    void arm();
    void disarm(const std::string& reason = "手动静音");
    void trip(const std::string& reason = "急停");
    void silence();

    double effective_pct(double pct, double channel_multiplier = 1.0) const;
    int strength_for(double pct, int channel_limit, const std::string& channel) const;

    // Adds active output time and auto-disarms if max_session_seconds is exceeded.
    bool record_output_time(double dt_seconds);
    bool check_focus_allowed() const;
    void reset_session_time();

private:
    mutable std::recursive_mutex mu_;
    SafetyConfig cfg_;
    Device* device_ = nullptr;
    bool armed_ = false; // Always starts DISARMED!
    std::string mute_reason_ = "启动后请手动重新武装";
    double session_seconds_ = 0.0;
};

} // namespace hd2
