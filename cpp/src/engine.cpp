#include "engine.hpp"
#include "version.hpp"
#include "waves.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hd2 {

namespace {

double approach_pct(double cur, double target, double dt, double attack_ms, double release_ms) {
    if (!std::isfinite(cur)) cur = 0.0;
    if (!std::isfinite(target)) target = 0.0;
    if (dt <= 0.0) return cur;
    if (target > cur) {
        if (!std::isfinite(attack_ms) || attack_ms <= 0.0) return target;
        double span = std::max(1.0, target);
        double step = span * (dt / (attack_ms / 1000.0));
        return std::min(target, cur + step);
    }
    if (target < cur) {
        if (!std::isfinite(release_ms) || release_ms <= 0.0) return target;
        double span = std::max(1.0, cur);
        double step = span * (dt / (release_ms / 1000.0));
        return std::max(target, cur - step);
    }
    return cur;
}

} // namespace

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
    std::map<std::string, HotkeyWatcher::Callback> bindings;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        detach_and_rebuild_device_locked();
        bindings = make_hotkey_bindings_locked();
        cached_mdl3_env_ = detect_mdl3_environment();
        cached_mdl3_env_t_ = monotonic_now();
        note_event_locked("控制器已就绪（启动默认解除武装，不自动输出）");
    }
    apply_hotkeys(bindings);
    tick_thread_ = std::thread(&ControllerEngine::tick_loop, this);
}

ControllerEngine::~ControllerEngine() {
    close("析构关闭");
}

std::shared_ptr<Device> ControllerEngine::detach_and_rebuild_device_locked() {
    auto old = std::move(device_);
    if (cfg_.device.kind == "mock") {
        device_ = std::make_shared<MockDevice>();
    } else {
        device_ = std::make_shared<DgLabSocketDevice>(
            cfg_.device.host, cfg_.device.port, cfg_.device.advertise_ip,
            [this](const Event& ev) { on_event(ev); });
    }
    safety_.attach(device_.get());
    device_running_ = false;
    return old;
}

void ControllerEngine::reset_telemetry_locked() {
    last_hp_.reset();
    last_life_.clear();
    last_effects_.clear();
    last_build_tag_.clear();
    was_downed_ = false;
    active_source_.clear();
    last_sample_t_ = 0.0;
    last_low_health_t_ = 0.0;
    stream_timed_out_ = false;
}

void ControllerEngine::clear_output_state_locked() {
    active_a_.reset();
    active_b_.reset();
    cur_pct_a_ = 0.0;
    cur_pct_b_ = 0.0;
    last_out_a_ = 0;
    last_out_b_ = 0;
    current_pct_ = 0.0;
}

std::map<std::string, HotkeyWatcher::Callback> ControllerEngine::make_hotkey_bindings_locked() {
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
    return bindings;
}

void ControllerEngine::apply_hotkeys(const std::map<std::string, HotkeyWatcher::Callback>& bindings) {
    hotkeys_.start(bindings);
}

AppConfig ControllerEngine::config_copy() const {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    return cfg_;
}

void ControllerEngine::save_config(const AppConfig& new_cfg, bool restart_needed) {
    std::shared_ptr<Device> old_dev;
    std::map<std::string, HotkeyWatcher::Callback> bindings;
    bool need_stop_sources = false;
    VisionConfig vision_cfg;

    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        cfg_ = new_cfg;
        cfg_.save(config_path_);
        safety_.reconfigure(cfg_.safety);
        rules_.reconfigure(cfg_);
        ramp_.reconfigure(cfg_.ramp);
        vision_cfg = cfg_.vision;
        bindings = make_hotkey_bindings_locked();

        if (restart_needed) {
            // Safety rule: changing device/sources stops current engine & disarms
            need_stop_sources = true;
            detecting_ = false;
            paused_by_hotkey_ = false;
            clear_output_state_locked();
            reset_telemetry_locked();
            safety_.disarm("配置已更改，请手动重新启动并重新武装");
            trackers_.reconfigure(cfg_);
            old_dev = detach_and_rebuild_device_locked();
            note_event_locked("已保存配置并停止旧连接（需手动重新启动与武装）");
        } else {
            trackers_.reconfigure(cfg_);
            note_event_locked("配置已保存并立即生效");
        }
    }

    // Stop threads/devices and update hotkeys OUTSIDE ControllerEngine::mu_ to avoid AB-BA deadlocks!
    if (need_stop_sources) {
        sources_.stop();
    } else {
        sources_.update_vision(vision_cfg);
    }
    if (old_dev) {
        old_dev->mute();
        old_dev->stop();
    }
    apply_hotkeys(bindings);
}

bool ControllerEngine::start_device(std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (closed_) { err = "程序正在关闭"; return false; }
    if (!device_) detach_and_rebuild_device_locked();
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
    AppConfig cfg_snap;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (!start_device(err)) return false;
        if (detecting_) return true;
        trackers_.reset();
        rules_.reset_cooldowns();
        ramp_.reset(monotonic_now());
        reset_telemetry_locked();
        cfg_snap = cfg_;
        detecting_ = true;
        paused_by_hotkey_ = false;
        note_event_locked("已开始检测事件源（武装状态不变）");
    }
    sources_.start(
        cfg_snap,
        [this](const StateSample& s) { on_sample(s); },
        [this](const Event& e) { on_event(e); });
    return true;
}

void ControllerEngine::stop_all(const std::string& reason) {
    std::shared_ptr<Device> dev;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        safety_.disarm(reason);
        detecting_ = false;
        paused_by_hotkey_ = false;
        clear_output_state_locked();
        reset_telemetry_locked();
        dev = device_;
        device_running_ = false;
        note_event_locked("已停止检测并断开设备：" + reason);
    }
    // Stop background threads outside mu_ to prevent AB-BA deadlock
    sources_.stop();
    if (dev) {
        dev->mute();
        dev->stop();
    }
}

void ControllerEngine::arm() {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    rules_.reset_cooldowns();
    safety_.arm();
    note_event_locked("已手动重新武装（允许按安全上限输出）");
}

void ControllerEngine::reset_session_time() {
    std::lock_guard<std::recursive_mutex> lk(mu_);
    safety_.reset_session_time();
    note_event_locked("已重置会话累计输出时长");
}

void ControllerEngine::refresh_mdl3_env() {
    auto env = detect_mdl3_environment();
    double now = monotonic_now();
    std::lock_guard<std::recursive_mutex> lk(mu_);
    cached_mdl3_env_ = std::move(env);
    cached_mdl3_env_t_ = now;
}

void ControllerEngine::trip(const std::string& reason) {
    std::shared_ptr<Device> dev;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        clear_output_state_locked();
        safety_.disarm(reason);
        dev = device_;
        note_event_locked("【急停】" + reason);
    }
    if (dev) dev->mute();
}

void ControllerEngine::toggle_detection_hotkey(const std::string& key) {
    bool was_detecting = false;
    bool should_resume = false;
    std::shared_ptr<Device> dev;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (detecting_) {
            was_detecting = true;
            detecting_ = false;
            paused_by_hotkey_ = true;
            clear_output_state_locked();
            dev = device_;
            note_event_locked("热键 " + key + "：已暂停检测（保持设备连接与武装状态）");
        } else if (paused_by_hotkey_) {
            should_resume = true;
        }
    }

    if (was_detecting) {
        // Keep device_ running (WebSocket connected) so F11 resume doesn't drop phone App!
        sources_.stop();
        if (dev) dev->mute();
        return;
    }

    if (should_resume) {
        std::string err;
        if (start_detection(err)) {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            note_event_locked("热键 " + key + "：已恢复检测");
        } else {
            std::lock_guard<std::recursive_mutex> lk(mu_);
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
    if (!std::isfinite(pct) || !std::isfinite(duration_ms)) {
        err = "测试参数无效（非有限数值）";
        return false;
    }
    double dur = std::clamp(duration_ms, 100.0, std::max(100.0, cfg_.safety.max_event_ms));
    Action act;
    act.name = "test_pulse";
    act.pct = std::clamp(pct, 0.1, 100.0);
    act.duration_ms = dur;
    act.attack_ms = cfg_.safety.attack_ms;
    act.release_ms = cfg_.safety.release_ms;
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
    if (!std::isfinite(value)) {
        err = "事件数值无效";
        return false;
    }
    double now = monotonic_now();
    if (kind == "state") {
        StateSample s;
        s.t = now;
        s.hp = std::clamp(value / 100.0, 0.0, 1.0);
        s.source = "manual";
        s.has_effects = false;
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
        {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            ev.limb_name = cfg_.hud.injury_slot_names.empty() ? "头部" : cfg_.hud.injury_slot_names[0];
        }
        ev.bleeding = value >= 50.0;
    } else if (kind == "status_effect") {
        ev.kind = EventKind::StatusEffect;
        if (value >= 75.0) ev.effect_label = "fire";
        else if (value >= 50.0) ev.effect_label = "electric";
        else if (value >= 25.0) ev.effect_label = "toxic_gas";
        else ev.effect_label = "bleed";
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
    if (closed_) return;
    last_sample_t_ = sample.t;
    stream_timed_out_ = false;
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

    // HD2Data buffs/status effects rising edge (only update for sources that carry buff semantics)
    if (sample.has_effects) {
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
    }

    auto events = trackers_.process(sample);
    for (const auto& ev : events) {
        on_event(ev);
    }
}

void ControllerEngine::on_event(const Event& ev) {
    if (ev.kind == EventKind::FeedbackButton) {
        {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            if (closed_) return;
            note_event_locked(fmt_event(ev));
        }
        // SAFETY.md: App feedback button #1 (index 0) triggers immediate emergency stop (never auto-rearms)
        if (ev.button == 0) {
            trip("手机 App 反馈按钮 #1 急停");
        }
        return;
    }

    std::lock_guard<std::recursive_mutex> lk(mu_);
    if (closed_) return;
    note_event_locked(fmt_event(ev));
    if (ev.kind == EventKind::LowHealth) {
        last_low_health_t_ = ev.t;
    }
    ramp_.on_event(ev, ev.t);
    auto acts = rules_.actions(ev, ev.t);
    for (auto& act : acts) {
        act.pct = std::min(100.0, act.pct + ramp_.bonus_for(act.name));
        dispatch_action(act, ev.t);
    }
}

void ControllerEngine::dispatch_action(const Action& act, double now) {
    if (!device_running_ || !device_ || !safety_.armed()) return;
    if (!safety_.check_focus_allowed()) return;

    auto st = device_->state();
    double end_t = now + act.duration_ms / 1000.0;
    double next_rep = (act.repeat_ms > 0.0) ? (now + act.repeat_ms / 1000.0) : 0.0;

    auto apply_ch = [&](const std::string& ch, int limit, std::optional<ActivePulse>& slot,
                        double& cur_pct, int& out_val) {
        if (slot.has_value() && now < slot->end_t && act.priority < slot->priority) return;
        int target_val = safety_.strength_for(act.pct, limit, ch);
        if (target_val <= 0) return; // Don't occupy slot or burn session_seconds when output is 0

        // Clear any leftover waveform units in App queue before sending new pulse
        device_->clear_queue(ch);
        if (!act.units.empty()) {
            device_->send_pulse(ch, act.units);
        }

        // Smooth initial ramp step when attack_ms > 0
        double next_pct = approach_pct(cur_pct, act.pct, 0.05, cfg_.safety.attack_ms, cfg_.safety.release_ms);
        cur_pct = next_pct;
        int send_val = safety_.strength_for(cur_pct, limit, ch);
        if (send_val <= 0 && target_val > 0) send_val = 1;
        device_->set_strength(ch, send_val);
        out_val = send_val;

        ActivePulse pulse;
        pulse.end_t = end_t;
        pulse.pct = act.pct;
        pulse.channel = ch;
        pulse.priority = act.priority;
        pulse.units = act.units;
        pulse.repeat_ms = act.repeat_ms;
        pulse.next_repeat = next_rep;
        slot = std::move(pulse);
    };

    if (act.channel == "A" || act.channel == "both") {
        apply_ch("A", st.limit_a, active_a_, cur_pct_a_, last_out_a_);
    }
    if (act.channel == "B" || act.channel == "both") {
        apply_ch("B", st.limit_b, active_b_, cur_pct_b_, last_out_b_);
    }
    current_pct_ = safety_.effective_pct(std::max(cur_pct_a_, cur_pct_b_), 1.0);
}

void ControllerEngine::tick_loop() {
    double prev = monotonic_now();
    while (!stop_tick_.load()) {
        Sleep(50);
        double now = monotonic_now();
        double dt = std::max(0.0, now - prev);
        prev = now;

        std::shared_ptr<Device> mute_dev;
        bool need_record_time = false;
        double record_dt = 0.0;

        {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            if (closed_) break;
            ramp_.tick(now);

            // Flush ONLY due damage merge window (never feed synthetic empty samples to DeathTracker!)
            if (detecting_ && last_sample_t_ > 0.0) {
                auto evs = trackers_.flush_due(now);
                for (const auto& ev : evs) on_event(ev);

                // Periodic low_health heartbeat when enabled and period_ms > 0
                if (trackers_.low_health() && !trackers_.dead()) {
                    auto it = cfg_.rules.find("low_health");
                    if (it != cfg_.rules.end() && it->second.enabled && it->second.period_ms > 0.0) {
                        double period_s = std::max(0.2, it->second.period_ms / 1000.0);
                        if (last_low_health_t_ <= 0.0 || (now - last_low_health_t_) >= period_s) {
                            Event lev;
                            lev.kind = EventKind::LowHealth;
                            lev.t = now;
                            lev.ratio = last_hp_.value_or(0.0);
                            lev.source = active_source_;
                            on_event(lev);
                        }
                    }
                }
            }

            // Stream timeout dead-man mute (SAFETY.md)
            double timeout_s = std::max(0.5, cfg_.hook.timeout_s);
            bool has_output = active_a_.has_value() || active_b_.has_value() ||
                              last_out_a_ > 0 || last_out_b_ > 0 ||
                              cur_pct_a_ > 0.0 || cur_pct_b_ > 0.0;
            if (detecting_ && last_sample_t_ > 0.0 && (now - last_sample_t_) > timeout_s) {
                if (!stream_timed_out_) {
                    stream_timed_out_ = true;
                    if (has_output) {
                        clear_output_state_locked();
                        mute_dev = device_;
                        note_event_locked("关键状态流超时中断，已自动静音");
                    }
                }
            }

            // Advance active pulses: repeat_ms re-sends and expiry
            auto advance_slot = [&](const std::string& ch, std::optional<ActivePulse>& slot) {
                if (!slot.has_value()) return;
                if (now >= slot->end_t) {
                    slot.reset();
                } else if (slot->next_repeat > 0.0 && now >= slot->next_repeat) {
                    if (device_ && device_running_ && safety_.armed() && !slot->units.empty()) {
                        device_->clear_queue(ch);
                        device_->send_pulse(ch, slot->units);
                    }
                    slot->next_repeat = now + slot->repeat_ms / 1000.0;
                }
            };
            advance_slot("A", active_a_);
            advance_slot("B", active_b_);

            // Smooth attack_ms / release_ms envelope update
            bool armed = safety_.armed();
            bool focus_ok = safety_.check_focus_allowed();
            if (!armed || !focus_ok) {
                if (active_a_.has_value() || active_b_.has_value() ||
                    last_out_a_ > 0 || last_out_b_ > 0 ||
                    cur_pct_a_ > 0.0 || cur_pct_b_ > 0.0) {
                    clear_output_state_locked();
                    mute_dev = device_;
                }
            } else if (device_ && device_running_) {
                double target_a = active_a_.has_value() ? active_a_->pct : 0.0;
                double target_b = active_b_.has_value() ? active_b_->pct : 0.0;

                double prev_a = cur_pct_a_;
                double prev_b = cur_pct_b_;
                cur_pct_a_ = approach_pct(cur_pct_a_, target_a, dt, cfg_.safety.attack_ms, cfg_.safety.release_ms);
                cur_pct_b_ = approach_pct(cur_pct_b_, target_b, dt, cfg_.safety.attack_ms, cfg_.safety.release_ms);

                auto st = device_->state();
                int val_a = safety_.strength_for(cur_pct_a_, st.limit_a, "A");
                int val_b = safety_.strength_for(cur_pct_b_, st.limit_b, "B");

                if (val_a != last_out_a_) {
                    device_->set_strength("A", val_a);
                    if (val_a == 0 && last_out_a_ > 0) device_->clear_queue("A");
                    last_out_a_ = val_a;
                } else if (prev_a > 0.0 && cur_pct_a_ <= 0.0 && !active_a_.has_value()) {
                    device_->clear_queue("A");
                }

                if (val_b != last_out_b_) {
                    device_->set_strength("B", val_b);
                    if (val_b == 0 && last_out_b_ > 0) device_->clear_queue("B");
                    last_out_b_ = val_b;
                } else if (prev_b > 0.0 && cur_pct_b_ <= 0.0 && !active_b_.has_value()) {
                    device_->clear_queue("B");
                }

                current_pct_ = safety_.effective_pct(std::max(cur_pct_a_, cur_pct_b_), 1.0);
                if (last_out_a_ > 0 || last_out_b_ > 0 || active_a_.has_value() || active_b_.has_value()) {
                    need_record_time = true;
                    record_dt = dt;
                }
            } else {
                current_pct_ = 0.0;
            }
        }

        if (mute_dev) {
            mute_dev->mute();
        }
        if (need_record_time) {
            if (!safety_.record_output_time(record_dt)) {
                std::lock_guard<std::recursive_mutex> lk(mu_);
                clear_output_state_locked();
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
        if (closed_) {
            checking_update_.store(false);
            return;
        }
        repo = cfg_.update.repo;
        timeout_s = cfg_.update.timeout_s;
    }
    std::lock_guard<std::mutex> tlk(update_thread_mu_);
    if (update_thread_.joinable()) {
        update_thread_.join();
    }
    update_thread_ = std::thread([this, repo, timeout_s]() {
        auto r = check_github_update(repo, APP_VERSION, timeout_s);
        {
            std::lock_guard<std::recursive_mutex> lk(mu_);
            if (!closed_) update_res_ = std::move(r);
        }
        checking_update_.store(false);
    });
}

void ControllerEngine::close(const std::string& reason) {
    std::shared_ptr<Device> dev;
    {
        std::lock_guard<std::recursive_mutex> lk(mu_);
        if (closed_) return;
        closed_ = true;
        detecting_ = false;
        paused_by_hotkey_ = false;
        device_running_ = false;
        clear_output_state_locked();
        safety_.disarm(reason);
        dev = device_;
    }

    stop_tick_.store(true);
    if (tick_thread_.joinable()) tick_thread_.join();
    hotkeys_.stop();
    sources_.stop();
    if (dev) {
        dev->mute();
        dev->stop();
    }
    {
        std::lock_guard<std::mutex> tlk(update_thread_mu_);
        if (update_thread_.joinable()) update_thread_.join();
    }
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
    s.safety_max_pct = cfg_.safety.max_pct;
    s.safety_max_absolute = cfg_.safety.max_absolute;
    s.safety_max_session_seconds = cfg_.safety.max_session_seconds;
    s.hp = last_hp_;
    s.life = last_life_;
    s.effects = last_effects_;
    s.build_tag = last_build_tag_;
    s.limbs = trackers_.active_limbs();
    s.limb_names = cfg_.hud.injury_slot_names;
    s.ramp_text = ramp_.describe();
    s.active_source = active_source_;

    double now = monotonic_now();
    if (now - cached_mdl3_env_t_ >= 2.0) {
        cached_mdl3_env_ = detect_mdl3_environment();
        cached_mdl3_env_t_ = now;
    }
    s.mdl3_env = cached_mdl3_env_;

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
