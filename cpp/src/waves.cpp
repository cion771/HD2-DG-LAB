#include "waves.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace hd2::waves {

int clamp_freq(double freq) {
    int v = (int)std::lround(freq);
    return std::clamp(v, FREQ_MIN, FREQ_MAX);
}

int clamp_intensity(double intensity) {
    int v = (int)std::lround(intensity);
    return std::clamp(v, 0, 100);
}

std::string unit(double freq, double intensity) {
    int f = clamp_freq(freq);
    int i = clamp_intensity(intensity);
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X%02X%02X",
                  f, f, f, f, i, i, i, i);
    return std::string(buf, 16);
}

std::string unit4(const std::array<double, 4>& freqs, const std::array<double, 4>& intensities) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X%02X%02X",
                  clamp_freq(freqs[0]), clamp_freq(freqs[1]),
                  clamp_freq(freqs[2]), clamp_freq(freqs[3]),
                  clamp_intensity(intensities[0]), clamp_intensity(intensities[1]),
                  clamp_intensity(intensities[2]), clamp_intensity(intensities[3]));
    return std::string(buf, 16);
}

int units_for(double ms) {
    return std::max(1, (int)std::lround(ms / (double)UNIT_MS));
}

bool is_valid_hex_unit(const std::string& s) {
    if (s.size() != 16) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    // Check frequencies in DG-LAB legal range [FREQ_MIN, FREQ_MAX] (10..240)
    for (int k = 0; k < 4; ++k) {
        int freq = std::stoi(s.substr(k * 2, 2), nullptr, 16);
        if (freq < FREQ_MIN || freq > FREQ_MAX) return false;
    }
    // Check intensities <= 100 (0x64)
    for (int k = 4; k < 8; ++k) {
        int val = std::stoi(s.substr(k * 2, 2), nullptr, 16);
        if (val > 100) return false;
    }
    return true;
}

std::vector<std::string> parse_units_text(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&]() {
        if (!cur.empty()) {
            std::string up = cur;
            for (auto& c : up) c = (char)std::toupper((unsigned char)c);
            if (is_valid_hex_unit(up)) out.push_back(up);
            cur.clear();
        }
    };
    for (char c : text) {
        if (std::isxdigit((unsigned char)c)) cur.push_back(c);
        else flush();
    }
    flush();
    return out;
}

std::vector<std::string> preset_names() {
    return {"pinch", "sting", "buzz", "ramp_up", "breath", "heartbeat", "death"};
}

double preset_default_freq(const std::string& name) {
    if (name == "pinch") return 60.0;
    if (name == "sting") return 120.0;
    if (name == "buzz") return 30.0;
    if (name == "ramp_up") return 20.0;
    if (name == "breath") return 10.0;
    if (name == "heartbeat") return 10.0;
    if (name == "death") return 25.0;
    return 30.0;
}

bool is_preset(const std::string& name) {
    for (const auto& p : preset_names()) {
        if (p == name) return true;
    }
    return false;
}

std::vector<std::string> build_preset(const std::string& name, double duration_ms,
                                      double peak, std::optional<double> freq_opt) {
    std::string key = name.empty() ? "pinch" : name;
    for (auto& c : key) c = (char)std::tolower((unsigned char)c);
    if (!is_preset(key)) key = "pinch";

    double f = freq_opt.value_or(preset_default_freq(key));
    double p = (double)clamp_intensity(peak);
    int n = units_for(duration_ms);
    std::vector<std::string> out;
    out.reserve(n);

    if (key == "pinch") {
        std::array<double, 4> fs = {f, f, f, f};
        std::array<double, 4> is = {p, 0.0, 0.0, 0.0};
        std::string u = unit4(fs, is);
        for (int k = 0; k < n; ++k) out.push_back(u);
    } else if (key == "sting") {
        for (int k = 0; k < n; ++k) {
            double i = (k == 0) ? p * 0.7 : (k == 1 ? p : 0.0);
            out.push_back(unit(f, i));
        }
    } else if (key == "buzz") {
        std::string u = unit(f, p);
        for (int k = 0; k < n; ++k) out.push_back(u);
    } else if (key == "ramp_up") {
        for (int k = 0; k < n; ++k) {
            double r = (double)k / (double)std::max(1, n - 1);
            out.push_back(unit(f, p * 0.15 + (p - p * 0.15) * r));
        }
    } else if (key == "breath") {
        for (int k = 0; k < n; ++k) {
            double r = (double)k / (double)std::max(1, n - 1);
            double i = 0.0;
            if (r < 0.4) i = p * (r / 0.4);
            else if (r < 0.7) i = p;
            else i = p * (1.0 - (r - 0.7) / 0.3);
            out.push_back(unit(f, i));
        }
    } else if (key == "heartbeat") {
        int period = std::max(3, 900 / UNIT_MS);
        for (int k = 0; k < n; ++k) {
            int pos = k % period;
            double i = 0.0;
            if (pos == 0) i = p;
            else if (pos == 1) i = p * 0.45;
            else if (pos == 2 && period > 6) i = p * 0.75;
            out.push_back(unit(f, i));
        }
    } else if (key == "death") {
        int stroke = std::max(3, n / 4);
        int gap = (n > stroke * 3) ? std::max(1, (n - stroke * 3) / 3) : 0;
        const double scales[3] = {0.55, 0.80, 1.00};
        for (int s = 0; s < 3; ++s) {
            int head = std::max(1, stroke / 3);
            int body = std::max(1, stroke - head);
            for (int h = 0; h < head; ++h) {
                out.push_back(unit(f, p * scales[s] * 0.35));
            }
            for (int k = 0; k < body; ++k) {
                double fk = f * (1.0 - 0.25 * (double)k / (double)std::max(1, body - 1));
                out.push_back(unit(fk, p * scales[s]));
            }
            for (int g = 0; g < gap; ++g) {
                out.push_back(unit(f, 0.0));
            }
        }
        while ((int)out.size() < n) out.push_back(unit(f, 0.0));
        out.resize(n);
    }
    return out;
}

std::vector<std::string> resolve_wave(const AppConfig& cfg, const std::string& name,
                                      double duration_ms, double peak,
                                      std::optional<double> freq) {
    auto it = cfg.waves.entries.find(name);
    if (it != cfg.waves.entries.end()) {
        const auto& e = it->second;
        int n = units_for(duration_ms);
        if (!e.units.empty()) {
            std::vector<std::string> valid;
            for (const auto& u : e.units) {
                if (is_valid_hex_unit(u)) valid.push_back(u);
            }
            if (!valid.empty()) {
                std::vector<std::string> out;
                out.reserve(n);
                for (int k = 0; k < n; ++k) out.push_back(valid[k % valid.size()]);
                return out;
            }
        }
        if (!e.preset.empty()) {
            return build_preset(e.preset, duration_ms, e.peak > 0 ? e.peak : peak,
                                freq.has_value() ? freq : e.freq);
        }
    }
    return build_preset(name, duration_ms, peak, freq);
}

std::vector<float> decode_intensity_samples(const std::vector<std::string>& units, int max_samples) {
    std::vector<float> samples;
    for (const auto& u : units) {
        if (u.size() != 16) continue;
        for (int k = 4; k < 8; ++k) {
            if ((int)samples.size() >= max_samples) return samples;
            try {
                int v = std::stoi(u.substr(k * 2, 2), nullptr, 16);
                samples.push_back((float)std::clamp(v, 0, 100));
            } catch (...) {
                samples.push_back(0.0f);
            }
        }
    }
    return samples;
}

std::string export_waves_json(const WaveLibConfig& lib) {
    nlohmann::json root = nlohmann::json::object();
    for (const auto& [name, e] : lib.entries) {
        nlohmann::json j = {
            {"units", e.units},
            {"preset", e.preset},
            {"peak", e.peak},
            {"default_ms", e.default_ms},
            {"note", e.note},
        };
        if (e.freq.has_value()) j["freq"] = *e.freq;
        else j["freq"] = nullptr;
        root[name] = j;
    }
    return root.dump(2);
}

int import_waves_json(WaveLibConfig& lib, const std::string& json_text, std::string& err) {
    try {
        auto j = nlohmann::json::parse(json_text);
        int count = 0;
        if (j.is_object()) {
            const auto& src = (j.contains("entries") && j["entries"].is_object()) ? j["entries"] : j;
            for (const auto& [k, v] : src.items()) {
                if (k.empty()) continue;
                WaveEntry e;
                if (v.is_array()) {
                    for (const auto& item : v) {
                        if (item.is_string() && is_valid_hex_unit(item.get<std::string>())) {
                            e.units.push_back(item.get<std::string>());
                        }
                    }
                } else if (v.is_object()) {
                    if (v.contains("units") && v["units"].is_array()) {
                        for (const auto& item : v["units"]) {
                            if (item.is_string() && is_valid_hex_unit(item.get<std::string>())) {
                                e.units.push_back(item.get<std::string>());
                            }
                        }
                    }
                    if (v.contains("pulse_data") && v["pulse_data"].is_array()) {
                        for (const auto& item : v["pulse_data"]) {
                            if (item.is_string() && is_valid_hex_unit(item.get<std::string>())) {
                                e.units.push_back(item.get<std::string>());
                            }
                        }
                    }
                    if (v.contains("preset") && v["preset"].is_string()) e.preset = v["preset"].get<std::string>();
                    if (v.contains("freq") && v["freq"].is_number()) e.freq = v["freq"].get<double>();
                    if (v.contains("peak") && v["peak"].is_number()) e.peak = v["peak"].get<double>();
                    if (v.contains("default_ms") && v["default_ms"].is_number()) e.default_ms = v["default_ms"].get<double>();
                    if (v.contains("note") && v["note"].is_string()) e.note = v["note"].get<std::string>();
                }
                if (!e.units.empty() || !e.preset.empty()) {
                    lib.entries[k] = std::move(e);
                    ++count;
                }
            }
        }
        return count;
    } catch (const std::exception& ex) {
        err = ex.what();
        return -1;
    }
}

} // namespace hd2::waves
