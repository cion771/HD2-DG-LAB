#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace hd2 {

struct Box {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool is_valid() const { return w > 1 && h > 1; }
};

struct DeviceConfig {
    std::string kind = "socket";       // "socket" | "mock"
    std::string host = "0.0.0.0";
    int port = 9999;
    std::string channel = "both";      // "both" | "A" | "B"
    std::string advertise_ip = "";
};

struct HookConfig {
    std::string host = "127.0.0.1";
    int port = 47777;
    double timeout_s = 2.0;
};

struct SourcesConfig {
    // Enable both UDP and MDL3 file broadcast (bridge_state.json) by default.
    std::vector<std::string> enabled = {"game_bridge", "bridge_file"};
};

struct VisionConfig {
    int monitor = 1;
    double fps = 10.0;
    std::string backend = "gdi";
    std::optional<Box> hp_bar;
    bool auto_locate = false;
    double brightness = 165.0;
    double stale_timeout_s = 1.5;
    int error_limit = 30;
};

struct HudConfig {
    int injury_slots = 6;
    std::vector<std::string> injury_slot_names = {
        "头部", "胸部", "左臂", "右臂", "左腿", "右腿"
    };
};

struct DetectConfig {
    double damage_min_pct = 4.0;
    double damage_merge_window_ms = 250.0;
    double low_health_pct = 35.0;
    double recover_pct = 60.0;
    double dead_hold_s = 0.8;
    double revive_ignore_damage_s = 2.0;
    double injury_min_fraction = 0.015;
    double injury_clear_s = 0.5;
    double bleeding_min_fraction = 0.01;
    double death_state_threshold = 0.72;
};

struct RuleConfig {
    bool enabled = true;
    double base_pct = 20.0;
    std::string wave = "pinch";
    double duration_ms = 400.0;
    std::string channel = "default";   // "default" | "A" | "B" | "both" | "alternate"
    double cooldown_ms = 500.0;
    int priority = 1;
    std::optional<double> freq;
    double per_10hp = 6.0;
    double repeat_ms = 0.0;
    double period_ms = 1500.0;
};

struct WaveEntry {
    std::vector<std::string> units;
    std::string preset;
    std::optional<double> freq;
    double peak = 100.0;
    double default_ms = 0.0;
    std::string note;
};

struct WaveLibConfig {
    std::map<std::string, WaveEntry> entries;
};

struct RampConfig {
    bool enabled = false;
    double per_event = 2.0;
    double hp_missing_pct = 20.0;
    double ceiling_pct = 25.0;
    double decay_after_s = 4.0;
    double decay_per_s = 1.5;
    bool reset_on_death = true;
    std::vector<std::string> apply_to = {"damage", "limb_injury"};
};

struct UpdateConfig {
    bool enabled = true;
    std::string repo = "cion771/HD2-DG-LAB";
    bool check_on_start = false;
    double timeout_s = 6.0;
};

struct UiConfig {
    std::string theme = "system";      // "system" | "light" | "dark"
};

struct SafetyConfig {
    double max_pct = 30.0;
    int max_absolute = 40;
    double attack_ms = 150.0;
    double release_ms = 800.0;
    double max_event_ms = 8000.0;
    std::string emergency_key = "F12";
    std::string pause_key = "F11";
    bool mute_on_focus_loss = false;
    std::string game_window_title = "HELLDIVERS";
    double max_session_seconds = 0.0;
    double master_multiplier = 1.0;
    double channel_a_multiplier = 1.0;
    double channel_b_multiplier = 1.0;
};

struct AppConfig {
    std::string source = "hook";
    DeviceConfig device;
    HookConfig hook;
    SourcesConfig sources;
    VisionConfig vision;
    HudConfig hud;
    DetectConfig detect;
    SafetyConfig safety;
    WaveLibConfig waves;
    RampConfig ramp;
    UpdateConfig update;
    UiConfig ui;
    std::map<std::string, RuleConfig> rules;
    std::string log_level = "INFO";

    AppConfig();

    nlohmann::json to_json() const;
    static AppConfig from_json(const nlohmann::json& j);
    static AppConfig load(const std::filesystem::path& path);
    void save(const std::filesystem::path& path) const;
};

} // namespace hd2
