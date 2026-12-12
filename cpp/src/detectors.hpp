#pragma once

#include "config.hpp"
#include "events.hpp"

#include <optional>
#include <string>
#include <vector>

namespace hd2 {

class HealthTracker {
public:
    explicit HealthTracker(const DetectConfig& cfg);
    void reset();
    void ignore_damage_for(double seconds, double now);
    std::vector<Event> update(std::optional<double> hp, double now);
    std::vector<Event> flush_due(double now, bool force = false);
    bool low() const { return low_; }

private:
    void clear_pending();

    DetectConfig cfg_;
    std::optional<double> prev_;
    double pending_ = 0.0;
    std::optional<double> pending_started_;
    std::optional<double> pending_before_;
    bool low_ = false;
    double ignore_until_ = 0.0;
};

class InjuryTracker {
public:
    InjuryTracker(const DetectConfig& cfg, int slots, std::vector<std::string> names = {});
    std::vector<Event> update(const std::vector<double>& scores, double bleeding, double now);
    void clear();
    void set_names(const std::vector<std::string>& names) { names_ = names; }
    const std::vector<bool>& active() const { return active_; }

private:
    DetectConfig cfg_;
    int slots_ = 6;
    std::vector<std::string> names_;
    std::vector<bool> active_;
    std::vector<double> last_hit_;
};

class DeathTracker {
public:
    explicit DeathTracker(const DetectConfig& cfg);
    std::vector<Event> update(std::optional<double> hp, double death_score, double now, double threshold);
    bool dead() const { return dead_; }

private:
    DetectConfig cfg_;
    bool dead_ = false;
    std::optional<double> since_;
};

class EventTrackers {
public:
    explicit EventTrackers(const AppConfig& cfg);
    void reconfigure(const AppConfig& cfg);
    void reset();
    bool dead() const { return death_.dead(); }
    bool low_health() const { return health_.low(); }
    const std::vector<bool>& active_limbs() const { return injury_.active(); }

    std::vector<Event> process(const StateSample& sample);
    std::vector<Event> flush_due(double now);

private:
    AppConfig cfg_;
    HealthTracker health_;
    InjuryTracker injury_;
    DeathTracker death_;
};

} // namespace hd2
