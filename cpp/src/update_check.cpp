#include "update_check.hpp"
#include "version.hpp"

#include <winhttp.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <regex>

namespace hd2 {

namespace {

inline constexpr size_t MAX_UPDATE_BODY_BYTES = 512 * 1024;

bool is_valid_repo(const std::string& repo) {
    static const std::regex kRepoRe("^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$");
    return std::regex_match(repo, kRepoRe);
}

bool is_safe_release_url(const std::string& url) {
    return url.rfind("https://github.com/", 0) == 0 || url.rfind("https://", 0) == 0;
}

bool parse_semver(const std::string& raw, std::array<int, 3>& out) {
    std::string s = raw;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    // Strip pre-release / build metadata suffix (-rc.1, +build)
    auto sep = s.find_first_of("-+");
    if (sep != std::string::npos) s.resize(sep);
    int major = 0, minor = 0, patch = 0;
    int got = std::sscanf(s.c_str(), "%d.%d.%d", &major, &minor, &patch);
    if (got < 2 || major < 0 || minor < 0 || patch < 0) return false;
    out = {major, minor, (got >= 3) ? patch : 0};
    return true;
}

} // namespace

UpdateResult check_github_update(const std::string& repo, const std::string& current_version, double timeout_s) {
    UpdateResult res;
    res.checked = true;
    res.current_version = current_version;
    if (repo.empty() || !is_valid_repo(repo)) {
        res.message = repo.empty() ? "未配置更新仓库" : "更新仓库格式无效（应为 owner/repo）";
        return res;
    }

    std::wstring ua = L"HD2-DG-LAB-CPP/" + utf8_to_wide(APP_VERSION);
    HINTERNET hSession = WinHttpOpen(ua.c_str(),
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        res.message = "WinHTTP 初始化失败";
        return res;
    }
    double clamped_timeout = std::isfinite(timeout_s) ? std::clamp(timeout_s, 1.0, 30.0) : 6.0;
    int ms = (int)(clamped_timeout * 1000.0);
    WinHttpSetTimeouts(hSession, ms, ms, ms, ms);

    HINTERNET hConnect = WinHttpConnect(hSession, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        res.message = "无法连接 api.github.com";
        return res;
    }

    std::wstring path = L"/repos/" + utf8_to_wide(repo) + L"/releases/latest";
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        res.message = "创建请求失败";
        return res;
    }

    std::string body;
    bool sent = WinHttpSendRequest(hRequest, L"Accept: application/vnd.github+json\r\n", -1L,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr);
    if (sent) {
        DWORD status = 0;
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            if (body.size() >= MAX_UPDATE_BODY_BYTES) break;
            DWORD to_read = (DWORD)std::min<size_t>((size_t)avail, MAX_UPDATE_BODY_BYTES - body.size());
            std::string chunk(to_read, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest, chunk.data(), to_read, &read) && read > 0) {
                chunk.resize(read);
                body += chunk;
            } else {
                break;
            }
        }
        if (status == 200) {
            try {
                auto j = nlohmann::json::parse(body);
                if (!j.is_object()) {
                    res.message = "GitHub Release 响应格式无效";
                } else {
                    std::string tag = (j.contains("tag_name") && j["tag_name"].is_string())
                                          ? j["tag_name"].get<std::string>() : "";
                    std::string fallback_url = "https://github.com/" + repo + "/releases";
                    std::string url = (j.contains("html_url") && j["html_url"].is_string())
                                          ? j["html_url"].get<std::string>() : fallback_url;
                    if (!is_safe_release_url(url)) url = fallback_url;

                    res.ok = true;
                    res.latest_version = tag;
                    res.release_url = url;

                    std::array<int, 3> cur_v{}, lat_v{};
                    if (parse_semver(current_version, cur_v) && parse_semver(tag, lat_v)) {
                        res.has_update = (lat_v > cur_v);
                    } else {
                        std::string clean_tag = (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) ? tag.substr(1) : tag;
                        res.has_update = !clean_tag.empty() && clean_tag != current_version;
                    }
                    res.message = res.has_update ? ("发现新版本：" + tag) : ("已是最新版本（" + tag + "）");
                }
            } catch (...) {
                res.message = "解析 GitHub Release 响应失败";
            }
        } else {
            res.message = "GitHub 返回 HTTP " + std::to_string(status);
        }
    } else {
        res.message = "网络请求失败（请检查网络或代理设置）";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}

} // namespace hd2
