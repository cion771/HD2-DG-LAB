#pragma once

#include "events.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hd2 {

std::string detect_lan_ip();
std::string generate_uuid_v4();

class Device {
public:
    virtual ~Device() = default;
    virtual std::string kind() const = 0;
    virtual bool start(std::string& err) = 0;
    virtual void stop() = 0;
    virtual void set_strength(const std::string& channel, int value) = 0;
    virtual void send_pulse(const std::string& channel, const std::vector<std::string>& units) = 0;
    virtual void clear_queue(const std::string& channel) = 0;
    virtual void mute() = 0;
    virtual DeviceState state() const = 0;
    virtual std::string ws_url() const { return {}; }
    virtual std::string qr_payload() const { return {}; }
};

class MockDevice final : public Device {
public:
    std::string kind() const override { return "mock"; }
    bool start(std::string& err) override;
    void stop() override;
    void set_strength(const std::string& channel, int value) override;
    void send_pulse(const std::string& channel, const std::vector<std::string>& units) override;
    void clear_queue(const std::string& channel) override;
    void mute() override;
    DeviceState state() const override;

private:
    mutable std::mutex mu_;
    DeviceState state_;
};

class DgLabSocketDevice final : public Device {
public:
    using EventCallback = std::function<void(const Event&)>;

    DgLabSocketDevice(std::string host, int port, std::string advertise_ip, EventCallback on_event = nullptr);
    ~DgLabSocketDevice() override { stop(); }

    std::string kind() const override { return "socket"; }
    bool start(std::string& err) override;
    void stop() override;
    void set_strength(const std::string& channel, int value) override;
    void send_pulse(const std::string& channel, const std::vector<std::string>& units) override;
    void clear_queue(const std::string& channel) override;
    void mute() override;
    DeviceState state() const override;
    std::string ws_url() const override;
    std::string qr_payload() const override;

private:
    struct Client {
        uintptr_t sock = ~uintptr_t(0);
        bool upgraded = false;
        bool bound = false;
        std::string target_id;
        std::string recv_buf;
    };

    void run_loop();
    void handle_http_upgrade(Client& c);
    void handle_ws_frames(Client& c);
    void handle_json_message(Client& c, const std::string& text);
    void send_ws_frame(uintptr_t sock, uint8_t opcode, const std::string& payload);
    void send_raw_json(uintptr_t sock, const std::string& json_str);
    void broadcast_msg(const std::string& msg, const std::string& type = "msg");
    void queue_outbound(const std::string& type, const std::string& msg);

    std::string host_;
    int port_ = 9999;
    std::string advertise_ip_;
    std::string client_id_;
    EventCallback on_event_;

    mutable std::mutex state_mu_;
    DeviceState state_;

    std::mutex out_mu_;
    std::vector<std::pair<std::string, std::string>> outbound_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_req_{false};
    uintptr_t listen_sock_ = ~uintptr_t(0);
    std::thread thread_;
};

} // namespace hd2
