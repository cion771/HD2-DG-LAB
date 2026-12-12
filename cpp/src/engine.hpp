#pragma once

#include "bridge.hpp"
#include "config.hpp"
#include "detectors.hpp"
#include "device.hpp"
#include "events.hpp"
#include "ramp.hpp"
#include "rules.hpp"
#include "safety.hpp"
#include "sources.hpp"
#include "update_check.hpp"

#include <atomic>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace hd2 {

struct StartupCheckItem {
    std::string label;
    bool ok = false;
    std::string detail;
};

struct EngineSnapshot {
    bool device_running = false;
    bool detecting = false;
    bool armed = false;
    std::string mute_reason;
    DeviceState device_state;
    std::string device_kind;
    std::string ws_url;
    std::string qr_payload;

    int output_a = 0;
    int output_b = 0;
    double current_pct = 0.0;
    double session_seconds = 0.0;
    double safety_max_pct = 30.0;
    int safety_max_absolute = 40;
    double safety_max_session_seconds = 0.0;

    std::optional<double> hp;
    std::string life;                     // "alive" | "downed" | "dead"
    std::vector<std::string> effects;     // Active HD2Data status effects
    std::string build_tag;                // "HD2Data" | "game.dll" | "mock"
    std::vector<bool> limbs;
    std::vector<std::string> limb_names;
    std::string ramp_text;
    std::string active_source;
    bool data_fresh = false;
    double last_sample_age_s = -1.0;
    Mdl3Environment mdl3_env;

    std::vector<std::string> recent_events;
    std::vector<SourceStatus> sources;
    std::vector<StartupCheckItem> startup_checks;
    UpdateResult update_result;
    bool checking_update = false;
};

class ControllerEngine {
public:
    ControllerEngine(std::filesystem::path config_path,
                     std::filesystem::path data_dir,
                     std::filesystem::path bridge_dir);
    ~ControllerEngine();

    AppConfig config_copy() const;
    void save_config(const AppConfig& new_cfg, bool restart_needed);

    bool start_device(std::string& err);
    bool start_detection(std::string& err);
    void stop_all(const std::string& reason = "用户停止");
    void arm();
    void reset_session_time();
    void refresh_mdl3_env();
    void trip(const std::string& reason = "急停");
    void toggle_detection_hotkey(const std::string& key);

    bool test_pulse(double pct, double duration_ms, const std::string& wave_name, std::string& err);
    bool inject_event(const std::string& kind, double value, std::string& err);

    void trigger_update_check();
    void close(const std::string& reason = "桌面窗口关闭");

    EngineSnapshot snapshot() const;
    const std::filesystem::path& config_path() const { return config_path_; }
    const std::filesystem::path& data_dir() const { return data_dir_; }
    const std::filesystem::path& bridge_dir() const { return bridge_dir_; }

private:
    struct ActivePulse {
        double end_t = 0.0;
        double pct = 0.0;
        std::string channel;
        int priority = 0;
        std::vector<std::string> units;
        double repeat_ms = 0.0;
        double next_repeat = 0.0;
    };

    std::map<std::string, HotkeyWatcher::Callback> make_hotkey_bindings_locked();
    void apply_hotkeys(const std::map<std::string, HotkeyWatcher::Callback>& bindings);
    void on_sample(const StateSample& sample);
    void on_event(const Event& ev);
    void dispatch_action(const Action& act, double now);
    void tick_loop();
    void note_event_locked(const std::string& text);
    std::shared_ptr<Device> detach_and_rebuild_device_locked();
    void reset_telemetry_locked();
    void clear_output_state_locked();

    std::filesystem::path config_path_;
    std::filesystem::path data_dir_;
    std::filesystem::path bridge_dir_;

    mutable std::recursive_mutex mu_;
    AppConfig cfg_;
    std::shared_ptr<Device> device_;
    SafetyGuard safety_;
    EventTrackers trackers_;
    RuleEngine rules_;
    PunishmentRamp ramp_;
    SourceManager sources_;
    HotkeyWatcher hotkeys_;

    bool device_running_ = false;
    bool detecting_ = false;
    bool paused_by_hotkey_ = false;
    bool closed_ = false;
    bool stream_timed_out_ = false;

    std::optional<double> last_hp_;
    std::string last_life_;
    std::vector<std::string> last_effects_;
    std::string last_build_tag_;
    bool was_downed_ = false;
    std::string active_source_;
    double last_sample_t_ = 0.0;
    double last_low_health_t_ = 0.0;
    double cur_pct_a_ = 0.0;
    double cur_pct_b_ = 0.0;
    double current_pct_ = 0.0;
    int last_out_a_ = 0;
    int last_out_b_ = 0;

    std::optional<ActivePulse> active_a_;
    std::optional<ActivePulse> active_b_;
    std::deque<std::string> recent_events_;

    mutable Mdl3Environment cached_mdl3_env_;
    mutable double cached_mdl3_env_t_ = -100.0;

    UpdateResult update_res_;
    std::atomic<bool> checking_update_{false};
    std::mutex update_thread_mu_;
    std::thread update_thread_;

    std::atomic<bool> stop_tick_{false};
    std::thread tick_thread_;
};

} // namespace hd2
