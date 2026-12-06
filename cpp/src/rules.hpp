#pragma once

#include "config.hpp"
#include "events.hpp"

#include <map>
#include <string>
#include <vector>

namespace hd2 {

struct Action {
    std::string name;
    double pct = 0.0;
    std::vector<std::string> units;
    double duration_ms = 400.0;
    double attack_ms = 150.0;
    double release_ms = 800.0;
    std::string channel = "A"; // "A" | "B" | "both"
    int priority = 1;
    double repeat_ms = 0.0;
    double period_ms = 0.0;
    double created = 0.0;
};

class RuleEngine {
public:
    explicit RuleEngine(const AppConfig& cfg);
    void reconfigure(const AppConfig& cfg);
    void reset_cooldowns();
    std::vector<Action> actions(const Event& ev, double now);

private:
    RuleConfig get_rule(const std::string& name) const;
    bool cooldown_ok(const std::string& key, double ms, double now);
    std::string pick_channel(const RuleConfig& rule);
    Action make_action(const std::string& name, const RuleConfig& rule, double pct,
                       double duration_ms, double now);

    AppConfig cfg_;
    std::map<std::string, double> last_;
    int alternate_ = 0;
};

} // namespace hd2
