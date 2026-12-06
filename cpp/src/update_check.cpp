#include "update_check.hpp"
#include "version.hpp"

#include <winhttp.h>
#include <nlohmann/json.hpp>

namespace hd2 {

UpdateResult check_github_update(const std::string& repo, const std::string& current_version, double timeout_s) {
    UpdateResult res;
    res.checked = true;
    res.current_version = current_version;
    if (repo.empty()) {
        res.message = "未配置更新仓库";
        return res;
    }

    HINTERNET hSession = WinHttpOpen(L"HD2-DG-LAB-CPP/0.9.0",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        res.message = "WinHTTP 初始化失败";
        return res;
    }
    int ms = (int)(timeout_s * 1000.0);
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
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (WinHttpReadData(hRequest, chunk.data(), avail, &read) && read > 0) {
                chunk.resize(read);
                body += chunk;
            } else {
                break;
            }
        }
        if (status == 200) {
            try {
                auto j = nlohmann::json::parse(body);
                std::string tag = j.value("tag_name", "");
                std::string url = j.value("html_url", "https://github.com/" + repo + "/releases");
                res.ok = true;
                res.latest_version = tag;
                res.release_url = url;
                std::string clean_tag = (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) ? tag.substr(1) : tag;
                res.has_update = !clean_tag.empty() && current_version.find(clean_tag) == std::string::npos;
                res.message = res.has_update ? ("发现新版本：" + tag) : ("已是最新版本（" + tag + "）");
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
