#include "detectors.hpp"

#include <algorithm>

namespace hd2 {

HealthTracker::HealthTracker(const DetectConfig& cfg) : cfg_(cfg) {}

void HealthTracker::clear_pending() {
    pending_ = 0.0;
    pending_started_.reset();
    pending_before_.reset();
}

std::vector<Event> HealthTracker::flush_due(double now, bool force) {
    if (!pending_started_.has_value() || !pending_before_.has_value()) return {};
    double window_s = std::max(0.0, cfg_.damage_merge_window_ms) / 1000.0;
    if (!force && now < *pending_started_ + window_s) return {};
    double amount = pending_;
    double before = *pending_before_;
    clear_pending();
    double severity = amount * 100.0;
    if (severity < std::max(0.0, cfg_.damage_min_pct)) return {};
    Event ev;
    ev.kind = EventKind::Damage;
    ev.t = now;
    ev.severity = severity;
    ev.hp_before = before;
    ev.hp_after = std::max(0.0, before - amount);
    return {ev};
}

void HealthTracker::reset() {
    prev_.reset();
    clear_pending();
    low_ = false;
}

void HealthTracker::ignore_damage_for(double seconds, double now) {
    ignore_until_ = now + std::max(0.0, seconds);
    clear_pending();
}

std::vector<Event> HealthTracker::update(std::optional<double> hp, double now) {
    auto events = flush_due(now, false);
    if (!hp.has_value()) return events;
    double cur = std::clamp(*hp, 0.0, 1.0);
    if (!prev_.has_value()) {
        prev_ = cur;
        return events;
    }
    double delta = *prev_ - cur;
    if (delta > 0.0 && now >= ignore_until_) {
        if (!pending_started_.has_value()) {
            pending_started_ = now;
            pending_before_ = *prev_;
        }
        pending_ += delta;
        if (std::max(0.0, cfg_.damage_merge_window_ms) == 0.0) {
            auto flushed = flush_due(now, true);
            events.insert(events.end(), flushed.begin(), flushed.end());
        }
    }
    double pct = cur * 100.0;
    if (!low_ && cur > 0.02 && pct <= cfg_.low_health_pct) {
        low_ = true;
        Event ev;
        ev.kind = EventKind::LowHealth;
        ev.t = now;
        ev.ratio = cur;
        events.push_back(ev);
    } else if (low_ && pct >= cfg_.recover_pct) {
        low_ = false;
        Event ev;
        ev.kind = EventKind::Recovered;
        ev.t = now;
        ev.ratio = cur;
        events.push_back(ev);
    }
    prev_ = cur;
    return events;
}

InjuryTracker::InjuryTracker(const DetectConfig& cfg, int slots, std::vector<std::string> names)
    : cfg_(cfg),
      slots_(std::max(1, slots)),
      names_(std::move(names)),
      active_(std::max(1, slots), false),
      last_hit_(std::max(1, slots), 0.0) {}

std::vector<Event> InjuryTracker::update(const std::vector<double>& scores, double bleeding, double now) {
    std::vector<Event> events;
    bool is_bleeding = bleeding >= cfg_.bleeding_min_fraction;
    int n = std::min(slots_, (int)scores.size());
    for (int i = 0; i < n; ++i) {
        bool hit = scores[i] >= cfg_.injury_min_fraction;
        if (hit) {
            last_hit_[i] = now;
            if (!active_[i]) {
                active_[i] = true;
                Event ev;
                ev.kind = EventKind::LimbInjury;
                ev.t = now;
                ev.slot = i;
                ev.bleeding = is_bleeding;
                ev.limb_name = (i < (int)names_.size()) ? names_[i] : ("槽位" + std::to_string(i));
                events.push_back(ev);
            }
        } else if (active_[i] && (now - last_hit_[i]) >= cfg_.injury_clear_s) {
            active_[i] = false;
        }
    }
    return events;
}

void InjuryTracker::clear() {
    std::fill(active_.begin(), active_.end(), false);
}

DeathTracker::DeathTracker(const DetectConfig& cfg) : cfg_(cfg) {}

std::vector<Event> DeathTracker::update(std::optional<double> hp, double death_score, double now, double threshold) {
    std::vector<Event> events;
    bool score_hit = death_score >= threshold;
    bool hp_hit = hp.has_value() && *hp <= 0.02;
    if (!dead_) {
        if (score_hit || hp_hit) {
            if (!since_.has_value()) since_ = now;
            if (now - *since_ >= cfg_.dead_hold_s) {
                dead_ = true;
                since_.reset();
                Event ev;
                ev.kind = EventKind::Death;
                ev.t = now;
                events.push_back(ev);
            }
        } else {
            since_.reset();
        }
    } else {
        bool alive = hp.has_value() ? (*hp >= 0.15) : (death_score < threshold * 0.8);
        if (alive) {
            dead_ = false;
            Event ev;
            ev.kind = EventKind::Revive;
            ev.t = now;
            events.push_back(ev);
        }
    }
    return events;
}

EventTrackers::EventTrackers(const AppConfig& cfg)
    : cfg_(cfg),
      health_(cfg.detect),
      injury_(cfg.detect, std::max(1, cfg.hud.injury_slots), cfg.hud.injury_slot_names),
      death_(cfg.detect) {}

void EventTrackers::reconfigure(const AppConfig& cfg) {
    cfg_ = cfg;
    reset();
}

void EventTrackers::reset() {
    health_ = HealthTracker(cfg_.detect);
    injury_ = InjuryTracker(cfg_.detect, std::max(1, cfg_.hud.injury_slots), cfg_.hud.injury_slot_names);
    death_ = DeathTracker(cfg_.detect);
}

std::vector<Event> EventTrackers::process(const StateSample& sample) {
    if (!sample.slot_names.empty()) injury_.set_names(sample.slot_names);
    std::vector<Event> events;
    auto death_events = death_.update(sample.hp, sample.death_score, sample.t, cfg_.detect.death_state_threshold);
    for (const auto& ev : death_events) {
        if (ev.kind == EventKind::Revive) {
            health_.ignore_damage_for(cfg_.detect.revive_ignore_damage_s, sample.t);
            injury_.clear();
        }
    }
    events.insert(events.end(), death_events.begin(), death_events.end());

    auto health_events = health_.update(sample.hp, sample.t);
    if (!death_.dead()) {
        events.insert(events.end(), health_events.begin(), health_events.end());
        auto inj_events = injury_.update(sample.injuries, sample.bleeding, sample.t);
        events.insert(events.end(), inj_events.begin(), inj_events.end());
    }
    return events;
}

std::vector<Event> EventTrackers::flush_due(double now) {
    if (death_.dead()) return {};
    return health_.flush_due(now, false);
}

} // namespace hd2
