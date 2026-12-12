#include "bridge.hpp"
#include "version.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <regex>
#include <sstream>

namespace hd2 {

namespace {

std::string read_text_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::vector<std::string> tail_lines(const std::filesystem::path& p, size_t limit = 60) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::vector<std::string> all;
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        all.push_back(std::move(line));
    }
    if (all.size() <= limit) return all;
    return std::vector<std::string>(all.end() - (std::ptrdiff_t)limit, all.end());
}

std::filesystem::path find_local_addon_dir() {
    std::error_code ec;
    wchar_t exe_buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    auto exe_dir = std::filesystem::path(exe_buf).parent_path();
    std::vector<std::filesystem::path> candidates = {
        exe_dir / L"addon",
        exe_dir.parent_path() / L"addon",
        std::filesystem::current_path() / L"addon",
    };
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c / L"mod.lua", ec) &&
            std::filesystem::exists(c / L"sources" / L"hd2data.lua", ec)) {
            return c;
        }
    }
    return {};
}

std::string strip_lua_comments(const std::string& text) {
    std::istringstream iss(text);
    std::ostringstream oss;
    std::string line;
    while (std::getline(iss, line)) {
        bool in_single = false, in_double = false;
        size_t cut = line.size();
        for (size_t i = 0; i < line.size(); ++i) {
            char ch = line[i];
            if (ch == '\'' && !in_double) in_single = !in_single;
            else if (ch == '"' && !in_single) in_double = !in_double;
            else if (!in_single && !in_double && ch == '-' && i + 1 < line.size() && line[i + 1] == '-') {
                cut = i;
                break;
            }
        }
        oss << line.substr(0, cut) << "\n";
    }
    return oss.str();
}

bool is_reparse_or_symlink(const std::filesystem::path& p) {
    DWORD attrs = GetFileAttributesW(p.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return true;
    }
    std::error_code ec;
    auto st = std::filesystem::symlink_status(p, ec);
    return !ec && std::filesystem::is_symlink(st);
}

} // namespace

BridgeConfig parse_bridge_config(const std::string& text) {
    BridgeConfig out;
    std::string clean = strip_lua_comments(text);
    std::smatch m;
    if (std::regex_search(clean, m, std::regex(R"(mode\s*=\s*['"]([A-Za-z0-9_]+)['"])"))) {
        out.mode = m[1].str();
    }
    if (std::regex_search(clean, m, std::regex(R"(source\s*=\s*['"]([A-Za-z0-9_]+)['"])"))) {
        out.source = m[1].str();
    }
    if (std::regex_search(clean, m, std::regex(R"(transport\s*=\s*['"]([A-Za-z0-9_]+)['"])"))) {
        out.transport = m[1].str();
    }
    if (std::regex_search(clean, m, std::regex(R"(port\s*=\s*(\d+))"))) {
        try { out.port = std::stoi(m[1].str()); } catch (...) {}
    }
    if (std::regex_search(clean, m, std::regex(R"(interval\s*=\s*([\d.]+))"))) {
        try {
            double v = std::stod(m[1].str());
            if (std::isfinite(v)) out.interval = v;
        } catch (...) {}
    }
    if (std::regex_search(clean, m, std::regex(R"(profile\s*=\s*['"]([A-Za-z0-9_]+)['"])"))) {
        out.profile = m[1].str();
    }
    return out;
}

std::string render_bridge_config(const BridgeConfig& cfg) {
    std::ostringstream oss;
    oss << "-- 由 hd2-coyote C++ 桌面端生成（适配 MDL3 3.0.0-dev.70 + HD2 Data Hub 0.7.5，兼容 dev.47+）\n"
        << "-- source: auto（优先 HD2Data）/ hd2data / direct\n"
        << "-- transport: auto（MDL3 无 FFI 时自动走 bridge_state.json）/ file / udp\n"
        << "-- mode: safe（只写日志）/ net（+心跳）/ recon（一次性体检）/ live（实时上报）\n"
        << "return {\n"
        << "  config = {\n"
        << "    mode = '" << cfg.mode << "',\n"
        << "    source = '" << cfg.source << "',\n"
        << "    transport = '" << cfg.transport << "',\n"
        << "    port = " << cfg.port << ",\n"
        << "    interval = " << cfg.interval << ",\n"
        << "    profile = '" << cfg.profile << "',\n"
        << "  },\n"
        << "}\n";
    return oss.str();
}

bool write_bridge_config(const std::filesystem::path& bridge_dir, const BridgeConfig& cfg, std::string& err) {
    static const std::vector<std::string> kModes = {"safe", "net", "menu", "recon", "live"};
    static const std::vector<std::string> kSources = {"auto", "hd2data", "runtime", "direct"};
    static const std::vector<std::string> kTransports = {"auto", "file", "udp"};
    if (std::find(kModes.begin(), kModes.end(), cfg.mode) == kModes.end()) {
        err = "非法 mode：" + cfg.mode;
        return false;
    }
    if (std::find(kSources.begin(), kSources.end(), cfg.source) == kSources.end()) {
        err = "非法 source：" + cfg.source;
        return false;
    }
    if (std::find(kTransports.begin(), kTransports.end(), cfg.transport) == kTransports.end()) {
        err = "非法 transport：" + cfg.transport;
        return false;
    }
    if (cfg.port < 1024 || cfg.port > 65535) {
        err = "port 必须在 1024..65535";
        return false;
    }
    if (!std::isfinite(cfg.interval) || cfg.interval < 0.02 || cfg.interval > 5.0) {
        err = "interval 必须在 0.02..5.0 秒";
        return false;
    }
    if (!std::regex_match(cfg.profile, std::regex("^[A-Za-z0-9_]+$"))) {
        err = "profile 只能包含字母、数字和下划线";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(bridge_dir, ec);
    auto path = bridge_dir / L"bridge_config.lua";
    if (std::filesystem::exists(path, ec)) {
        auto bak = bridge_dir / L"bridge_config.lua.bak";
        std::filesystem::copy_file(path, bak, std::filesystem::copy_options::overwrite_existing, ec);
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        err = "无法写入 " + wide_to_utf8(path.wstring());
        return false;
    }
    ofs << render_bridge_config(cfg);
    return true;
}

Mdl3Environment detect_mdl3_environment() {
    Mdl3Environment env;
    std::error_code ec;

    // MDL3 3.0.0-dev.47+ uses C:\ProgramData\MDL3 and C:\ProgramData\MDL\Helldivers2\Mods
    std::filesystem::path pd_root = L"C:\\ProgramData\\MDL3";
    std::filesystem::path pd_mods = L"C:\\ProgramData\\MDL\\Helldivers2\\Mods";

    wchar_t local_buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local_buf, MAX_PATH);
    std::filesystem::path la_root = (n > 0 && n < MAX_PATH) ? (std::filesystem::path(local_buf) / L"MDL3") : std::filesystem::path();
    std::filesystem::path la_mods = (n > 0 && n < MAX_PATH) ? (std::filesystem::path(local_buf) / L"MDL" / L"Helldivers2" / L"Mods") : std::filesystem::path();

    if (std::filesystem::exists(pd_root, ec)) {
        env.mdl3_installed = true;
        env.mdl3_root = wide_to_utf8(pd_root.wstring());
        env.mods_dir = wide_to_utf8(pd_mods.wstring());
    } else if (!la_root.empty() && std::filesystem::exists(la_root, ec)) {
        env.mdl3_installed = true;
        env.mdl3_root = wide_to_utf8(la_root.wstring());
        env.mods_dir = wide_to_utf8(la_mods.wstring());
    } else {
        env.mdl3_root = wide_to_utf8(pd_root.wstring());
        env.mods_dir = wide_to_utf8(pd_mods.wstring());
    }

    auto mod_dir = std::filesystem::path(utf8_to_wide(env.mods_dir)) / L"hd2coyote";
    env.mod_deployed = std::filesystem::exists(mod_dir / L"mod.lua", ec);
    env.has_hd2data_source = std::filesystem::exists(mod_dir / L"sources" / L"hd2data.lua", ec);

    auto src = find_local_addon_dir();
    if (!src.empty()) env.local_addon_src = wide_to_utf8(src.wstring());
    return env;
}

bool deploy_mdl3_mod(const std::filesystem::path& addon_src, const std::filesystem::path& mods_dir, std::string& err) {
    std::error_code ec;
    if (!mods_dir.is_absolute()) {
        err = "目标 Mods 目录必须是绝对路径";
        return false;
    }
    if (is_reparse_or_symlink(mods_dir)) {
        err = "拒绝向符号链接或目录联接部署";
        return false;
    }
    if (!std::filesystem::exists(addon_src / L"mod.lua", ec)) {
        err = "找不到 addon 源码目录（缺少 mod.lua）";
        return false;
    }
    auto dst = mods_dir / L"hd2coyote";
    if (is_reparse_or_symlink(dst)) {
        err = "目标 hd2coyote 是符号链接或目录联接，已拒绝覆盖";
        return false;
    }
    std::filesystem::create_directories(dst, ec);
    if (ec) {
        err = "无法创建目录 " + wide_to_utf8(dst.wstring()) + "：" + ec.message();
        return false;
    }
    std::filesystem::copy(addon_src, dst,
                          std::filesystem::copy_options::recursive |
                          std::filesystem::copy_options::overwrite_existing,
                          ec);
    if (ec) {
        err = "复制 MDL3 mod 文件失败：" + ec.message();
        return false;
    }
    return true;
}

bool undeploy_mdl3_mod(const std::filesystem::path& mods_dir, std::string& err) {
    std::error_code ec;
    if (!mods_dir.is_absolute()) {
        err = "目标 Mods 目录必须是绝对路径";
        return false;
    }
    if (is_reparse_or_symlink(mods_dir)) {
        err = "拒绝在符号链接或目录联接中删除";
        return false;
    }
    auto dst = mods_dir / L"hd2coyote";
    if (is_reparse_or_symlink(dst)) {
        err = "目标 hd2coyote 是符号链接或目录联接，已拒绝删除";
        return false;
    }
    if (!std::filesystem::exists(dst, ec)) {
        err = "当前未部署 hd2coyote 目录";
        return false;
    }
    // Safety guard: only delete if it looks like our hd2coyote mod directory
    if (!std::filesystem::exists(dst / L"mod.lua", ec) &&
        !std::filesystem::exists(dst / L"entry.lua", ec) &&
        !std::filesystem::exists(dst / L"bridge.lua", ec)) {
        err = "目标目录不像 hd2coyote 桥目录，已拒绝删除";
        return false;
    }
    std::filesystem::remove_all(dst, ec);
    if (ec) {
        err = "撤销部署失败（请先关闭游戏再重试）：" + ec.message();
        return false;
    }
    return true;
}

BridgeDiagnostics read_bridge_diagnostics(const std::filesystem::path& bridge_dir,
                                          const std::filesystem::path& desktop_log_path) {
    BridgeDiagnostics d;
    d.dir = wide_to_utf8(bridge_dir.wstring());
    auto cfg_path = bridge_dir / L"bridge_config.lua";
    d.config_path = wide_to_utf8(cfg_path.wstring());
    std::error_code ec;
    d.config_exists = std::filesystem::exists(cfg_path, ec);
    if (d.config_exists) {
        d.config_text = read_text_file(cfg_path);
        d.parsed = parse_bridge_config(d.config_text);
    }
    d.mdl3 = detect_mdl3_environment();
    auto status_new = bridge_dir / L"hd2_coyote_status.txt";
    d.status_text = std::filesystem::exists(status_new, ec)
        ? read_text_file(status_new)
        : read_text_file(bridge_dir / L"STATUS");
    d.bridge_state_preview = read_text_file(bridge_dir / L"bridge_state.json");
    auto log_new = bridge_dir / L"hd2_coyote_bridge.log";
    d.log_tail = std::filesystem::exists(log_new, ec)
        ? tail_lines(log_new, 60)
        : tail_lines(bridge_dir / L"bridge.log", 60);
    auto recon_new = bridge_dir / L"recon_report.txt";
    d.recon_tail = std::filesystem::exists(recon_new, ec)
        ? tail_lines(recon_new, 60)
        : tail_lines(bridge_dir / L"recon.txt", 60);
    d.desktop_log_tail = tail_lines(desktop_log_path, 60);
    for (auto it = d.log_tail.rbegin(); it != d.log_tail.rend(); ++it) {
        if (!it->empty()) {
            d.last_run = *it;
            break;
        }
    }
    return d;
}

} // namespace hd2
