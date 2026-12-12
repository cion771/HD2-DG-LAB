#pragma once

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace hd2 {

enum class EventKind {
    Damage,
    LimbInjury,
    StatusEffect,
    Downed,
    Death,
    Revive,
    LowHealth,
    Recovered,
    FeedbackButton,
    Custom,
};

struct Event {
    EventKind kind = EventKind::Custom;
    double t = 0.0;
    // Damage
    double severity = 0.0;
    double hp_before = 1.0;
    double hp_after = 1.0;
    // LimbInjury / StatusEffect
    int slot = 0;
    bool bleeding = false;
    std::string limb_name;
    std::string effect_label;
    // LowHealth / Recovered
    double ratio = 1.0;
    // FeedbackButton
    int button = 0;
    // Source / note
    std::string source;
    std::string custom_name;
};

struct StateSample {
    double t = 0.0;
    std::optional<double> hp; // 0.0 .. 1.0
    std::vector<double> injuries;
    double bleeding = 0.0;
    double death_score = 0.0;
    std::string life;                     // "alive" | "downed" | "dead"
    std::vector<std::string> effects;     // HD2Data buffs: bleed, fire, acid, toxic_gas, electric, ...
    bool has_effects = false;             // true only for sources carrying buff semantics (e.g. mdl3)
    std::string build_tag;                // e.g. "HD2Data" | "game.dll" | "mock"
    std::string source;
    std::vector<std::string> slot_names;
};

struct DeviceState {
    bool connected = false;
    std::string status = "未连接";
    int strength_a = 0;
    int strength_b = 0;
    int limit_a = 100;
    int limit_b = 100;
    int app_count = 0;
};

inline std::string rule_name_for(const Event& ev) {
    switch (ev.kind) {
        case EventKind::Damage: return "damage";
        case EventKind::LimbInjury: return "limb_injury";
        case EventKind::StatusEffect: return "status_effect";
        case EventKind::Downed: return "downed";
        case EventKind::Death: return "death";
        case EventKind::Revive: return "revive";
        case EventKind::LowHealth: return "low_health";
        case EventKind::Recovered: return "recovered";
        case EventKind::FeedbackButton: return "feedback";
        default: return ev.custom_name;
    }
}

inline std::string fmt_event(const Event& ev) {
    char buf[256];
    switch (ev.kind) {
        case EventKind::Damage:
            std::snprintf(buf, sizeof(buf), "受伤 -%.1f%% (HP %.0f%% -> %.0f%%)",
                          ev.severity, ev.hp_before * 100.0, ev.hp_after * 100.0);
            return buf;
        case EventKind::LimbInjury:
            std::snprintf(buf, sizeof(buf), "肢体损伤 [%s]%s",
                          ev.limb_name.empty() ? ("槽位" + std::to_string(ev.slot)).c_str() : ev.limb_name.c_str(),
                          ev.bleeding ? " (流血)" : "");
            return buf;
        case EventKind::StatusEffect:
            return "异常状态 [" + (ev.effect_label.empty() ? "status" : ev.effect_label) + "]";
        case EventKind::Downed:
            return "倒地 (Downed)";
        case EventKind::Death:
            return "阵亡";
        case EventKind::Revive:
            return "复活 / 增援";
        case EventKind::LowHealth:
            std::snprintf(buf, sizeof(buf), "低血量 (%.0f%%)", ev.ratio * 100.0);
            return buf;
        case EventKind::Recovered:
            std::snprintf(buf, sizeof(buf), "血量恢复 (%.0f%%)", ev.ratio * 100.0);
            return buf;
        case EventKind::FeedbackButton:
            std::snprintf(buf, sizeof(buf), "手机反馈按钮 #%d", ev.button);
            return buf;
        default:
            return ev.custom_name.empty() ? "事件" : ev.custom_name;
    }
}

} // namespace hd2
