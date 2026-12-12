#pragma once

#include "config.hpp"
#include "events.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hd2 {

struct SourceStatus {
    std::string id;
    std::string name;
    std::string description;
    bool enabled = false;
    bool running = false;
    bool receiving = false;
    std::string detail;
    double last_rx = 0.0;
    uint64_t packets = 0;
};

using SampleCallback = std::function<void(const StateSample&)>;
using DirectEventCallback = std::function<void(const Event&)>;

class SourceManager {
public:
    SourceManager(std::filesystem::path bridge_dir);
    ~SourceManager() { stop(); }

    void start(const AppConfig& cfg, SampleCallback on_sample, DirectEventCallback on_event);
    void stop();
    void update_vision(const VisionConfig& vcfg);
    bool running() const { return running_.load(); }
    std::vector<SourceStatus> statuses(const AppConfig& cfg) const;

    // Simple GDI vision calibration helper: captures screen ROI brightness preview
    static bool sample_hp_bar_gdi(const Box& box, double brightness_threshold, double& out_hp);

private:
    void run_udp(std::string host, int port);
    void run_bridge_file(double timeout_s);
    void run_vision();
    void parse_json_payload(const std::string& text, const std::string& src_name);

    std::filesystem::path bridge_dir_;
    SampleCallback on_sample_;
    DirectEventCallback on_event_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_req_{false};
    std::vector<std::thread> threads_;

    mutable std::mutex vision_mu_;
    VisionConfig vision_cfg_;

    mutable std::mutex stat_mu_;
    std::map<std::string, SourceStatus> stats_;
};

} // namespace hd2
