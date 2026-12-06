#pragma once

#include <string>

namespace hd2 {

struct UpdateResult {
    bool checked = false;
    bool ok = false;
    bool has_update = false;
    std::string current_version;
    std::string latest_version;
    std::string release_url;
    std::string message;
};

// Synchronous manual check against GitHub Releases API (run on background thread).
UpdateResult check_github_update(const std::string& repo, const std::string& current_version, double timeout_s = 6.0);

} // namespace hd2
