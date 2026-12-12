#include "config.hpp"
#include "version.hpp"

#include <cmath>
#include <fstream>

namespace hd2 {

using json = nlohmann::json;

namespace {

template <typename T>
void get_if_present(const json& j, const char* key, T& out) {
    if (j.is_object() && j.contains(key) && !j[key].is_null()) {
        try {
            out = j[key].get<T>();
        } catch (...) {
        }
    }
}

json box_to_json(const Box& b) {
    return json{{"x", b.x}, {"y", b.y}, {"w", b.w}, {"h", b.h}};
}

Box box_from_json(const json& j) {
    Box b;
    get_if_present(j, "x", b.x);
    get_if_present(j, "y", b.y);
    get_if_present(j, "w", b.w);
    get_if_present(j, "h", b.h);
    return b;
}

json rule_to_json(const RuleConfig& r) {
    json j = {
        {"enabled", r.enabled},
        {"base_pct", r.base_pct},
        {"wave", r.wave},
        {"duration_ms", r.duration_ms},
        {"channel", r.channel},
        {"cooldown_ms", r.cooldown_ms},
        {"priority", r.priority},
        {"per_10hp", r.per_10hp},
        {"repeat_ms", r.repeat_ms},
        {"period_ms", r.period_ms},
    };
    if (r.freq.has_value()) j["freq"] = *r.freq;
    else j["freq"] = nullptr;
    return j;
}

RuleConfig rule_from_json(const json& j) {
    RuleConfig r;
    get_if_present(j, "enabled", r.enabled);
    get_if_present(j, "base_pct", r.base_pct);
    get_if_present(j, "wave", r.wave);
    get_if_present(j, "duration_ms", r.duration_ms);
    get_if_present(j, "channel", r.channel);
    get_if_present(j, "cooldown_ms", r.cooldown_ms);
    get_if_present(j, "priority", r.priority);
    if (j.is_object() && j.contains("freq") && j["freq"].is_number()) {
        r.freq = j["freq"].get<double>();
    }
    get_if_present(j, "per_10hp", r.per_10hp);
    get_if_present(j, "repeat_ms", r.repeat_ms);
    get_if_present(j, "period_ms", r.period_ms);
    return r;
}

json wave_entry_to_json(const WaveEntry& w) {
    json j = {
        {"units", w.units},
        {"preset", w.preset},
        {"peak", w.peak},
        {"default_ms", w.default_ms},
        {"note", w.note},
    };
    if (w.freq.has_value()) j["freq"] = *w.freq;
    else j["freq"] = nullptr;
    return j;
}

WaveEntry wave_entry_from_json(const json& j) {
    WaveEntry w;
    get_if_present(j, "units", w.units);
    get_if_present(j, "preset", w.preset);
    if (j.is_object() && j.contains("freq") && j["freq"].is_number()) {
        w.freq = j["freq"].get<double>();
    }
    get_if_present(j, "peak", w.peak);
    get_if_present(j, "default_ms", w.default_ms);
    get_if_present(j, "note", w.note);
    return w;
}

} // namespace

AppConfig::AppConfig() {
    RuleConfig dmg;
    dmg.enabled = true;
    dmg.base_pct = 16.0;
    dmg.per_10hp = 7.0;
    dmg.wave = "pinch";
    dmg.duration_ms = 400.0;
    dmg.channel = "A";
    dmg.cooldown_ms = 400.0;
    dmg.priority = 1;
    rules["damage"] = dmg;

    RuleConfig limb;
    limb.enabled = true;
    limb.base_pct = 30.0;
    limb.wave = "ramp_up";
    limb.duration_ms = 1200.0;
    limb.channel = "both";
    limb.cooldown_ms = 1500.0;
    limb.priority = 2;
    rules["limb_injury"] = limb;

    RuleConfig status_ef;
    status_ef.enabled = true;
    status_ef.base_pct = 20.0;
    status_ef.wave = "sting";
    status_ef.duration_ms = 800.0;
    status_ef.channel = "B";
    status_ef.cooldown_ms = 2000.0;
    status_ef.priority = 2;
    rules["status_effect"] = status_ef;

    auto add_status_rule = [&](const char* key, double pct, const char* wave,
                               double dur_ms, const char* ch, double cd_ms, int prio) {
        RuleConfig r;
        r.enabled = true;
        r.base_pct = pct;
        r.wave = wave;
        r.duration_ms = dur_ms;
        r.channel = ch;
        r.cooldown_ms = cd_ms;
        r.priority = prio;
        rules[key] = r;
    };
    add_status_rule("status_effect.toxic_gas", 18.0, "breath",    1200.0, "B",    2000.0, 2);
    add_status_rule("status_effect.fire",      24.0, "sting",      900.0, "B",    1800.0, 2);
    add_status_rule("status_effect.electric",  26.0, "pinch",      600.0, "both", 1200.0, 3);
    add_status_rule("status_effect.bleed",     18.0, "heartbeat", 1000.0, "B",    2000.0, 2);
    add_status_rule("status_effect.acid",      22.0, "ramp_up",    900.0, "B",    1800.0, 2);
    add_status_rule("status_effect.radiation", 20.0, "buzz",      1000.0, "B",    2000.0, 2);

    RuleConfig downed;
    downed.enabled = true;
    downed.base_pct = 35.0;
    downed.wave = "breath";
    downed.duration_ms = 1500.0;
    downed.channel = "both";
    downed.cooldown_ms = 3000.0;
    downed.priority = 3;
    rules["downed"] = downed;

    RuleConfig death;
    death.enabled = true;
    death.base_pct = 45.0;
    death.wave = "death";
    death.duration_ms = 4000.0;
    death.channel = "both";
    death.cooldown_ms = 5000.0;
    death.priority = 5;
    death.repeat_ms = 1500.0;
    rules["death"] = death;

    RuleConfig low;
    low.enabled = false;
    low.base_pct = 12.0;
    low.wave = "heartbeat";
    low.duration_ms = 1200.0;
    low.channel = "both";
    low.cooldown_ms = 0.0;
    low.priority = 0;
    low.period_ms = 1500.0;
    rules["low_health"] = low;
}

json AppConfig::to_json() const {
    json rules_j = json::object();
    for (const auto& [k, v] : rules) rules_j[k] = rule_to_json(v);

    json waves_j = json::object();
    for (const auto& [k, v] : waves.entries) waves_j[k] = wave_entry_to_json(v);

    json vision_j = {
        {"monitor", vision.monitor},
        {"fps", vision.fps},
        {"backend", vision.backend},
        {"auto_locate", vision.auto_locate},
        {"brightness", vision.brightness},
        {"stale_timeout_s", vision.stale_timeout_s},
        {"error_limit", vision.error_limit},
    };
    if (vision.hp_bar.has_value()) vision_j["hp_bar"] = box_to_json(*vision.hp_bar);
    else vision_j["hp_bar"] = nullptr;

    return json{
        {"source", source},
        {"device", {
            {"kind", device.kind},
            {"host", device.host},
            {"port", device.port},
            {"channel", device.channel},
            {"advertise_ip", device.advertise_ip},
        }},
        {"hook", {
            {"host", hook.host},
            {"port", hook.port},
            {"timeout_s", hook.timeout_s},
        }},
        {"sources", {
            {"enabled", sources.enabled},
        }},
        {"vision", vision_j},
        {"hud", {
            {"injury_slots", hud.injury_slots},
            {"injury_slot_names", hud.injury_slot_names},
        }},
        {"detect", {
            {"damage_min_pct", detect.damage_min_pct},
            {"damage_merge_window_ms", detect.damage_merge_window_ms},
            {"low_health_pct", detect.low_health_pct},
            {"recover_pct", detect.recover_pct},
            {"dead_hold_s", detect.dead_hold_s},
            {"revive_ignore_damage_s", detect.revive_ignore_damage_s},
            {"injury_min_fraction", detect.injury_min_fraction},
            {"injury_clear_s", detect.injury_clear_s},
            {"bleeding_min_fraction", detect.bleeding_min_fraction},
            {"death_state_threshold", detect.death_state_threshold},
        }},
        {"safety", {
            {"max_pct", safety.max_pct},
            {"max_absolute", safety.max_absolute},
            {"attack_ms", safety.attack_ms},
            {"release_ms", safety.release_ms},
            {"max_event_ms", safety.max_event_ms},
            {"emergency_key", safety.emergency_key},
            {"pause_key", safety.pause_key},
            {"mute_on_focus_loss", safety.mute_on_focus_loss},
            {"game_window_title", safety.game_window_title},
            {"max_session_seconds", safety.max_session_seconds},
            {"master_multiplier", safety.master_multiplier},
            {"channel_a_multiplier", safety.channel_a_multiplier},
            {"channel_b_multiplier", safety.channel_b_multiplier},
        }},
        {"waves", {
            {"entries", waves_j},
        }},
        {"ramp", {
            {"enabled", ramp.enabled},
            {"per_event", ramp.per_event},
            {"hp_missing_pct", ramp.hp_missing_pct},
            {"ceiling_pct", ramp.ceiling_pct},
            {"decay_after_s", ramp.decay_after_s},
            {"decay_per_s", ramp.decay_per_s},
            {"reset_on_death", ramp.reset_on_death},
            {"apply_to", ramp.apply_to},
        }},
        {"update", {
            {"enabled", update.enabled},
            {"repo", update.repo},
            {"check_on_start", update.check_on_start},
            {"timeout_s", update.timeout_s},
        }},
        {"ui", {
            {"theme", ui.theme},
        }},
        {"rules", rules_j},
        {"log_level", log_level},
    };
}

AppConfig AppConfig::from_json(const json& j) {
    AppConfig cfg;
    if (!j.is_object()) return cfg;

    get_if_present(j, "source", cfg.source);
    if (j.contains("device") && j["device"].is_object()) {
        const auto& d = j["device"];
        get_if_present(d, "kind", cfg.device.kind);
        get_if_present(d, "host", cfg.device.host);
        get_if_present(d, "port", cfg.device.port);
        get_if_present(d, "channel", cfg.device.channel);
        get_if_present(d, "advertise_ip", cfg.device.advertise_ip);
    }
    if (j.contains("hook") && j["hook"].is_object()) {
        const auto& h = j["hook"];
        get_if_present(h, "host", cfg.hook.host);
        get_if_present(h, "port", cfg.hook.port);
        get_if_present(h, "timeout_s", cfg.hook.timeout_s);
    }
    if (j.contains("sources") && j["sources"].is_object()) {
        get_if_present(j["sources"], "enabled", cfg.sources.enabled);
    }
    if (j.contains("vision") && j["vision"].is_object()) {
        const auto& v = j["vision"];
        get_if_present(v, "monitor", cfg.vision.monitor);
        get_if_present(v, "fps", cfg.vision.fps);
        get_if_present(v, "backend", cfg.vision.backend);
        if (v.contains("hp_bar") && v["hp_bar"].is_object()) {
            cfg.vision.hp_bar = box_from_json(v["hp_bar"]);
        }
        get_if_present(v, "auto_locate", cfg.vision.auto_locate);
        get_if_present(v, "brightness", cfg.vision.brightness);
        get_if_present(v, "stale_timeout_s", cfg.vision.stale_timeout_s);
        get_if_present(v, "error_limit", cfg.vision.error_limit);
    }
    if (j.contains("hud") && j["hud"].is_object()) {
        const auto& h = j["hud"];
        get_if_present(h, "injury_slots", cfg.hud.injury_slots);
        get_if_present(h, "injury_slot_names", cfg.hud.injury_slot_names);
    }
    if (j.contains("detect") && j["detect"].is_object()) {
        const auto& d = j["detect"];
        get_if_present(d, "damage_min_pct", cfg.detect.damage_min_pct);
        get_if_present(d, "damage_merge_window_ms", cfg.detect.damage_merge_window_ms);
        get_if_present(d, "low_health_pct", cfg.detect.low_health_pct);
        get_if_present(d, "recover_pct", cfg.detect.recover_pct);
        get_if_present(d, "dead_hold_s", cfg.detect.dead_hold_s);
        get_if_present(d, "revive_ignore_damage_s", cfg.detect.revive_ignore_damage_s);
        get_if_present(d, "injury_min_fraction", cfg.detect.injury_min_fraction);
        get_if_present(d, "injury_clear_s", cfg.detect.injury_clear_s);
        get_if_present(d, "bleeding_min_fraction", cfg.detect.bleeding_min_fraction);
        get_if_present(d, "death_state_threshold", cfg.detect.death_state_threshold);
    }
    if (j.contains("safety") && j["safety"].is_object()) {
        const auto& s = j["safety"];
        get_if_present(s, "max_pct", cfg.safety.max_pct);
        get_if_present(s, "max_absolute", cfg.safety.max_absolute);
        get_if_present(s, "attack_ms", cfg.safety.attack_ms);
        get_if_present(s, "release_ms", cfg.safety.release_ms);
        get_if_present(s, "max_event_ms", cfg.safety.max_event_ms);
        get_if_present(s, "emergency_key", cfg.safety.emergency_key);
        get_if_present(s, "pause_key", cfg.safety.pause_key);
        get_if_present(s, "mute_on_focus_loss", cfg.safety.mute_on_focus_loss);
        get_if_present(s, "game_window_title", cfg.safety.game_window_title);
        get_if_present(s, "max_session_seconds", cfg.safety.max_session_seconds);
        get_if_present(s, "master_multiplier", cfg.safety.master_multiplier);
        get_if_present(s, "channel_a_multiplier", cfg.safety.channel_a_multiplier);
        get_if_present(s, "channel_b_multiplier", cfg.safety.channel_b_multiplier);
    }
    if (j.contains("waves") && j["waves"].is_object() &&
        j["waves"].contains("entries") && j["waves"]["entries"].is_object()) {
        for (const auto& [k, v] : j["waves"]["entries"].items()) {
            cfg.waves.entries[k] = wave_entry_from_json(v);
        }
    }
    if (j.contains("ramp") && j["ramp"].is_object()) {
        const auto& r = j["ramp"];
        get_if_present(r, "enabled", cfg.ramp.enabled);
        get_if_present(r, "per_event", cfg.ramp.per_event);
        get_if_present(r, "hp_missing_pct", cfg.ramp.hp_missing_pct);
        get_if_present(r, "ceiling_pct", cfg.ramp.ceiling_pct);
        get_if_present(r, "decay_after_s", cfg.ramp.decay_after_s);
        get_if_present(r, "decay_per_s", cfg.ramp.decay_per_s);
        get_if_present(r, "reset_on_death", cfg.ramp.reset_on_death);
        get_if_present(r, "apply_to", cfg.ramp.apply_to);
    }
    if (j.contains("update") && j["update"].is_object()) {
        const auto& u = j["update"];
        get_if_present(u, "enabled", cfg.update.enabled);
        get_if_present(u, "repo", cfg.update.repo);
        get_if_present(u, "check_on_start", cfg.update.check_on_start);
        get_if_present(u, "timeout_s", cfg.update.timeout_s);
    }
    if (j.contains("ui") && j["ui"].is_object()) {
        get_if_present(j["ui"], "theme", cfg.ui.theme);
    }
    if (j.contains("rules") && j["rules"].is_object()) {
        for (const auto& [k, v] : j["rules"].items()) {
            cfg.rules[k] = rule_from_json(v);
        }
    }
    get_if_present(j, "log_level", cfg.log_level);
    return cfg;
}

AppConfig AppConfig::load(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        AppConfig cfg;
        cfg.save(path);
        return cfg;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return AppConfig();
    try {
        json j;
        ifs >> j;
        return from_json(j);
    } catch (...) {
        return AppConfig();
    }
}

void AppConfig::save(const std::filesystem::path& path) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::string payload = to_json().dump(2);
    auto tmp_path = std::filesystem::path(path.wstring() + L".tmp");
    {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) return;
        ofs.write(payload.data(), (std::streamsize)payload.size());
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmp_path, ec);
            return;
        }
    }
    if (!MoveFileExW(tmp_path.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::copy_file(tmp_path, path, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp_path, ec);
    }
}

} // namespace hd2
