#pragma once

#include "bridge.hpp"
#include "engine.hpp"

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace hd2 {

class DesktopUI {
public:
    explicit DesktopUI(ControllerEngine& engine);
    ~DesktopUI();

    void render(bool& dark_mode_out);

    void apply_theme(const std::string& mode, bool& dark_mode_out);
    void set_dpi_scale(float scale) { dpi_scale_ = scale > 0.5f ? scale : 1.0f; }
    void set_fonts(void* regular_font, void* hero_font) {
        font_regular_ = regular_font;
        font_hero_ = hero_font;
    }

private:
    float dp(float v) const { return v * dpi_scale_; }
    enum class Tab {
        Overview = 0,
        Device,
        Rules,
        Sources,
        System
    };

    void show_toast(const std::string& msg, bool is_error = false);
    void sync_forms_from_config();
    void reload_bridge_diag();

    template <typename Fn>
    void commit_config_section(Fn&& apply_fn, bool restart_needed) {
        AppConfig live = engine_.config_copy();
        apply_fn(live);
        engine_.save_config(live, restart_needed);
    }

    void render_top_bar(const EngineSnapshot& snap);
    void render_sidebar();
    void render_overview(const EngineSnapshot& snap);
    void render_device(const EngineSnapshot& snap);
    void render_rules(const EngineSnapshot& snap);
    void render_rules_base();
    void render_rules_ramp();
    void render_rules_waves();
    void render_sources(const EngineSnapshot& snap);
    void render_sources_list(const EngineSnapshot& snap);
    void render_sources_bridge();
    void render_sources_vision();
    void render_system(const EngineSnapshot& snap, bool& dark_mode_out);
    void render_system_diag(const EngineSnapshot& snap);
    void render_system_settings(const EngineSnapshot& snap, bool& dark_mode_out);

    ControllerEngine& engine_;
    Tab tab_ = Tab::Overview;
    int rules_subtab_ = 0;    // 0=强度, 1=累积, 2=波形
    int sources_subtab_ = 0;  // 0=事件源, 1=游戏桥, 2=血条
    int system_subtab_ = 0;   // 0=诊断, 1=设置
    int diag_log_idx_ = 0;    // 0=事件, 1=桥日志, 2=桌面日志, 3=bridge_state.json

    void* font_regular_ = nullptr;
    void* font_hero_ = nullptr;

    bool open_arm_modal_ = false;
    bool open_test_modal_ = false;
    bool open_undeploy_modal_ = false;
    bool show_advanced_rules_ = false;
    float pending_test_pct_ = 5.0f;
    float pending_test_ms_ = 500.0f;
    std::string pending_test_wave_ = "pinch";

    std::string applied_theme_;
    bool is_dark_ = true;
    bool cached_sys_dark_ = true;
    double cached_sys_dark_t_ = -100.0;
    float dpi_scale_ = 1.0f;
    float applied_dpi_ = 0.0f;
    float scope_phase_ = 0.0f;

    // Editable config draft
    AppConfig draft_;
    bool status_rules_expanded_ = true;

    // Device page state
    float test_pct_ = 5.0f;
    float test_ms_ = 700.0f;
    char dev_host_[64]{};
    char dev_adv_ip_[64]{};

    // Wave editor state
    char wave_name_[64]{};
    int wave_preset_idx_ = 0;
    float wave_freq_ = 0.0f;
    float wave_peak_ = 100.0f;
    char wave_units_buf_[2048]{};
    char wave_json_buf_[8192]{};

    // Bridge page state
    BridgeConfig bridge_draft_;
    char bridge_profile_[64]{};
    BridgeDiagnostics diag_;
    double last_diag_refresh_ = 0.0;

    // Sources page state
    int inject_kind_idx_ = 0;
    int inject_effect_idx_ = 0;
    float inject_val_ = 20.0f;
    int vision_box_[4] = {100, 900, 300, 24};
    float vision_bright_ = 165.0f;
    std::string vision_test_msg_;
    std::atomic<bool> picking_region_{false};
    std::atomic<bool> picker_cancel_{false};
    std::atomic<double> pick_countdown_end_{0.0};
    std::mutex pick_mu_;
    std::thread picker_thread_;
    std::optional<Box> picked_box_;
    bool pick_cancelled_ = false;

    // Safety strings
    char game_title_buf_[128]{};

    // Toast
    std::string toast_msg_;
    bool toast_err_ = false;
    double toast_until_ = 0.0;
};

} // namespace hd2
