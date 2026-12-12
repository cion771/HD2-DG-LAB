#pragma once

#include "config.hpp"
#include "events.hpp"

#include <optional>
#include <string>

namespace hd2 {

class PunishmentRamp {
public:
    explicit PunishmentRamp(const RampConfig& cfg);
    void reconfigure(const RampConfig& cfg);
    void reset(double now);
    void note_hp(std::optional<double> hp);
    void on_event(const Event& ev, double now);
    void tick(double now);

    double accumulated() const { return acc_; }
    double hp_component() const;
    double bonus() const;
    bool applies_to(const std::string& rule_name) const;
    double bonus_for(const std::string& rule_name) const;
    std::string describe() const;

private:
    RampConfig cfg_;
    double acc_ = 0.0;
    std::optional<double> hp_;
    double last_event_ = 0.0;
    double last_tick_ = 0.0;
};

} // namespace hd2
