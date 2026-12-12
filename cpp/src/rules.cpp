#include "rules.hpp"
#include "waves.hpp"

#include <algorithm>

namespace hd2 {

RuleEngine::RuleEngine(const AppConfig& cfg) : cfg_(cfg) {}

void RuleEngine::reconfigure(const AppConfig& cfg) {
    cfg_ = cfg;
}

void RuleEngine::reset_cooldowns() {
    last_.clear();
}

RuleConfig RuleEngine::get_rule(const std::string& name) const {
    auto it = cfg_.rules.find(name);
    if (it != cfg_.rules.end()) return it->second;
    RuleConfig disabled;
    disabled.enabled = false;
    return disabled;
}

bool RuleEngine::cooldown_ok(const std::string& key, double ms, double now) {
    auto it = last_.find(key);
    if (it != last_.end() && (now - it->second) * 1000.0 < ms) return false;
    last_[key] = now;
    return true;
}

std::string RuleEngine::pick_channel(const RuleConfig& rule) {
    if (rule.channel == "default") return cfg_.device.channel;
    if (rule.channel == "alternate") {
        alternate_ ^= 1;
        return alternate_ ? "A" : "B";
    }
    return rule.channel;
}

Action RuleEngine::make_action(const std::string& name, const RuleConfig& rule, double pct,
                               double duration_ms, double now) {
    double dur = std::clamp(duration_ms, 100.0, std::max(100.0, cfg_.safety.max_event_ms));
    Action act;
    act.name = name;
    act.pct = std::max(0.0, pct);
    act.units = waves::resolve_wave(cfg_, rule.wave, dur, 100.0, rule.freq);
    act.duration_ms = dur;
    act.attack_ms = cfg_.safety.attack_ms;
    act.release_ms = cfg_.safety.release_ms;
    act.channel = pick_channel(rule);
    act.priority = rule.priority;
    act.repeat_ms = rule.repeat_ms;
    act.period_ms = rule.period_ms;
    act.created = now;
    return act;
}

std::vector<Action> RuleEngine::actions(const Event& ev, double now) {
    switch (ev.kind) {
        case EventKind::Damage: {
            auto r = get_rule("damage");
            if (!r.enabled || ev.severity < cfg_.detect.damage_min_pct) return {};
            if (!cooldown_ok("damage", r.cooldown_ms, now)) return {};
            double pct = r.base_pct + r.per_10hp * (ev.severity / 10.0);
            return {make_action("damage", r, pct, r.duration_ms, now)};
        }
        case EventKind::LimbInjury: {
            auto r = get_rule("limb_injury");
            if (!r.enabled) return {};
            std::string key = "limb_injury:" + std::to_string(ev.slot);
            if (!cooldown_ok(key, r.cooldown_ms, now)) return {};
            double pct = r.base_pct * (ev.bleeding ? 1.2 : 1.0);
            return {make_action("limb_injury", r, pct, r.duration_ms, now)};
        }
        case EventKind::StatusEffect: {
            // Master switch for all abnormal status effects
            if (!get_rule("status_effect").enabled) return {};
            std::string rule_key = "status_effect";
            if (!ev.effect_label.empty()) {
                std::string specific = "status_effect." + ev.effect_label;
                if (cfg_.rules.find(specific) != cfg_.rules.end()) {
                    rule_key = std::move(specific);
                }
            }
            auto r = get_rule(rule_key);
            if (!r.enabled) return {};
            std::string cd_key = "status_effect:" + ev.effect_label;
            if (!cooldown_ok(cd_key, r.cooldown_ms, now)) return {};
            return {make_action(rule_key, r, r.base_pct, r.duration_ms, now)};
        }
        case EventKind::Downed: {
            auto r = get_rule("downed");
            if (!r.enabled) return {};
            if (!cooldown_ok("downed", r.cooldown_ms, now)) return {};
            return {make_action("downed", r, r.base_pct, r.duration_ms, now)};
        }
        case EventKind::Death: {
            auto r = get_rule("death");
            if (!r.enabled) return {};
            if (!cooldown_ok("death", r.cooldown_ms, now)) return {};
            return {make_action("death", r, r.base_pct, r.duration_ms, now)};
        }
        case EventKind::LowHealth: {
            auto r = get_rule("low_health");
            if (!r.enabled) return {};
            if (!cooldown_ok("low_health", r.cooldown_ms, now)) return {};
            return {make_action("low_health", r, r.base_pct, r.duration_ms, now)};
        }
        default:
            return {};
    }
}

} // namespace hd2
