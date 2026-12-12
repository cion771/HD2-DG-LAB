#include "ramp.hpp"

#include <algorithm>
#include <cstdio>

namespace hd2 {

PunishmentRamp::PunishmentRamp(const RampConfig& cfg) : cfg_(cfg) {}

void PunishmentRamp::reconfigure(const RampConfig& cfg) {
    cfg_ = cfg;
    if (!cfg_.enabled) acc_ = 0.0;
}

void PunishmentRamp::reset(double now) {
    acc_ = 0.0;
    last_event_ = now;
    last_tick_ = now;
}

void PunishmentRamp::note_hp(std::optional<double> hp) {
    if (!hp.has_value()) {
        hp_.reset();
        return;
    }
    hp_ = std::clamp(*hp, 0.0, 1.0);
}

void PunishmentRamp::on_event(const Event& ev, double now) {
    last_tick_ = now;
    if (!cfg_.enabled) return;
    if ((ev.kind == EventKind::Death || ev.kind == EventKind::Revive) && cfg_.reset_on_death) {
        acc_ = 0.0;
        return;
    }
    std::string rname = rule_name_for(ev);
    bool applies = std::find(cfg_.apply_to.begin(), cfg_.apply_to.end(), rname) != cfg_.apply_to.end();
    if (!applies) return;
    double cap = std::max(0.0, cfg_.ceiling_pct);
    acc_ = std::min(cap, acc_ + std::max(0.0, cfg_.per_event));
    last_event_ = now;
}

void PunishmentRamp::tick(double now) {
    if (last_tick_ <= 0.0) {
        last_tick_ = now;
        return;
    }
    double dt = std::max(0.0, now - last_tick_);
    last_tick_ = now;
    if (!cfg_.enabled || dt <= 0.0 || last_event_ <= 0.0) return;
    if (now - last_event_ < std::max(0.0, cfg_.decay_after_s)) return;
    acc_ = std::max(0.0, acc_ - std::max(0.0, cfg_.decay_per_s) * dt);
}

double PunishmentRamp::hp_component() const {
    if (!hp_.has_value()) return 0.0;
    return std::max(0.0, cfg_.hp_missing_pct) * (1.0 - *hp_);
}

double PunishmentRamp::bonus() const {
    if (!cfg_.enabled) return 0.0;
    double cap = std::max(0.0, cfg_.ceiling_pct);
    return std::min(cap, acc_ + hp_component());
}

bool PunishmentRamp::applies_to(const std::string& rule_name) const {
    if (!cfg_.enabled || rule_name.empty()) return false;
    if (std::find(cfg_.apply_to.begin(), cfg_.apply_to.end(), rule_name) != cfg_.apply_to.end()) {
        return true;
    }
    if (rule_name.rfind("status_effect.", 0) == 0) {
        return std::find(cfg_.apply_to.begin(), cfg_.apply_to.end(), "status_effect") != cfg_.apply_to.end();
    }
    return false;
}

double PunishmentRamp::bonus_for(const std::string& rule_name) const {
    return applies_to(rule_name) ? bonus() : 0.0;
}

std::string PunishmentRamp::describe() const {
    if (!cfg_.enabled) return "未启用";
    char buf[160];
    std::snprintf(buf, sizeof(buf), "累积 %.1f%% + 缺血 %.1f%% = +%.1f%% (封顶 %.0f%%)",
                  acc_, hp_component(), bonus(), cfg_.ceiling_pct);
    return buf;
}

} // namespace hd2
