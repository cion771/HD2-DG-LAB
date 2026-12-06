#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace hd2 {

struct BridgeConfig {
    std::string mode = "safe";            // safe | net | recon | live
    std::string source = "auto";          // auto | hd2data | direct
    std::string transport = "auto";       // auto | file | udp
    int port = 47777;
    double interval = 0.1;
    std::string profile = "steam_25480438";
};

struct Mdl3Environment {
    bool mdl3_installed = false;          // C:\ProgramData\MDL3 exists
    std::string mdl3_root;
    std::string mods_dir;                 // C:\ProgramData\MDL\Helldivers2\Mods (dev.47+)
    bool mod_deployed = false;            // ...\Mods\hd2coyote\mod.lua exists
    bool has_hd2data_source = false;      // ...\Mods\hd2coyote\sources\hd2data.lua exists
    std::string local_addon_src;          // Found addon/ folder next to exe or workspace
};

struct BridgeDiagnostics {
    std::string dir;
    std::string config_path;
    bool config_exists = false;
    std::string config_text;
    BridgeConfig parsed;
    Mdl3Environment mdl3;
    std::string status_text;
    std::string bridge_state_preview;
    std::string last_run;
    std::string loader_line;
    std::vector<std::string> log_tail;
    std::vector<std::string> recon_tail;
    std::vector<std::string> desktop_log_tail;
};

BridgeConfig parse_bridge_config(const std::string& text);
std::string render_bridge_config(const BridgeConfig& cfg);
bool write_bridge_config(const std::filesystem::path& bridge_dir, const BridgeConfig& cfg, std::string& err);
Mdl3Environment detect_mdl3_environment();
bool deploy_mdl3_mod(const std::filesystem::path& addon_src, const std::filesystem::path& mods_dir, std::string& err);
bool undeploy_mdl3_mod(const std::filesystem::path& mods_dir, std::string& err);
BridgeDiagnostics read_bridge_diagnostics(const std::filesystem::path& bridge_dir,
                                          const std::filesystem::path& desktop_log_path);

} // namespace hd2
