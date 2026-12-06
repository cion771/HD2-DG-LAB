#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>

namespace hd2 {

inline constexpr const char* APP_VERSION = "0.9.4-cpp";
inline constexpr const char* APP_NAME = "HD2-DG-LAB";

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

inline double monotonic_now() {
    using clock = std::chrono::steady_clock;
    static const auto t0 = clock::now();
    return std::chrono::duration<double>(clock::now() - t0).count();
}

inline std::string wall_clock_hms() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%H:%M:%S");
    return oss.str();
}

inline std::string wall_clock_iso() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_s(&tm_buf, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

inline std::filesystem::path default_data_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::filesystem::path(buf) / L"hd2-DG-LAB";
    }
    return std::filesystem::current_path() / L"hd2-DG-LAB-data";
}

inline std::filesystem::path default_bridge_dir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::filesystem::path(buf) / L"hd2coyote";
    }
    return std::filesystem::current_path() / L"hd2coyote";
}

class FileLogger {
public:
    static FileLogger& instance() {
        static FileLogger logger;
        return logger;
    }

    void init(const std::filesystem::path& path) {
        std::lock_guard<std::mutex> lk(mu_);
        path_ = path;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        rotate_if_needed_locked();
        initialized_ = true;
    }

    void log(const char* level, const std::string& msg) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!initialized_) return;
        rotate_if_needed_locked();
        std::ofstream ofs(path_, std::ios::app | std::ios::binary);
        if (ofs) {
            ofs << wall_clock_iso() << " " << level << " | " << msg << "\n";
        }
    }

    std::filesystem::path path() const {
        std::lock_guard<std::mutex> lk(mu_);
        return path_;
    }

private:
    void rotate_if_needed_locked() {
        std::error_code ec;
        if (std::filesystem::exists(path_, ec) &&
            std::filesystem::file_size(path_, ec) > 2'000'000) {
            auto p2 = path_;
            p2 += L".2";
            auto p1 = path_;
            p1 += L".1";
            std::filesystem::remove(p2, ec);
            if (std::filesystem::exists(p1, ec)) {
                std::filesystem::rename(p1, p2, ec);
            }
            std::filesystem::rename(path_, p1, ec);
        }
    }

    mutable std::mutex mu_;
    std::filesystem::path path_;
    bool initialized_ = false;
};

inline void log_info(const std::string& msg) { FileLogger::instance().log("INFO", msg); }
inline void log_warn(const std::string& msg) { FileLogger::instance().log("WARN", msg); }
inline void log_error(const std::string& msg) { FileLogger::instance().log("ERROR", msg); }

} // namespace hd2
