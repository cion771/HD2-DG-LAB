#pragma once

#include "config.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace hd2::waves {

inline constexpr int FREQ_MIN = 10;
inline constexpr int FREQ_MAX = 240;
inline constexpr int UNIT_MS = 100;
inline constexpr int SUB_PULSES = 4;

int clamp_freq(double freq);
int clamp_intensity(double intensity);
std::string unit(double freq, double intensity);
std::string unit4(const std::array<double, 4>& freqs, const std::array<double, 4>& intensities);
int units_for(double ms);

bool is_valid_hex_unit(const std::string& s);
std::vector<std::string> parse_units_text(const std::string& text);

std::vector<std::string> preset_names();
double preset_default_freq(const std::string& name);
bool is_preset(const std::string& name);

std::vector<std::string> build_preset(const std::string& name, double duration_ms,
                                      double peak = 100.0,
                                      std::optional<double> freq = std::nullopt);

// Resolves from custom WaveLibConfig first, then falls back to built-in preset.
std::vector<std::string> resolve_wave(const AppConfig& cfg, const std::string& name,
                                      double duration_ms, double peak = 100.0,
                                      std::optional<double> freq = std::nullopt);

// Decodes hex units into per-subpulse intensity (0..100) for UI waveform preview.
std::vector<float> decode_intensity_samples(const std::vector<std::string>& units, int max_samples = 160);

// Import/export compatible with DG-Lab-Punishment and HD2-DG-LAB wave JSON.
std::string export_waves_json(const WaveLibConfig& lib);
int import_waves_json(WaveLibConfig& lib, const std::string& json_text, std::string& err);

} // namespace hd2::waves
