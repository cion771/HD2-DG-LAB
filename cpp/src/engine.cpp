#include "engine.hpp"
#include "version.hpp"
#include "waves.hpp"

#include <algorithm>
#include <cstdio>

namespace hd2 {

ControllerEngine::ControllerEngine(std::filesystem::path config_path,
                                   std::filesystem::path data_dir,
                                   std::filesystem::path bridge_dir)
    : config_path_(std::move(config_path)),
      data_dir_(std::move(data_dir)),
      bridge_dir_(std::move(bridge_dir)),
      cfg_(AppConfig::load(config_path_)),
      safety_(cfg_.safety),
      trackers_(cfg_),
      rules_(cfg_),
      ramp_(cfg_.ramp),
      sources_(bridge_dir_) {
    // Always start disarmed and stopped!
    safety_.disarm("启动后请手动重新武装");
    rebuild_device_locked();
    setup_hotkeys_locked();
    note_event_locked("控制器已就绪（启动默认解除武装，不自动输出）");
    tick_thread_ = std::thread(&ControllerEngine::tick_loop, this);
}

ControllerEngine::~ControllerEngine() {
    close("析构关闭");
}

void ControllerEngine::rebuild_device_locked() {
    if (device_) {
        device_->stop();
        device_.reset();
    }
    if (cfg_.device.kind == "mock") {
        device_ = std::make_unique<MockDevice>();
    } else {
        device_ = std::make_unique<DgLabSocketDevice>(
            cfg_.device.host, cfg_.device.port, cfg_.device.advertise_ip,
            [this](const Event& ev) { on_event(ev); });
    }
    safety_.attach(device_.get());
    device_running_ = false;
}

void ControllerEngine::setup_hotkeys_locked() {
    std::map<std::string, HotkeyWatcher::Callback> bindings;
    std::string pause_key = cfg_.safety.pause_key;
    std::string emerg_key = cfg_.safety.emergency_key;
    if (!pause_key.empty()) {
        bindings[pause_key] = [this, pause_key]() { toggle_detection_hotkey(pause_key); };
    }
    if (!emerg_key.empty()) {
        // Safety priority: if same key, emergency always wins
        bindings[emerg_key] = [this, emerg_key]() { trip("全局急停热键 " + emerg_key); };
    }
    hotkeys_.start(bindings);
}

AppConfig ControllerEngine::config_copy() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return cfg_;
}

void ControllerEngine::save_config(const AppConfig& new_cfg, bool restart_needed) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    cfg_ = new_cfg;
    cfg_.save(config_path_);
    safety_.reconfigure(cfg_.safety);
    rules_.reconfigure(cfg_);
    ramp_.reconfigure(cfg_.ramp);
    setup_hotkeys_locked();

    if (restart_needed) {
        // Safety rule: changing device/sources stops current engine & disarms
        sources_.stop();
        detecting_ = false;
        active_a_.reset();
        active_b_.reset();
        safety_.trip("配置已更改，请手动重新启动并重新武装");
        trackers_.reconfigure(cfg_);
        rebuild_device_locked();
        note_event_locked("已保存配置并停止旧连接（需手动重新启动与武装）");
    } else {
        trackers_.reconfigure(cfg_);
        note_event_locked("配置已保存并立即生效");
    }
}

bool ControllerEngine::start_device(std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (closed_) { err = "程序正在关闭"; return false; }
    if (!device_) rebuild_device_locked();
    if (device_running_) return true;
    if (!device_->start(err)) {
        note_event_locked("启动设备服务失败：" + err);
        return false;
    }
    device_running_ = true;
    note_event_locked("设备服务已启动（" + device_->kind() + "），仍保持解除武装");
    return true;
}

bool ControllerEngine::start_detection(std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (!start_device(err)) return false;
    if (detecting_) return true;
    trackers_.reset();
    rules_.reset_cooldowns();
    ramp_.reset(monotonic_now());
    sources_.start(
        cfg_,
        [this](const StateSample& s) { on_sample(s); },
        [this](const Event& e) { on_event(e); });
    detecting_ = true;
    paused_by_hotkey_ = false;
    note_event_locked("已开始检测事件源（武装状态不变）");
    return true;
}

void ControllerEngine::stop_all(const std::string& reason) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    safety_.trip(reason);
    sources_.stop();
    detecting_ = false;
    paused_by_hotkey_ = false;
    active_a_.reset();
    active_b_.reset();
    last_out_a_ = 0;
    last_out_b_ = 0;
    current_pct_ = 0.0;
    if (device_) device_->stop();
    device_running_ = false;
    note_event_locked("已停止检测并断开设备：" + reason);
}

void ControllerEngine::arm() {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    rules_.reset_cooldowns();
    safety_.arm();
    note_event_locked("已手动重新武装（允许按安全上限输出）");
}

void ControllerEngine::trip(const std::string& reason) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    active_a_.reset();
    active_b_.reset();
    last_out_a_ = 0;
    last_out_b_ = 0;
    current_pct_ = 0.0;
    safety_.trip(reason);
    note_event_locked("【急停】" + reason);
}

void ControllerEngine::toggle_detection_hotkey(const std::string& key) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (detecting_) {
        sources_.stop();
        detecting_ = false;
        paused_by_hotkey_ = true;
        active_a_.reset();
        active_b_.reset();
        safety_.silence();
        if (device_) device_->stop();
        device_running_ = false;
        note_event_locked("热键 " + key + "：已暂停检测（保持当前武装状态）");
    } else if (paused_by_hotkey_) {
        std::string err;
        if (start_detection(err)) {
            note_event_locked("热键 " + key + "：已恢复检测");
        } else {
            note_event_locked("热键 " + key + " 恢复检测失败：" + err);
        }
    }
}

bool ControllerEngine::test_pulse(double pct, double duration_ms, const std::string& wave_name, std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (!device_running_ || !device_) {
        err = "请先启动设备服务或开始检测";
        return false;
    }
    if (!safety_.armed()) {
        err = "当前未武装，请先点击「重新武装」";
        return false;
    }
    double dur = std::clamp(duration_ms, 100.0, std::max(100.0, cfg_.safety.max_event_ms));
    Action act;
    act.name = "test_pulse";
    act.pct = std::clamp(pct, 0.1, 100.0);
    act.duration_ms = dur;
    act.channel = cfg_.device.channel;
    act.priority = 10;
    act.units = waves::resolve_wave(cfg_, wave_name.empty() ? "pinch" : wave_name, dur, 100.0);
    act.created = monotonic_now();
    dispatch_action(act, act.created);
    char buf[128];
    std::snprintf(buf, sizeof(buf), "发送测试脉冲 %.1f%% / %.0fms (%s)", act.pct, act.duration_ms,
                  wave_name.empty() ? "pinch" : wave_name.c_str());
    note_event_locked(buf);
    return true;
}

bool ControllerEngine::inject_event(const std::string& kind, double value, std::string& err) {
    double now = monotonic_now();
    if (kind == "state") {
        StateSample s;
        s.t = now;
        s.hp = std::clamp(value / 100.0, 0.0, 1.0);
        s.source = "manual";
        on_sample(s);
        return true;
    }
    Event ev;
    ev.t = now;
    ev.source = "manual";
    if (kind == "damage") {
        ev.kind = EventKind::Damage;
        ev.severity = std::clamp(value, 0.0, 100.0);
        ev.hp_before = 1.0;
        ev.hp_after = std::max(0.0, 1.0 - ev.severity / 100.0);
    } else if (kind == "limb_injury") {
        ev.kind = EventKind::LimbInjury;
        ev.slot = 0;
        ev.limb_name = cfg_.hud.injury_slot_names.empty() ? "头部" : cfg_.hud.injury_slot_names[0];
        ev.bleeding = value >= 50.0;
    } else if (kind == "status_effect") {
        ev.kind = EventKind::StatusEffect;
        ev.effect_label = (value >= 60.0) ? "fire" : ((value >= 30.0) ? "electric" : "bleed");
    } else if (kind == "downed") {
        ev.kind = EventKind::Downed;
    } else if (kind == "death") {
        ev.kind = EventKind::Death;
    } else if (kind == "revive") {
        ev.kind = EventKind::Revive;
    } else if (kind == "low_health") {
        ev.kind = EventKind::LowHealth;
        ev.ratio = std::clamp(value / 100.0, 0.0, 1.0);
    } else {
        err = "未知事件类型：" + kind;
        return false;
    }
    on_event(ev);
    return true;
}

void ControllerEngine::on_sample(const StateSample& sample) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    last_sample_t_ = sample.t;
    active_source_ = sample.source;
    if (!sample.build_tag.empty()) last_build_tag_ = sample.build_tag;
    if (sample.hp.has_value()) {
        last_hp_ = sample.hp;
        ramp_.note_hp(sample.hp);
    }

    // HD2Data life state & downed rising edge
    if (!sample.life.empty()) {
        last_life_ = sample.life;
        bool now_downed = (sample.life == "downed");
        if (now_downed && !was_downed_) {
            Event dev;
            dev.kind = EventKind::Downed;
            dev.t = sample.t;
            dev.source = sample.source;
            on_event(dev);
        }
        was_downed_ = now_downed;
    }

    // HD2Data buffs/status effects rising edge
    for (const auto& ef : sample.effects) {
        if (std::find(last_effects_.begin(), last_effects_.end(), ef) == last_effects_.end()) {
            Event eev;
            eev.kind = EventKind::StatusEffect;
            eev.t = sample.t;
            eev.effect_label = ef;
            eev.source = sample.source;
            on_event(eev);
        }
    }
    last_effects_ = sample.effects;

    auto events = trackers_.process(sample);
    for (const auto& ev : events) {
        on_event(ev);
    }
}

void ControllerEngine::on_event(const Event& ev) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    note_event_locked(fmt_event(ev));
    ramp_.on_event(ev, ev.t);
    auto acts = rules_.actions(ev, ev.t);
    for (auto& act : acts) {
        act.pct += ramp_.bonus();
        dispatch_action(act, ev.t);
    }
}

void ControllerEngine::dispatch_action(const Action& act, double now) {
    if (!device_running_ || !device_ || !safety_.armed()) return;
    if (!safety_.check_focus_allowed()) return;

    auto st = device_->state();
    double end_t = now + act.duration_ms / 1000.0;

    auto apply_ch = [&](const std::string& ch, int limit, std::optional<ActivePulse>& slot, int& out_val) {
        if (slot.has_value() && now < slot->end_t && act.priority < slot->priority) return;
        int val = safety_.strength_for(act.pct, limit, ch);
        device_->set_strength(ch, val);
        if (!act.units.empty() && val > 0) {
            device_->send_pulse(ch, act.units);
        }
        out_val = val;
        slot = ActivePulse{end_t, act.pct, ch, act.priority};
    };

    if (act.channel == "A" || act.channel == "both") {
        apply_ch("A", st.limit_a, active_a_, last_out_a_);
    }
    if (act.channel == "B" || act.channel == "both") {
        apply_ch("B", st.limit_b, active_b_, last_out_b_);
    }
    current_pct_ = safety_.effective_pct(act.pct, 1.0);
}

void ControllerEngine::tick_loop() {
    double prev = monotonic_now();
    while (!stop_tick_.load()) {
        Sleep(50);
        double now = monotonic_now();
        double dt = std::max(0.0, now - prev);
        prev = now;

        std::lock_guard<std::recursive_mutex> lk(mu_);
        ramp_.tick(now);

        // Flush any due damage merge window
        if (detecting_ && last_sample_t_ > 0.0) {
            StateSample tick_sample;
            tick_sample.t = now;
            auto evs = trackers_.process(tick_sample);
            for (const auto& ev : evs) on_event(ev);
        }

        // Expire pulses
        bool any_active = false;
        if (active_a_.has_value()) {
            if (now >= active_a_->end_t) {
                active_a_.reset();
                last_out_a_ = 0;
                if (device_ && device_running_) device_->set_strength("A", 0);
            } else {
                any_active = true;
            }
        }
        if (active_b_.has_value()) {
            if (now >= active_b_->end_t) {
                active_b_.reset();
                last_out_b_ = 0;
                if (device_ && device_running_) device_->set_strength("B", 0);
            } else {
                any_active = true;
            }
        }
        if (!any_active) current_pct_ = 0.0;

        // Focus loss & dead-man mute
        if (any_active && !safety_.check_focus_allowed()) {
            active_a_.reset();
            active_b_.reset();
            last_out_a_ = 0;
            last_out_b_ = 0;
            current_pct_ = 0.0;
            safety_.silence();
        }
        if (any_active) {
            if (!safety_.record_output_time(dt)) {
                active_a_.reset();
                active_b_.reset();
                last_out_a_ = 0;
                last_out_b_ = 0;
                current_pct_ = 0.0;
                note_event_locked("已达会话输出时长上限，自动静音并解除武装");
            }
        }
    }
}

void ControllerEngine::trigger_update_check() {
    if (checking_update_.exchange(true)) return;
    std::string repo;
    double timeout_s = 6.0;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        repo = cfg_.update.repo;
        timeout_s = cfg_.update.timeout_s;
    }
    std::thread([this, repo, timeout_s]() {
        auto r = check_github_update(repo, APP_VERSION, timeout_s);
        {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            update_res_ = std::move(r);
        }
        checking_update_.store(false);
    }).detach();
}

void ControllerEngine::close(const std::string& reason) {
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (closed_) return;
        closed_ = true;
    }
    stop_tick_.store(true);
    if (tick_thread_.joinable()) tick_thread_.join();
    hotkeys_.stop();
    std::lock_guard<std::recursive_mutex> lk(mu_);
    safety_.trip(reason);
    sources_.stop();
    detecting_ = false;
    if (device_) {
        device_->stop();
    }
    device_running_ = false;
    log_info("ControllerEngine 已安全关闭：" + reason);
}

void ControllerEngine::note_event_locked(const std::string& text) {
    recent_events_.push_front(wall_clock_hms() + "  " + text);
    while (recent_events_.size() > 200) recent_events_.pop_back();
}

EngineSnapshot ControllerEngine::snapshot() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    EngineSnapshot s;
    s.device_running = device_running_;
    s.detecting = detecting_;
    s.armed = safety_.armed();
    s.mute_reason = safety_.mute_reason();
    if (device_) {
        s.device_state = device_->state();
        s.device_kind = device_->kind();
        s.ws_url = device_->ws_url();
        s.qr_payload = device_->qr_payload();
    }
    s.output_a = last_out_a_;
    s.output_b = last_out_b_;
    s.current_pct = current_pct_;
    s.session_seconds = safety_.session_seconds();
    s.hp = last_hp_;
    s.life = last_life_;
    s.effects = last_effects_;
    s.build_tag = last_build_tag_;
    s.limbs = trackers_.active_limbs();
    s.limb_names = cfg_.hud.injury_slot_names;
    s.ramp_text = ramp_.describe();
    s.active_source = active_source_;
    s.mdl3_env = detect_mdl3_environment();
    double now = monotonic_now();
    if (last_sample_t_ > 0.0) {
        s.last_sample_age_s = now - last_sample_t_;
        s.data_fresh = s.last_sample_age_s <= cfg_.hook.timeout_s;
    }
    s.recent_events.assign(recent_events_.begin(), recent_events_.end());
    s.sources = sources_.statuses(cfg_);
    s.update_result = update_res_;
    s.checking_update = checking_update_.load();

    // Startup checklist (read-only, never auto-arms)
    s.startup_checks.push_back({
        "安全边界有效",
        cfg_.safety.max_pct > 0.0 && cfg_.safety.max_absolute > 0,
        "单次上限 " + std::to_string((int)cfg_.safety.max_pct) + "% / 绝对上限 " + std::to_string(cfg_.safety.max_absolute),
    });
    s.startup_checks.push_back({
        "设备已连接",
        s.device_running && s.device_state.connected,
        s.device_state.status,
    });
    s.startup_checks.push_back({
        "事件检测已启动",
        s.detecting,
        s.detecting ? "正在监听已启用的事件源" : "尚未点击开始检测",
    });
    s.startup_checks.push_back({
        "MDL3 与 HD2Data 桥已部署",
        s.mdl3_env.mdl3_installed && s.mdl3_env.has_hd2data_source,
        s.mdl3_env.has_hd2data_source
            ? "已部署到 " + s.mdl3_env.mods_dir + "\\hd2coyote"
            : (s.mdl3_env.mdl3_installed ? "MDL3 已安装，请在「游戏桥」页一键部署桥 Mod" : "未检测到 C:\\ProgramData\\MDL3（请先安装 MDL3 3.0.0-dev.47+）"),
    });
    s.startup_checks.push_back({
        "已收到游戏/事件数据",
        s.data_fresh,
        s.data_fresh ? ("来源：" + s.active_source) : "等待数据（也可在事件源页手动注入测试）",
    });
    return s;
}

} // namespace hd2
