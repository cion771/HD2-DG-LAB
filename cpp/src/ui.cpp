#include "ui.hpp"
#include "region_picker.hpp"
#include "safety.hpp"
#include "version.hpp"
#include "waves.hpp"

#include <imgui.h>
#include <qrcodegen.hpp>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hd2 {

namespace {

void copy_str(char* dst, size_t n, const std::string& src) {
    if (n == 0) return;
    std::strncpy(dst, src.c_str(), n - 1);
    dst[n - 1] = '\0';
}

void draw_badge(const char* text, const ImVec4& bg, const ImVec4& fg) {
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    const float px = pad.x * 0.9f;
    const float py = pad.y * 0.45f;
    const ImVec2 tsz = ImGui::CalcTextSize(text);
    const ImVec2 sz(tsz.x + px * 2.0f, tsz.y + py * 2.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + sz.x, p0.y + sz.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(bg), pad.y * 1.6f);
    dl->AddText(ImVec2(p0.x + px, p0.y + py), ImGui::ColorConvertFloat4ToU32(fg), text);
    ImGui::Dummy(sz);
}

double safe_clamp(double v, double lo, double hi, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

double safe_min0(double v, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::max(0.0, v);
}

void draw_qr_code(const std::string& payload, float size_px) {
    if (payload.empty()) {
        ImGui::TextDisabled("启动设备服务后，在这里显示连接二维码。");
        return;
    }
    static std::string cached_payload;
    static int cached_n = 0;
    static std::vector<uint8_t> cached_mods;
    static bool cached_ok = false;

    if (payload != cached_payload) {
        cached_payload = payload;
        cached_mods.clear();
        cached_n = 0;
        cached_ok = false;
        try {
            using qrcodegen::QrCode;
            QrCode qr = QrCode::encodeText(payload.c_str(), QrCode::Ecc::MEDIUM);
            cached_n = qr.getSize();
            cached_mods.resize((size_t)cached_n * (size_t)cached_n, 0);
            for (int y = 0; y < cached_n; ++y) {
                for (int x = 0; x < cached_n; ++x) {
                    cached_mods[(size_t)y * (size_t)cached_n + (size_t)x] = qr.getModule(x, y) ? 1 : 0;
                }
            }
            cached_ok = true;
        } catch (...) {
            cached_ok = false;
        }
    }
    if (!cached_ok || cached_n <= 0) {
        ImGui::TextDisabled("连接地址过长，无法生成二维码（请检查广播 IP 配置）。");
        return;
    }

    int n = cached_n;
    int border = 3;
    int total = n + border * 2;
    float cell = size_px / (float)total;

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + size_px, p0.y + size_px), IM_COL32(255, 255, 255, 255), 8.0f);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (cached_mods[(size_t)y * (size_t)n + (size_t)x]) {
                ImVec2 a(p0.x + (x + border) * cell, p0.y + (y + border) * cell);
                ImVec2 b(a.x + cell + 0.5f, a.y + cell + 0.5f);
                dl->AddRectFilled(a, b, IM_COL32(18, 20, 24, 255));
            }
        }
    }
    ImGui::Dummy(ImVec2(size_px, size_px));
}

bool has_item(const std::vector<std::string>& v, const std::string& k) {
    return std::find(v.begin(), v.end(), k) != v.end();
}

void set_item(std::vector<std::string>& v, const std::string& k, bool on) {
    auto it = std::find(v.begin(), v.end(), k);
    if (on && it == v.end()) v.push_back(k);
    else if (!on && it != v.end()) v.erase(it);
}

const char* rule_label_zh(const std::string& k) {
    if (k == "damage") return "受伤 (damage)";
    if (k == "limb_injury") return "肢体损伤 (limb_injury)";
    if (k == "status_effect") return "异常状态 (默认兜底)";
    if (k == "status_effect.toxic_gas") return "毒气 (toxic_gas)";
    if (k == "status_effect.fire") return "着火 (fire)";
    if (k == "status_effect.electric") return "触电 (electric)";
    if (k == "status_effect.bleed") return "流血 (bleed)";
    if (k == "status_effect.acid") return "腐蚀 (acid)";
    if (k == "status_effect.radiation") return "辐射 (radiation)";
    if (k == "downed") return "倒地 (HD2Data downed)";
    if (k == "death") return "阵亡 (death)";
    if (k == "low_health") return "低血量 (low_health)";
    return k.c_str();
}

const char* effect_label_zh(const std::string& e) {
    if (e == "bleed") return "流血";
    if (e == "fire") return "燃烧";
    if (e == "acid") return "腐蚀";
    if (e == "toxic_gas") return "毒气";
    if (e == "electric") return "触电";
    if (e == "radiation") return "辐射";
    if (e == "thornbush") return "荆棘";
    if (e == "barbwire") return "铁丝网";
    return e.c_str();
}

} // namespace

DesktopUI::DesktopUI(ControllerEngine& engine) : engine_(engine) {
    sync_forms_from_config();
    reload_bridge_diag();
}

DesktopUI::~DesktopUI() {
    picker_cancel_.store(true);
    if (picker_thread_.joinable()) {
        picker_thread_.join();
    }
}

void DesktopUI::show_toast(const std::string& msg, bool is_error) {
    toast_msg_ = msg;
    toast_err_ = is_error;
    toast_until_ = monotonic_now() + 4.0;
}

void DesktopUI::sync_forms_from_config() {
    draft_ = engine_.config_copy();
    copy_str(dev_host_, sizeof(dev_host_), draft_.device.host);
    copy_str(dev_adv_ip_, sizeof(dev_adv_ip_), draft_.device.advertise_ip);
    copy_str(game_title_buf_, sizeof(game_title_buf_), draft_.safety.game_window_title);
    if (draft_.vision.hp_bar && draft_.vision.hp_bar->is_valid()) {
        vision_box_[0] = draft_.vision.hp_bar->x;
        vision_box_[1] = draft_.vision.hp_bar->y;
        vision_box_[2] = draft_.vision.hp_bar->w;
        vision_box_[3] = draft_.vision.hp_bar->h;
    }
    vision_bright_ = (float)draft_.vision.brightness;
}

void DesktopUI::reload_bridge_diag() {
    diag_ = read_bridge_diagnostics(engine_.bridge_dir(), FileLogger::instance().path());
    bridge_draft_ = diag_.parsed;
    copy_str(bridge_profile_, sizeof(bridge_profile_), bridge_draft_.profile);
    last_diag_refresh_ = monotonic_now();
}

void DesktopUI::apply_theme(const std::string& mode, bool& dark_mode_out) {
    bool sys_dark = cached_sys_dark_;
    if (mode == "system") {
        double now = monotonic_now();
        if (now - cached_sys_dark_t_ >= 2.0) {
            cached_sys_dark_ = system_prefers_dark();
            cached_sys_dark_t_ = now;
        }
        sys_dark = cached_sys_dark_;
    }
    bool dark = (mode == "dark") || (mode == "system" && sys_dark);
    if (applied_theme_ == mode && is_dark_ == dark && std::abs(applied_dpi_ - dpi_scale_) < 0.01f) {
        dark_mode_out = is_dark_;
        return;
    }
    applied_theme_ = mode;
    is_dark_ = dark;
    applied_dpi_ = dpi_scale_;
    dark_mode_out = dark;

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(14, 12);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 8);
    st.ItemInnerSpacing = ImVec2(6, 6);
    st.ScrollbarSize = 12.0f;
    st.WindowRounding = 0.0f;
    st.ChildRounding = 8.0f;
    st.FrameRounding = 6.0f;
    st.PopupRounding = 8.0f;
    st.ScrollbarRounding = 8.0f;
    st.GrabRounding = 6.0f;
    st.TabRounding = 6.0f;
    st.ChildBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.ScaleAllSizes(dpi_scale_);

    ImVec4* c = st.Colors;
    if (dark) {
        ImGui::StyleColorsDark();
        c[ImGuiCol_WindowBg]         = ImVec4(0.082f, 0.090f, 0.102f, 1.00f); // #15171A
        c[ImGuiCol_ChildBg]          = ImVec4(0.118f, 0.129f, 0.149f, 1.00f); // #1E2126
        c[ImGuiCol_PopupBg]          = ImVec4(0.130f, 0.142f, 0.165f, 0.98f);
        c[ImGuiCol_Border]           = ImVec4(0.200f, 0.220f, 0.255f, 1.00f);
        c[ImGuiCol_Text]             = ImVec4(0.945f, 0.955f, 0.970f, 1.00f);
        c[ImGuiCol_TextDisabled]     = ImVec4(0.580f, 0.615f, 0.670f, 1.00f);
        c[ImGuiCol_FrameBg]          = ImVec4(0.155f, 0.170f, 0.195f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.200f, 0.220f, 0.255f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.230f, 0.255f, 0.295f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.175f, 0.192f, 0.222f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.230f, 0.255f, 0.295f, 1.00f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.265f, 0.295f, 0.340f, 1.00f);
        c[ImGuiCol_Header]           = ImVec4(0.180f, 0.360f, 0.560f, 0.60f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.220f, 0.440f, 0.680f, 0.80f);
        c[ImGuiCol_HeaderActive]     = ImVec4(0.250f, 0.500f, 0.780f, 1.00f);
        c[ImGuiCol_CheckMark]        = ImVec4(0.300f, 0.760f, 1.000f, 1.00f);
        c[ImGuiCol_PlotHistogram]    = ImVec4(0.300f, 0.760f, 1.000f, 1.00f);
    } else {
        ImGui::StyleColorsLight();
        c[ImGuiCol_WindowBg]         = ImVec4(0.965f, 0.965f, 0.957f, 1.00f); // #F6F6F4
        c[ImGuiCol_ChildBg]          = ImVec4(1.000f, 1.000f, 1.000f, 1.00f); // #FFFFFF
        c[ImGuiCol_PopupBg]          = ImVec4(1.000f, 1.000f, 1.000f, 0.98f);
        c[ImGuiCol_Border]           = ImVec4(0.860f, 0.865f, 0.855f, 1.00f);
        c[ImGuiCol_Text]             = ImVec4(0.105f, 0.115f, 0.130f, 1.00f);
        c[ImGuiCol_TextDisabled]     = ImVec4(0.450f, 0.470f, 0.500f, 1.00f);
        c[ImGuiCol_FrameBg]          = ImVec4(0.975f, 0.978f, 0.982f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.930f, 0.945f, 0.965f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.880f, 0.915f, 0.955f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.945f, 0.950f, 0.958f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.895f, 0.910f, 0.930f, 1.00f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.840f, 0.865f, 0.900f, 1.00f);
        c[ImGuiCol_Header]           = ImVec4(0.000f, 0.404f, 0.753f, 0.18f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.000f, 0.404f, 0.753f, 0.28f);
        c[ImGuiCol_HeaderActive]     = ImVec4(0.000f, 0.404f, 0.753f, 0.38f);
        c[ImGuiCol_CheckMark]        = ImVec4(0.000f, 0.404f, 0.753f, 1.00f);
        c[ImGuiCol_PlotHistogram]    = ImVec4(0.000f, 0.404f, 0.753f, 0.85f);
    }
}

void DesktopUI::render_top_bar(const EngineSnapshot& snap, bool& dark_mode_out) {
    ImGui::BeginChild("TopBar", ImVec2(0, dp(52)), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("HD2-DG-LAB");
    ImGui::SameLine();
    ImGui::TextDisabled("v%s", APP_VERSION);
    ImGui::SameLine(0, dp(18));

    struct Nav { Tab tab; const char* label; };
    static constexpr Nav kNavs[] = {
        {Tab::Home, "概览"}, {Tab::Device, "设备"}, {Tab::Rules, "强度"},
        {Tab::Waves, "波形"}, {Tab::Bridge, "游戏桥"}, {Tab::Sources, "事件源"},
        {Tab::Diagnostics, "诊断"}, {Tab::Settings, "设置"},
    };
    ImVec4 accent = is_dark_ ? ImVec4(0.12f, 0.44f, 0.76f, 1.0f) : ImVec4(0.00f, 0.40f, 0.75f, 1.0f);
    for (const auto& n : kNavs) {
        bool sel = (tab_ == n.tab);
        if (sel) {
            ImGui::PushStyleColor(ImGuiCol_Button, accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, accent);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        }
        if (ImGui::Button(n.label)) {
            tab_ = n.tab;
            if (tab_ == Tab::Diagnostics || tab_ == Tab::Bridge || tab_ == Tab::Settings) reload_bridge_diag();
        }
        if (sel) ImGui::PopStyleColor(3);
        ImGui::SameLine(0, dp(4));
    }

    // Right aligned controls
    float right_w = dp(340.0f);
    float avail = ImGui::GetContentRegionAvail().x;
    if (avail > right_w) ImGui::SameLine(ImGui::GetCursorPosX() + (avail - right_w));

    if (snap.armed) {
        draw_badge("已武装", ImVec4(0.75f, 0.18f, 0.14f, 1.0f), ImVec4(1, 1, 1, 1));
    } else {
        draw_badge("未武装", is_dark_ ? ImVec4(0.24f, 0.27f, 0.31f, 1.0f) : ImVec4(0.88f, 0.89f, 0.91f, 1.0f),
                   is_dark_ ? ImVec4(0.90f, 0.92f, 0.95f, 1.0f) : ImVec4(0.20f, 0.22f, 0.25f, 1.0f));
    }
    ImGui::SameLine(0, dp(8));

    const char* tlabel = (draft_.ui.theme == "dark") ? "深色" : (draft_.ui.theme == "light" ? "浅色" : "自动");
    if (ImGui::Button(tlabel)) {
        if (draft_.ui.theme == "system") draft_.ui.theme = "light";
        else if (draft_.ui.theme == "light") draft_.ui.theme = "dark";
        else draft_.ui.theme = "system";
        commit_config_section([&](AppConfig& c) { c.ui.theme = draft_.ui.theme; }, false);
        apply_theme(draft_.ui.theme, dark_mode_out);
    }
    ImGui::SameLine(0, dp(8));

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.77f, 0.17f, 0.11f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.87f, 0.22f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.65f, 0.12f, 0.08f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    if (ImGui::Button("急停 (F12)")) {
        engine_.trip("点击顶栏急停按钮");
        show_toast("已执行急停：输出已请求归零并解除武装", true);
    }
    ImGui::PopStyleColor(4);
    ImGui::SameLine(0, dp(8));

    if (ImGui::Button("关闭程序")) {
        open_quit_modal_ = true;
    }
    ImGui::EndChild();
}

void DesktopUI::render_home(const EngineSnapshot& snap) {
    float left_w = ImGui::GetContentRegionAvail().x * 0.65f;

    ImGui::BeginChild("HomeLeft", ImVec2(left_w, 0), false);
    // Output card
    ImGui::BeginChild("OutputCard", ImVec2(0, dp(182)), true);
    ImGui::Text("通道实时输出");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - dp(190));
    ImGui::TextDisabled("当前 %.1f%%  |  累计 %.1f s", snap.current_pct, snap.session_seconds);
    ImGui::Separator();

    ImGui::Columns(2, "ch_cols", false);
    {
        float fracA = (snap.device_state.limit_a > 0) ? (float)snap.output_a / (float)snap.device_state.limit_a : 0.0f;
        ImGui::Text("A 通道：%d / %d", snap.output_a, snap.device_state.limit_a);
        ImGui::ProgressBar(std::clamp(fracA, 0.0f, 1.0f), ImVec2(-1, dp(16)));
    }
    ImGui::NextColumn();
    {
        float fracB = (snap.device_state.limit_b > 0) ? (float)snap.output_b / (float)snap.device_state.limit_b : 0.0f;
        ImGui::Text("B 通道：%d / %d", snap.output_b, snap.device_state.limit_b);
        ImGui::ProgressBar(std::clamp(fracB, 0.0f, 1.0f), ImVec2(-1, dp(16)));
    }
    ImGui::Columns(1);
    ImGui::Spacing();

    ImVec4 primary = is_dark_ ? ImVec4(0.12f, 0.46f, 0.80f, 1.0f) : ImVec4(0.00f, 0.40f, 0.75f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, primary);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    if (ImGui::Button("开始检测")) {
        std::string err;
        if (engine_.start_detection(err)) show_toast("已开始检测（仍保持当前武装状态）");
        else show_toast("启动失败：" + err, true);
    }
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    if (ImGui::Button("停止检测")) {
        engine_.stop_all("用户点击停止检测");
        show_toast("已停止检测并解除武装");
    }
    ImGui::SameLine();
    if (ImGui::Button("重新武装")) {
        engine_.arm();
        show_toast("已重新武装：允许按安全上限输出");
    }
    if (snap.session_seconds > 0.0) {
        ImGui::SameLine();
        if (ImGui::SmallButton("重置计时")) {
            engine_.reset_session_time();
            show_toast("已重置会话累计输出时长");
        }
    }
    ImGui::Spacing();
    if (!snap.armed) {
        ImGui::TextDisabled("状态：%s", snap.mute_reason.empty() ? "未武装（不会输出）" : snap.mute_reason.c_str());
    } else {
        ImGui::TextColored(ImVec4(0.16f, 0.68f, 0.32f, 1.0f), "状态：已武装（受单次 %.0f%% / 绝对 %d 上限约束）",
                           snap.safety_max_pct, snap.safety_max_absolute);
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Battlefield telemetry card
    ImGui::BeginChild("TelemetryCard", ImVec2(0, dp(186)), true);
    ImGui::Text("战场遥测");
    ImGui::SameLine();
    if (!snap.life.empty()) {
        const char* ltxt = (snap.life == "dead") ? "阵亡 (dead)" : (snap.life == "downed" ? "倒地 (downed)" : "存活 (alive)");
        ImVec4 lbg = (snap.life == "dead") ? ImVec4(0.78f, 0.16f, 0.14f, 1.0f)
                   : (snap.life == "downed" ? ImVec4(0.82f, 0.48f, 0.08f, 1.0f)
                                            : ImVec4(0.14f, 0.58f, 0.28f, 1.0f));
        draw_badge(ltxt, lbg, ImVec4(1, 1, 1, 1));
    }
    if (!snap.build_tag.empty()) {
        ImGui::SameLine();
        draw_badge(snap.build_tag.c_str(),
                   is_dark_ ? ImVec4(0.16f, 0.34f, 0.56f, 1.0f) : ImVec4(0.00f, 0.40f, 0.75f, 1.0f),
                   ImVec4(1, 1, 1, 1));
    }
    ImGui::Separator();
    if (snap.hp.has_value()) {
        float hp = (float)(*snap.hp);
        char ov[32];
        std::snprintf(ov, sizeof(ov), "HP %.0f%%", hp * 100.0f);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, hp <= 0.35f ? ImVec4(0.85f, 0.22f, 0.18f, 1.0f)
                                                                  : ImVec4(0.16f, 0.68f, 0.38f, 1.0f));
        ImGui::ProgressBar(std::clamp(hp, 0.0f, 1.0f), ImVec2(-1, dp(22)), ov);
        ImGui::PopStyleColor();
    } else {
        ImGui::ProgressBar(0.0f, ImVec2(-1, dp(22)), "HP 暂无数据");
    }
    ImGui::Spacing();
    ImGui::Text("异常状态 (HD2Data)：");
    ImGui::SameLine();
    if (snap.effects.empty()) {
        ImGui::TextDisabled("无");
    } else {
        for (const auto& ef : snap.effects) {
            draw_badge(effect_label_zh(ef), ImVec4(0.82f, 0.30f, 0.12f, 1.0f), ImVec4(1, 1, 1, 1));
            ImGui::SameLine(0, 6);
        }
        ImGui::NewLine();
    }
    ImGui::Text("肢体状态：");
    ImGui::SameLine();
    if (snap.limbs.empty()) {
        ImGui::TextDisabled("等待数据");
    } else {
        for (size_t i = 0; i < snap.limbs.size(); ++i) {
            const char* nm = (i < snap.limb_names.size()) ? snap.limb_names[i].c_str() : "肢体";
            draw_badge(nm,
                       snap.limbs[i] ? ImVec4(0.82f, 0.22f, 0.18f, 1.0f)
                                     : (is_dark_ ? ImVec4(0.20f, 0.23f, 0.27f, 1.0f) : ImVec4(0.90f, 0.91f, 0.92f, 1.0f)),
                       snap.limbs[i] ? ImVec4(1, 1, 1, 1)
                                     : (is_dark_ ? ImVec4(0.82f, 0.85f, 0.88f, 1.0f) : ImVec4(0.25f, 0.27f, 0.30f, 1.0f)));
            ImGui::SameLine(0, 6);
        }
        ImGui::NewLine();
    }
    ImGui::Text("惩罚累积：%s    |    数据源：%s",
                snap.ramp_text.c_str(),
                snap.active_source.empty() ? "暂无" : snap.active_source.c_str());
    ImGui::EndChild();

    ImGui::Spacing();

    // Recent events card
    ImGui::BeginChild("RecentEventsCard", ImVec2(0, 0), true);
    ImGui::Text("最近事件（%zu）", snap.recent_events.size());
    ImGui::Separator();
    if (snap.recent_events.empty()) {
        ImGui::TextDisabled("暂无事件。连接设备并开始检测后，事件会显示在这里。");
    } else {
        for (size_t i = 0; i < std::min<size_t>(snap.recent_events.size(), 60); ++i) {
            ImGui::TextUnformatted(snap.recent_events[i].c_str());
        }
    }
    ImGui::EndChild();
    ImGui::EndChild(); // HomeLeft

    ImGui::SameLine();

    ImGui::BeginChild("HomeRight", ImVec2(0, 0), false);
    // Runtime status
    ImGui::BeginChild("StatusCard", ImVec2(0, dp(182)), true);
    ImGui::Text("运行状态");
    ImGui::Separator();
    ImGui::Text("运行模式：独立原生 C++20 引擎");
    ImGui::Text("控制核心：正常运行（无 Web 端口暴露）");
    ImGui::Text("游戏数据：%s", snap.detecting ? (snap.data_fresh ? "已收到实时数据" : "监听中，等待数据") : "未启动检测");
    ImGui::Text("DG-LAB App：%s", snap.device_state.status.c_str());
    ImGui::TextDisabled("全局热键：%s 暂停/恢复 | %s 急停",
                        draft_.safety.pause_key.c_str(), draft_.safety.emergency_key.c_str());
    ImGui::EndChild();

    ImGui::Spacing();

    // Startup checklist
    ImGui::BeginChild("ChecklistCard", ImVec2(0, dp(265)), true);
    int passed = 0;
    for (const auto& c : snap.startup_checks) if (c.ok) ++passed;
    ImGui::Text("启动检查向导（%d / %zu）", passed, snap.startup_checks.size());
    ImGui::Separator();
    for (const auto& c : snap.startup_checks) {
        ImGui::TextColored(c.ok ? ImVec4(0.16f, 0.70f, 0.34f, 1.0f) : ImVec4(0.76f, 0.56f, 0.12f, 1.0f),
                           c.ok ? "[OK]" : "[..]");
        ImGui::SameLine();
        ImGui::Text("%s", c.label.c_str());
        ImGui::Indent(dp(24));
        ImGui::TextDisabled("%s", c.detail.c_str());
        ImGui::Unindent(dp(24));
    }
    ImGui::TextWrapped("完成全部检查后，仍需由你手动点击「重新武装」。");
    ImGui::EndChild();

    ImGui::Spacing();

    // Safety notice
    ImGui::BeginChild("SafetyNoticeCard", ImVec2(0, 0), true);
    ImGui::TextColored(ImVec4(0.86f, 0.32f, 0.16f, 1.0f), "先确认安全，再开始");
    ImGui::Separator();
    ImGui::TextWrapped("首次连接请先在「设备」页切为 Mock 模拟设备自测。真实输出须从可接受的低档位测试；出现不适立即按 F12 急停，并在手机 App 停止输出或关闭主机。");
    ImGui::Spacing();
    if (ImGui::Button("前往设备连接与测试")) tab_ = Tab::Device;
    ImGui::EndChild();

    ImGui::EndChild(); // HomeRight
}

void DesktopUI::render_device(const EngineSnapshot& snap) {
    float left_w = ImGui::GetContentRegionAvail().x * 0.56f;

    ImGui::BeginChild("DevLeft", ImVec2(left_w, 0), false);
    ImGui::BeginChild("QrCard", ImVec2(0, dp(400)), true);
    ImGui::Text("连接 DG-LAB App");
    ImGui::SameLine();
    draw_badge(snap.device_state.status.c_str(),
               snap.device_state.connected ? ImVec4(0.12f, 0.55f, 0.25f, 1.0f) : ImVec4(0.35f, 0.38f, 0.42f, 1.0f),
               ImVec4(1, 1, 1, 1));
    ImGui::Separator();
    ImGui::TextWrapped("电脑与手机需处于同一局域网。二维码仅在本机生成显示，请勿截图分享。");
    ImGui::Checkbox("显示连接二维码", &show_qr_);
    if (snap.device_running && snap.device_kind == "socket") {
        if (show_qr_) {
            draw_qr_code(snap.qr_payload, dp(210.0f));
        } else {
            ImGui::TextDisabled("二维码已隐藏（隐私保护）");
        }
        ImGui::TextDisabled("WS: %s", snap.ws_url.c_str());
        if (ImGui::Button("复制连接地址")) {
            ImGui::SetClipboardText(snap.ws_url.c_str());
            show_toast("已复制 WebSocket 连接地址");
        }
    } else if (snap.device_running && snap.device_kind == "mock") {
        ImGui::TextColored(ImVec4(0.16f, 0.68f, 0.38f, 1.0f), "当前为 Mock 模拟设备，无需扫码，不连接硬件。");
    } else {
        ImGui::TextDisabled("点击下方「启动设备服务」后生成连接二维码。");
    }
    ImGui::Spacing();
    if (ImGui::Button("启动设备服务")) {
        std::string err;
        if (engine_.start_device(err)) show_toast("设备服务已启动");
        else show_toast("启动失败：" + err, true);
    }
    ImGui::SameLine();
    if (ImGui::Button("停止并断开")) {
        engine_.stop_all("用户断开设备");
        show_toast("已停止设备并解除武装");
    }
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("TestPulseCard", ImVec2(0, 0), true);
    ImGui::Text("手动测试脉冲");
    ImGui::SameLine();
    draw_badge("可能产生真实输出", ImVec4(0.75f, 0.45f, 0.08f, 1.0f), ImVec4(1, 1, 1, 1));
    ImGui::Separator();
    ImGui::TextWrapped("测试仍受武装状态与安全上限约束。先启动设备服务并手动重新武装，再发送。");
    ImGui::SetNextItemWidth(dp(160));
    ImGui::InputFloat("强度（相对上限 %）", &test_pct_, 1.0f, 5.0f, "%.1f");
    test_pct_ = std::clamp(test_pct_, 0.1f, 100.0f);
    ImGui::SetNextItemWidth(dp(160));
    ImGui::InputFloat("持续时间（ms）", &test_ms_, 100.0f, 500.0f, "%.0f");
    test_ms_ = std::clamp(test_ms_, 100.0f, 5000.0f);
    if (ImGui::Button("发送测试脉冲")) {
        std::string err;
        if (engine_.test_pulse(test_pct_, test_ms_, "pinch", err)) show_toast("已发送测试脉冲");
        else show_toast(err, true);
    }
    ImGui::EndChild();
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("DevRight", ImVec2(0, 0), true);
    ImGui::Text("设备设置");
    ImGui::Separator();
    int kind_idx = (draft_.device.kind == "mock") ? 1 : 0;
    const char* kinds[] = {"DG-LAB Socket（真实设备）", "Mock（不连接硬件）"};
    if (ImGui::Combo("设备类型", &kind_idx, kinds, 2)) {
        draft_.device.kind = (kind_idx == 1) ? "mock" : "socket";
    }
    ImGui::InputText("监听地址", dev_host_, sizeof(dev_host_));
    ImGui::InputInt("WebSocket 端口", &draft_.device.port);
    draft_.device.port = std::clamp(draft_.device.port, 1024, 65535);
    ImGui::InputText("手机可访问的电脑 IP（留空自动识别）", dev_adv_ip_, sizeof(dev_adv_ip_));
    const char* chs[] = {"both", "A", "B"};
    int ch_idx = (draft_.device.channel == "A") ? 1 : (draft_.device.channel == "B" ? 2 : 0);
    if (ImGui::Combo("默认通道", &ch_idx, chs, 3)) {
        draft_.device.channel = chs[ch_idx];
    }
    ImGui::Spacing();
    if (ImGui::Button("保存设备设置")) {
        draft_.device.host = dev_host_;
        draft_.device.advertise_ip = dev_adv_ip_;
        commit_config_section([&](AppConfig& c) { c.device = draft_.device; }, true);
        show_toast("设备设置已保存，已安全停止旧连接（需重新启动并武装）");
    }
    ImGui::Spacing();
    ImGui::TextWrapped("修改设备设置会停止当前检测与连接；保存后需手动重新连接、开始检测与武装。");
    ImGui::EndChild();
}

void DesktopUI::render_rules(const EngineSnapshot&) {
    ImGui::BeginChild("RulesScroll", ImVec2(0, 0), false);

    // Per-event rules
    float rules_card_h = status_rules_expanded_ ? dp(430) : dp(290);
    ImGui::BeginChild("EventRulesCard", ImVec2(0, rules_card_h), true);
    ImGui::Text("事件强度规则（点击「异常状态」展开毒气、着火、触电等独立配置）");
    ImGui::Separator();
    if (ImGui::BeginTable("RulesTbl", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("启用", ImGuiTableColumnFlags_WidthFixed, dp(56));
        ImGui::TableSetupColumn("事件", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("基础强度 %", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("波形", ImGuiTableColumnFlags_WidthStretch, 1.25f);
        ImGui::TableSetupColumn("时长 ms", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("通道", ImGuiTableColumnFlags_WidthStretch, 0.95f);
        ImGui::TableSetupColumn("冷却 ms", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableHeadersRow();

        static const char* kTopOrder[] = {
            "damage",
            "limb_injury",
            "status_effect",
            "downed",
            "death",
            "low_health",
        };
        static const char* kStatusSubOrder[] = {
            "status_effect.toxic_gas",
            "status_effect.fire",
            "status_effect.electric",
            "status_effect.bleed",
            "status_effect.acid",
            "status_effect.radiation",
        };
        auto presets = waves::preset_names();
        for (const auto& [k, _] : draft_.waves.entries) {
            if (!has_item(presets, k)) presets.push_back(k);
        }

        auto render_rule_row = [&](const char* rk, bool is_parent_status, bool is_sub_status) {
            auto& r = draft_.rules[rk];
            ImGui::PushID(rk);
            ImGui::TableNextRow();
            if (is_sub_status) {
                ImU32 sub_bg = is_dark_ ? IM_COL32(36, 44, 56, 110) : IM_COL32(236, 242, 250, 160);
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, sub_bg);
            }
            ImGui::TableNextColumn();
            ImGui::Checkbox("##en", &r.enabled);
            ImGui::TableNextColumn();
            if (is_parent_status) {
                ImGui::SetNextItemOpen(status_rules_expanded_, ImGuiCond_Once);
                ImGuiTreeNodeFlags tflags = ImGuiTreeNodeFlags_SpanAvailWidth |
                                            ImGuiTreeNodeFlags_FramePadding |
                                            ImGuiTreeNodeFlags_NoTreePushOnOpen;
                status_rules_expanded_ = ImGui::TreeNodeEx("##status_group", tflags, "%s (6项子状态)", rule_label_zh(rk));
            } else if (is_sub_status) {
                ImGui::Indent(dp(18.0f));
                ImGui::AlignTextToFramePadding();
                ImGui::Text("└ %s", rule_label_zh(rk));
                ImGui::Unindent(dp(18.0f));
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s", rule_label_zh(rk));
            }
            ImGui::TableNextColumn();
            float bp = (float)r.base_pct;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputFloat("##bp", &bp, 1.0f, 5.0f, "%.1f")) r.base_pct = safe_clamp((double)bp, 0.0, 100.0, r.base_pct);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##wave", r.wave.c_str())) {
                for (const auto& w : presets) {
                    if (ImGui::Selectable(w.c_str(), w == r.wave)) r.wave = w;
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            float dur = (float)r.duration_ms;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputFloat("##dur", &dur, 100.0f, 500.0f, "%.0f")) r.duration_ms = safe_clamp((double)dur, 100.0, 8000.0, r.duration_ms);
            ImGui::TableNextColumn();
            const char* chs[] = {"default", "A", "B", "both", "alternate"};
            int ci = 0;
            for (int i = 0; i < 5; ++i) if (r.channel == chs[i]) ci = i;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::Combo("##ch", &ci, chs, 5)) r.channel = chs[ci];
            ImGui::TableNextColumn();
            float cd = (float)r.cooldown_ms;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputFloat("##cd", &cd, 100.0f, 500.0f, "%.0f")) r.cooldown_ms = safe_min0((double)cd, r.cooldown_ms);
            ImGui::PopID();
        };

        for (const char* rk : kTopOrder) {
            bool is_status = (std::strcmp(rk, "status_effect") == 0);
            render_rule_row(rk, is_status, false);
            if (is_status && status_rules_expanded_) {
                for (const char* sub : kStatusSubOrder) {
                    render_rule_row(sub, false, true);
                }
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Safety limits
    ImGui::BeginChild("SafetyCard", ImVec2(0, dp(260)), true);
    ImGui::Text("安全边界与通道倍率");
    ImGui::Separator();
    ImGui::Columns(3, "saf_cols", false);
    float master = (float)draft_.safety.master_multiplier;
    if (ImGui::InputFloat("总倍率 (0~2)", &master, 0.05f, 0.1f, "%.2f")) draft_.safety.master_multiplier = safe_clamp((double)master, 0.0, 2.0, draft_.safety.master_multiplier);
    float cha = (float)draft_.safety.channel_a_multiplier;
    if (ImGui::InputFloat("A 通道倍率", &cha, 0.05f, 0.1f, "%.2f")) draft_.safety.channel_a_multiplier = safe_clamp((double)cha, 0.0, 2.0, draft_.safety.channel_a_multiplier);
    float max_sess = (float)draft_.safety.max_session_seconds;
    if (ImGui::InputFloat("会话输出上限(秒,0不限)", &max_sess, 10.0f, 60.0f, "%.0f")) draft_.safety.max_session_seconds = safe_min0((double)max_sess, draft_.safety.max_session_seconds);
    ImGui::NextColumn();
    float maxpct = (float)draft_.safety.max_pct;
    if (ImGui::InputFloat("单次上限 (%)", &maxpct, 1.0f, 5.0f, "%.1f")) draft_.safety.max_pct = safe_clamp((double)maxpct, 0.0, 100.0, draft_.safety.max_pct);
    float chb = (float)draft_.safety.channel_b_multiplier;
    if (ImGui::InputFloat("B 通道倍率", &chb, 0.05f, 0.1f, "%.2f")) draft_.safety.channel_b_multiplier = safe_clamp((double)chb, 0.0, 2.0, draft_.safety.channel_b_multiplier);
    ImGui::Checkbox("游戏失焦时静音", &draft_.safety.mute_on_focus_loss);
    ImGui::NextColumn();
    ImGui::InputInt("绝对强度上限 (0~200)", &draft_.safety.max_absolute);
    draft_.safety.max_absolute = std::clamp(draft_.safety.max_absolute, 0, 200);
    float dmg_win = (float)draft_.detect.damage_merge_window_ms;
    if (ImGui::InputFloat("伤害合并窗口 (ms)", &dmg_win, 50.0f, 100.0f, "%.0f")) draft_.detect.damage_merge_window_ms = safe_clamp((double)dmg_win, 0.0, 5000.0, draft_.detect.damage_merge_window_ms);
    ImGui::InputText("游戏窗口标题", game_title_buf_, sizeof(game_title_buf_));
    ImGui::Columns(1);
    ImGui::Spacing();
    if (ImGui::Button("保存强度与安全设置")) {
        draft_.safety.game_window_title = game_title_buf_;
        commit_config_section([&](AppConfig& c) {
            c.rules = draft_.rules;
            c.safety = draft_.safety;
            c.detect = draft_.detect;
        }, false);
        show_toast("强度与安全设置已保存并立即生效");
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Ramp settings
    ImGui::BeginChild("RampCard", ImVec2(0, dp(175)), true);
    ImGui::Text("惩罚累积（Ramp）");
    ImGui::Separator();
    ImGui::Checkbox("随事件累积额外强度", &draft_.ramp.enabled);
    ImGui::SameLine(0, dp(24));
    ImGui::Checkbox("阵亡 / 复活时清零", &draft_.ramp.reset_on_death);
    ImGui::Columns(3, "ramp_cols", false);
    float rp_ev = (float)draft_.ramp.per_event;
    if (ImGui::InputFloat("每事件增加 (%)", &rp_ev, 0.5f, 1.0f, "%.1f")) draft_.ramp.per_event = safe_min0((double)rp_ev, draft_.ramp.per_event);
    float rp_da = (float)draft_.ramp.decay_after_s;
    if (ImGui::InputFloat("回落等待 (秒)", &rp_da, 0.5f, 1.0f, "%.1f")) draft_.ramp.decay_after_s = safe_min0((double)rp_da, draft_.ramp.decay_after_s);
    ImGui::NextColumn();
    float rp_hp = (float)draft_.ramp.hp_missing_pct;
    if (ImGui::InputFloat("缺血权重 (%)", &rp_hp, 1.0f, 5.0f, "%.1f")) draft_.ramp.hp_missing_pct = safe_min0((double)rp_hp, draft_.ramp.hp_missing_pct);
    float rp_dp = (float)draft_.ramp.decay_per_s;
    if (ImGui::InputFloat("回落速度 (%/秒)", &rp_dp, 0.5f, 1.0f, "%.1f")) draft_.ramp.decay_per_s = safe_min0((double)rp_dp, draft_.ramp.decay_per_s);
    ImGui::NextColumn();
    float rp_ceil = (float)draft_.ramp.ceiling_pct;
    if (ImGui::InputFloat("累积封顶 (%)", &rp_ceil, 1.0f, 5.0f, "%.1f")) draft_.ramp.ceiling_pct = safe_min0((double)rp_ceil, draft_.ramp.ceiling_pct);
    if (ImGui::Button("保存累积设置")) {
        commit_config_section([&](AppConfig& c) { c.ramp = draft_.ramp; }, false);
        show_toast("惩罚累积设置已保存");
    }
    ImGui::Columns(1);
    ImGui::EndChild();

    ImGui::EndChild();
}

void DesktopUI::render_waves(const EngineSnapshot&) {
    float left_w = ImGui::GetContentRegionAvail().x * 0.46f;
    auto presets = waves::preset_names();

    ImGui::BeginChild("WaveLeft", ImVec2(left_w, 0), false);
    ImGui::BeginChild("WaveListCard", ImVec2(0, dp(310)), true);
    ImGui::Text("内置预设与已保存波形");
    ImGui::Separator();
    ImGui::TextDisabled("内置预设：");
    for (size_t i = 0; i < presets.size(); ++i) {
        if (ImGui::Selectable(("  [预设] " + presets[i]).c_str(), false)) {
            copy_str(wave_name_, sizeof(wave_name_), presets[i]);
            wave_preset_idx_ = (int)i;
            wave_freq_ = (float)waves::preset_default_freq(presets[i]);
            wave_peak_ = 100.0f;
            wave_units_buf_[0] = '\0';
        }
    }
    ImGui::Separator();
    ImGui::TextDisabled("自定义波形库（%zu）：", draft_.waves.entries.size());
    for (const auto& [name, entry] : draft_.waves.entries) {
        if (ImGui::Selectable(("  [自定义] " + name).c_str(), name == wave_name_)) {
            copy_str(wave_name_, sizeof(wave_name_), name);
            wave_preset_idx_ = 0;
            for (size_t i = 0; i < presets.size(); ++i) {
                if (presets[i] == entry.preset) wave_preset_idx_ = (int)i;
            }
            wave_freq_ = entry.freq.has_value() ? (float)(*entry.freq) : 0.0f;
            wave_peak_ = (float)entry.peak;
            std::string joined;
            for (size_t i = 0; i < entry.units.size(); ++i) {
                if (i > 0) joined += " ";
                joined += entry.units[i];
            }
            copy_str(wave_units_buf_, sizeof(wave_units_buf_), joined);
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("WaveIoCard", ImVec2(0, 0), true);
    ImGui::Text("导入 / 导出波形 JSON");
    ImGui::Separator();
    ImGui::InputTextMultiline("##wjson", wave_json_buf_, sizeof(wave_json_buf_), ImVec2(-1, -40));
    if (ImGui::Button("导出到文本框")) {
        copy_str(wave_json_buf_, sizeof(wave_json_buf_), waves::export_waves_json(draft_.waves));
        show_toast("已导出自定义波形库 JSON");
    }
    ImGui::SameLine();
    if (ImGui::Button("从文本框导入")) {
        std::string err;
        int n = waves::import_waves_json(draft_.waves, wave_json_buf_, err);
        if (n >= 0) {
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已导入 " + std::to_string(n) + " 条波形");
        } else {
            show_toast("导入失败：" + err, true);
        }
    }
    ImGui::EndChild();
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("WaveRight", ImVec2(0, 0), true);
    ImGui::Text("新建 / 编辑波形");
    ImGui::Separator();
    ImGui::InputText("波形名称", wave_name_, sizeof(wave_name_));
    if (ImGui::BeginCombo("内置预设", presets[wave_preset_idx_].c_str())) {
        for (size_t i = 0; i < presets.size(); ++i) {
            if (ImGui::Selectable(presets[i].c_str(), (int)i == wave_preset_idx_)) wave_preset_idx_ = (int)i;
        }
        ImGui::EndCombo();
    }
    ImGui::InputFloat("频率 Hz（0 表示沿用预设）", &wave_freq_, 5.0f, 10.0f, "%.0f");
    wave_freq_ = std::clamp(wave_freq_, 0.0f, 240.0f);
    ImGui::InputFloat("峰值 (%)", &wave_peak_, 5.0f, 10.0f, "%.0f");
    wave_peak_ = std::clamp(wave_peak_, 1.0f, 100.0f);
    ImGui::Text("自定义 16 位十六进制单元（留空则使用预设）：");
    ImGui::InputTextMultiline("##wunits", wave_units_buf_, sizeof(wave_units_buf_), ImVec2(-1, dp(80)));

    // Live waveform preview
    std::vector<std::string> preview_units = waves::parse_units_text(wave_units_buf_);
    if (preview_units.empty()) {
        std::optional<double> fopt = (wave_freq_ >= 10.0f) ? std::optional<double>(wave_freq_) : std::nullopt;
        preview_units = waves::build_preset(presets[wave_preset_idx_], 1200.0, wave_peak_, fopt);
    }
    auto samples = waves::decode_intensity_samples(preview_units, 120);
    ImGui::Spacing();
    ImGui::Text("波形预览（%zu 单元 / 25ms 子脉冲）：", preview_units.size());
    if (!samples.empty()) {
        ImGui::PlotHistogram("##wplot", samples.data(), (int)samples.size(), 0, nullptr, 0.0f, 100.0f, ImVec2(-1, dp(110)));
    }
    ImGui::Spacing();
    if (ImGui::Button("保存波形")) {
        std::string nm = wave_name_;
        if (nm.empty()) {
            show_toast("请输入波形名称", true);
        } else {
            WaveEntry e;
            e.units = waves::parse_units_text(wave_units_buf_);
            e.preset = presets[wave_preset_idx_];
            if (wave_freq_ >= 10.0f) e.freq = (double)wave_freq_;
            e.peak = (double)wave_peak_;
            draft_.waves.entries[nm] = std::move(e);
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已保存波形：" + nm);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("测试此波形")) {
        std::string nm = wave_name_[0] ? wave_name_ : presets[wave_preset_idx_];
        std::string err;
        if (engine_.test_pulse(test_pct_, test_ms_, nm, err)) show_toast("已发送波形测试：" + nm);
        else show_toast(err, true);
    }
    ImGui::SameLine();
    if (ImGui::Button("删除波形")) {
        auto it = draft_.waves.entries.find(wave_name_);
        if (it != draft_.waves.entries.end()) {
            draft_.waves.entries.erase(it);
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已删除自定义波形");
        } else {
            show_toast("未找到该自定义波形", true);
        }
    }
    ImGui::EndChild();
}

void DesktopUI::render_bridge() {
    ImGui::BeginChild("BridgeScroll", ImVec2(0, 0), false);

    // MDL3 3.0.0-dev.70 + HD2 Data Hub status & deployment card
    ImGui::BeginChild("Mdl3Card", ImVec2(0, dp(180)), true);
    ImGui::Text("MDL3 3.0.0-dev.70 + HD2 Data Hub 0.7.5");
    ImGui::SameLine();
    draw_badge(diag_.mdl3.mdl3_installed ? "已检测到 MDL3" : "未检测到 MDL3",
               diag_.mdl3.mdl3_installed ? ImVec4(0.14f, 0.58f, 0.28f, 1.0f) : ImVec4(0.75f, 0.45f, 0.08f, 1.0f),
               ImVec4(1, 1, 1, 1));
    ImGui::SameLine();
    draw_badge(diag_.mdl3.has_hd2data_source ? "HD2Data 桥已部署"
               : (diag_.mdl3.mod_deployed ? "已部署旧版桥" : "尚未部署桥 Mod"),
               diag_.mdl3.has_hd2data_source ? ImVec4(0.14f, 0.58f, 0.28f, 1.0f) : ImVec4(0.35f, 0.38f, 0.42f, 1.0f),
               ImVec4(1, 1, 1, 1));
    ImGui::Separator();
    ImGui::Text("MDL3 组件目录：%s", diag_.mdl3.mdl3_root.c_str());
    ImGui::Text("MDL3 Mods 目录：%s", diag_.mdl3.mods_dir.c_str());
    ImGui::TextDisabled("优先使用 MDL3 官方 HD2Data 只读接口（无需手填内存偏移，无需 BSL）；无 FFI 时自动走 bridge_state.json。");
    ImGui::Spacing();
    if (!diag_.mdl3.local_addon_src.empty()) {
        if (ImGui::Button("一键部署 / 更新到 MDL3 Mods 目录")) {
            std::string err;
            if (deploy_mdl3_mod(utf8_to_wide(diag_.mdl3.local_addon_src),
                                utf8_to_wide(diag_.mdl3.mods_dir), err)) {
                engine_.refresh_mdl3_env();
                reload_bridge_diag();
                show_toast("已部署 hd2coyote (含 HD2Data 源) 到 MDL3 Mods 目录，重启游戏生效");
            } else {
                show_toast("部署失败：" + err, true);
            }
        }
        ImGui::SameLine();
    }
    if (diag_.mdl3.mod_deployed) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.22f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.56f, 0.16f, 0.13f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        if (ImGui::Button("撤销部署（移除桥 Mod）")) {
            open_undeploy_modal_ = true;
        }
        ImGui::PopStyleColor(4);
        ImGui::SameLine();
    }
    if (ImGui::Button("打开 MDL3 Mods 目录")) {
        std::error_code ec;
        std::filesystem::create_directories(utf8_to_wide(diag_.mdl3.mods_dir), ec);
        ShellExecuteW(nullptr, L"open", utf8_to_wide(diag_.mdl3.mods_dir).c_str(),
                      nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::SameLine();
    if (ImGui::Button("重新检测")) reload_bridge_diag();
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("BridgePreviewCard", ImVec2(0, 0), true);
    ImGui::Text("当前桥配置预览（bridge_config.lua）");
    ImGui::SameLine();
    if (ImGui::SmallButton("前往设置修改桥配置")) {
        tab_ = Tab::Settings;
        reload_bridge_diag();
    }
    ImGui::Separator();
    ImGui::TextDisabled("路径：%s", diag_.config_path.c_str());
    ImGui::Spacing();
    std::string preview = render_bridge_config(bridge_draft_);
    ImGui::TextUnformatted(preview.c_str());
    ImGui::EndChild();

    ImGui::EndChild();
}

void DesktopUI::render_sources(const EngineSnapshot& snap) {
    ImGui::BeginChild("SourcesScroll", ImVec2(0, 0), false);

    ImGui::BeginChild("SrcListCard", ImVec2(0, dp(175)), true);
    ImGui::Text("事件源管理");
    ImGui::Separator();
    if (ImGui::BeginTable("SourcesTbl", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("事件源", ImGuiTableColumnFlags_WidthFixed, dp(190));
        ImGui::TableSetupColumn("状态", ImGuiTableColumnFlags_WidthFixed, dp(115));
        ImGui::TableSetupColumn("详情", ImGuiTableColumnFlags_WidthStretch);
        for (const auto& s : snap.sources) {
            ImGui::PushID(s.id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool en = (s.id == "mdl3")
                ? (has_item(draft_.sources.enabled, "mdl3") ||
                   has_item(draft_.sources.enabled, "game_bridge") ||
                   has_item(draft_.sources.enabled, "bridge_file"))
                : has_item(draft_.sources.enabled, s.id);
            if (ImGui::Checkbox(s.name.c_str(), &en)) {
                if (s.id == "mdl3") {
                    set_item(draft_.sources.enabled, "game_bridge", false);
                    set_item(draft_.sources.enabled, "bridge_file", false);
                }
                set_item(draft_.sources.enabled, s.id, en);
            }
            ImGui::TableNextColumn();
            bool live_waiting = !s.running && s.detail.find("已在线") != std::string::npos;
            draw_badge(s.receiving ? "接收中" : (s.running ? "监听中" : (live_waiting ? "桥在线·待检测" : "未启动检测")),
                       s.receiving ? ImVec4(0.14f, 0.58f, 0.28f, 1.0f)
                                   : (live_waiting ? ImVec4(0.76f, 0.48f, 0.08f, 1.0f) : ImVec4(0.32f, 0.35f, 0.40f, 1.0f)),
                       ImVec4(1, 1, 1, 1));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s（收包 %llu）", s.detail.c_str(), (unsigned long long)s.packets);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (ImGui::Button("保存事件源配置")) {
        commit_config_section([&](AppConfig& c) { c.sources = draft_.sources; }, true);
        show_toast("事件源配置已保存，已停止旧检测（需重新启动与武装）");
    }
    ImGui::SameLine();
    if (!snap.detecting) {
        if (ImGui::Button("开始检测")) {
            std::string err;
            if (engine_.start_detection(err)) show_toast("已开始检测（仍保持当前武装状态）");
            else show_toast("启动失败：" + err, true);
        }
    } else {
        if (ImGui::Button("停止检测")) {
            engine_.stop_all("用户停止检测");
            show_toast("已停止检测并解除武装");
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Consume completed region picker result (if any)
    {
        std::optional<Box> got;
        bool cancelled = false;
        {
            std::lock_guard<std::mutex> lk(pick_mu_);
            if (picked_box_.has_value()) {
                got = picked_box_;
                picked_box_.reset();
            }
            if (pick_cancelled_) {
                cancelled = true;
                pick_cancelled_ = false;
            }
        }
        if (got.has_value()) {
            vision_box_[0] = got->x;
            vision_box_[1] = got->y;
            vision_box_[2] = got->w;
            vision_box_[3] = got->h;
            draft_.vision.hp_bar = *got;
            draft_.vision.brightness = safe_clamp((double)vision_bright_, 0.0, 255.0, draft_.vision.brightness);
            commit_config_section([&](AppConfig& c) { c.vision = draft_.vision; }, false);
            double hp = 0.0;
            if (SourceManager::sample_hp_bar_gdi(*got, vision_bright_, hp)) {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "已框选 (%d, %d, %dx%d) | 估算血量 %.1f%%",
                              got->x, got->y, got->w, got->h, hp * 100.0);
                vision_test_msg_ = buf;
            } else {
                vision_test_msg_ = "已保存框选区域";
            }
            show_toast("已更新并保存 HUD 血条区域");
        } else if (cancelled) {
            show_toast("已取消框选区域");
        }
    }

    // Vision HUD box
    ImGui::BeginChild("VisionCard", ImVec2(0, dp(200)), true);
    ImGui::Text("HUD 视觉血条区域（框选后自动保存）");
    ImGui::Separator();

    auto start_picker = [&](int delay_sec) {
        if (picking_region_.exchange(true)) return;
        if (picker_thread_.joinable()) picker_thread_.join();
        picker_cancel_.store(false);
        if (delay_sec > 0) {
            pick_countdown_end_.store(monotonic_now() + (double)delay_sec);
        } else {
            pick_countdown_end_.store(0.0);
        }
        picker_thread_ = std::thread([this, delay_sec]() {
            if (delay_sec > 0) {
                int remaining_ms = delay_sec * 1000;
                while (remaining_ms > 0 && !picker_cancel_.load()) {
                    Sleep(50);
                    remaining_ms -= 50;
                }
            }
            pick_countdown_end_.store(0.0);
            if (picker_cancel_.load()) {
                picking_region_.store(false);
                return;
            }
            Box chosen{};
            bool ok = pick_screen_region_interactive(chosen);
            if (!picker_cancel_.load()) {
                std::lock_guard<std::mutex> lk(pick_mu_);
                if (ok) picked_box_ = chosen;
                else pick_cancelled_ = true;
            }
            picking_region_.store(false);
        });
    };

    bool busy = picking_region_.load();
    if (busy) ImGui::BeginDisabled();
    ImVec4 primary = is_dark_ ? ImVec4(0.12f, 0.46f, 0.80f, 1.0f) : ImVec4(0.00f, 0.40f, 0.75f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, primary);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    if (ImGui::Button("框选血条区域（立即）")) start_picker(0);
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    if (ImGui::Button("延迟 3 秒框选（切回游戏）")) start_picker(3);
    if (busy) ImGui::EndDisabled();

    double rem = pick_countdown_end_.load() - monotonic_now();
    if (busy && rem > 0.0) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.90f, 0.55f, 0.12f, 1.0f), "请切回游戏... %.1f 秒后冻结屏幕框选", rem);
    } else if (busy) {
        ImGui::SameLine();
        ImGui::TextDisabled("正在全屏框选（右键或 ESC 取消）...");
    }

    ImGui::Spacing();
    ImGui::SetNextItemWidth(dp(340));
    ImGui::InputInt4("区域 (x, y, w, h)", vision_box_);
    ImGui::SameLine(0, dp(18));
    ImGui::SetNextItemWidth(dp(130));
    ImGui::InputFloat("亮度阈值", &vision_bright_, 5.0f, 10.0f, "%.0f");
    if (ImGui::Button("测试采样一次")) {
        Box b{vision_box_[0], vision_box_[1], vision_box_[2], vision_box_[3]};
        double hp = 0.0;
        if (SourceManager::sample_hp_bar_gdi(b, vision_bright_, hp)) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "采样成功：估算血量 %.1f%%", hp * 100.0);
            vision_test_msg_ = buf;
        } else {
            vision_test_msg_ = "采样失败，请检查区域宽高 > 1";
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("保存视觉区域")) {
        draft_.vision.hp_bar = Box{vision_box_[0], vision_box_[1], vision_box_[2], vision_box_[3]};
        draft_.vision.brightness = safe_clamp((double)vision_bright_, 0.0, 255.0, draft_.vision.brightness);
        commit_config_section([&](AppConfig& c) { c.vision = draft_.vision; }, false);
        show_toast("已保存 HUD 视觉区域（检测运行中即时生效）");
    }
    if (!vision_test_msg_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", vision_test_msg_.c_str());
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Manual injector
    ImGui::BeginChild("InjectCard", ImVec2(0, 0), true);
    ImGui::Text("手动注入事件");
    ImGui::SameLine();
    draw_badge("调试，武装状态下会触发输出", ImVec4(0.75f, 0.45f, 0.08f, 1.0f), ImVec4(1, 1, 1, 1));
    ImGui::Separator();
    const char* kinds[] = {
        "damage (受伤)", "limb_injury (肢体损伤)", "status_effect (异常状态)",
        "downed (倒地)", "death (阵亡)", "revive (复活)",
        "low_health (低血量)", "state (状态包 HP%)"
    };
    const char* raw_kinds[] = {
        "damage", "limb_injury", "status_effect", "downed",
        "death", "revive", "low_health", "state"
    };
    ImGui::SetNextItemWidth(dp(240));
    ImGui::Combo("事件类型", &inject_kind_idx_, kinds, 8);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(dp(140));
    ImGui::InputFloat("数值 (%)", &inject_val_, 5.0f, 10.0f, "%.1f");
    inject_val_ = std::clamp(inject_val_, 0.0f, 100.0f);
    ImGui::SameLine();
    if (ImGui::Button("注入事件")) {
        std::string err;
        if (engine_.inject_event(raw_kinds[inject_kind_idx_], inject_val_, err)) show_toast("已注入事件：" + std::string(raw_kinds[inject_kind_idx_]));
        else show_toast(err, true);
    }
    ImGui::EndChild();

    ImGui::EndChild();
}

void DesktopUI::render_diagnostics(const EngineSnapshot& snap) {
    if (monotonic_now() - last_diag_refresh_ > 3.0) reload_bridge_diag();

    ImGui::BeginChild("DiagScroll", ImVec2(0, 0), true);
    if (ImGui::Button("刷新诊断")) reload_bridge_diag();
    ImGui::SameLine();
    ImGui::TextDisabled("本机目录：%s", diag_.dir.c_str());
    ImGui::Separator();

    ImGui::Text("MDL3 环境：%s  |  HD2Data 桥：%s",
                diag_.mdl3.mdl3_installed ? "已安装" : "未检测到",
                diag_.mdl3.has_hd2data_source ? "已部署" : "未部署");
    ImGui::Text("上次实际运行：%s", diag_.last_run.empty() ? "暂无" : diag_.last_run.c_str());
    ImGui::Text("Addon STATUS：%s", diag_.status_text.empty() ? "暂无" : diag_.status_text.c_str());

    if (ImGui::CollapsingHeader("MDL3 实时状态快照 (bridge_state.json)", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (diag_.bridge_state_preview.empty()) ImGui::TextDisabled("暂无 bridge_state.json");
        else ImGui::TextWrapped("%s", diag_.bridge_state_preview.c_str());
    }

    if (ImGui::CollapsingHeader("桥日志 (bridge.log)", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (diag_.log_tail.empty()) ImGui::TextDisabled("暂无日志");
        for (const auto& l : diag_.log_tail) ImGui::TextUnformatted(l.c_str());
    }
    if (ImGui::CollapsingHeader("内存侦察报告 (recon.txt)")) {
        if (diag_.recon_tail.empty()) ImGui::TextDisabled("暂无报告");
        for (const auto& l : diag_.recon_tail) ImGui::TextUnformatted(l.c_str());
    }
    if (ImGui::CollapsingHeader("桌面运行日志 (desktop.log)")) {
        if (diag_.desktop_log_tail.empty()) ImGui::TextDisabled("暂无日志");
        for (const auto& l : diag_.desktop_log_tail) ImGui::TextUnformatted(l.c_str());
    }
    if (ImGui::CollapsingHeader("系统事件（最近 60 条）", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (snap.recent_events.empty()) ImGui::TextDisabled("暂无事件");
        for (size_t i = 0; i < std::min<size_t>(snap.recent_events.size(), 60); ++i) {
            ImGui::TextUnformatted(snap.recent_events[i].c_str());
        }
    }
    ImGui::EndChild();
}

void DesktopUI::render_settings(const EngineSnapshot& snap, bool& dark_mode_out) {
    ImGui::BeginChild("SettingsScroll", ImVec2(0, 0), false);

    ImGui::BeginChild("ThemeCard", ImVec2(0, dp(105)), true);
    ImGui::Text("外观");
    ImGui::Separator();
    const char* themes[] = {"跟随系统 (system)", "浅色 (light)", "深色 (dark)"};
    const char* vals[] = {"system", "light", "dark"};
    int ti = (draft_.ui.theme == "light") ? 1 : (draft_.ui.theme == "dark" ? 2 : 0);
    ImGui::SetNextItemWidth(dp(240));
    if (ImGui::Combo("应用主题", &ti, themes, 3)) {
        draft_.ui.theme = vals[ti];
        commit_config_section([&](AppConfig& c) { c.ui.theme = draft_.ui.theme; }, false);
        apply_theme(draft_.ui.theme, dark_mode_out);
    }
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("BridgeSettingsCard", ImVec2(0, dp(335)), true);
    ImGui::Text("游戏内桥配置");
    ImGui::SameLine();
    if (ImGui::SmallButton("重新读取")) reload_bridge_diag();
    ImGui::TextColored(ImVec4(0.86f, 0.52f, 0.10f, 1.0f), "提示：桥配置写入后需重启游戏（也可在游戏内按 ESC -> MDL3 设置调整）。");
    ImGui::Separator();

    const char* modes[] = {"safe", "net", "recon", "live"};
    int mi = 0;
    for (int i = 0; i < 4; ++i) if (bridge_draft_.mode == modes[i]) mi = i;
    ImGui::SetNextItemWidth(dp(260));
    if (ImGui::Combo("运行档位 (mode)", &mi, modes, 4)) bridge_draft_.mode = modes[mi];

    const char* srcs[] = {"auto (优先 HD2Data)", "hd2data (仅 MDL3 Data Hub)", "direct (旧版偏移兜底)"};
    const char* src_vals[] = {"auto", "hd2data", "direct"};
    int si = 0;
    for (int i = 0; i < 3; ++i) if (bridge_draft_.source == src_vals[i]) si = i;
    ImGui::SetNextItemWidth(dp(260));
    if (ImGui::Combo("游戏数据源 (source)", &si, srcs, 3)) bridge_draft_.source = src_vals[si];

    const char* trs[] = {"auto (无 FFI 自动走文件)", "file (bridge_state.json)", "udp (127.0.0.1)"};
    const char* tr_vals[] = {"auto", "file", "udp"};
    int tr_i = 0;
    for (int i = 0; i < 3; ++i) if (bridge_draft_.transport == tr_vals[i]) tr_i = i;
    ImGui::SetNextItemWidth(dp(260));
    if (ImGui::Combo("传输方式 (transport)", &tr_i, trs, 3)) bridge_draft_.transport = tr_vals[tr_i];

    ImGui::SetNextItemWidth(dp(260));
    ImGui::InputText("兜底方案 (profile)", bridge_profile_, sizeof(bridge_profile_));
    ImGui::SetNextItemWidth(dp(260));
    ImGui::InputInt("UDP 端口", &bridge_draft_.port);
    bridge_draft_.port = std::clamp(bridge_draft_.port, 1024, 65535);
    float iv = (float)bridge_draft_.interval;
    ImGui::SetNextItemWidth(dp(260));
    if (ImGui::InputFloat("上报间隔（秒）", &iv, 0.02f, 0.1f, "%.2f")) bridge_draft_.interval = safe_clamp((double)iv, 0.02, 5.0, bridge_draft_.interval);

    ImGui::Spacing();
    if (ImGui::Button("写入桥配置（自动备份 .bak）")) {
        bridge_draft_.profile = bridge_profile_;
        std::string err;
        if (write_bridge_config(engine_.bridge_dir(), bridge_draft_, err)) {
            reload_bridge_diag();
            show_toast("已写入 bridge_config.lua，重启游戏后生效");
        } else {
            show_toast("写入失败：" + err, true);
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("路径：%s", diag_.config_path.c_str());
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("UpdateCard", ImVec2(0, dp(155)), true);
    ImGui::Text("版本与更新");
    ImGui::Separator();
    ImGui::Text("当前版本：v%s    |    仓库：%s", APP_VERSION, draft_.update.repo.c_str());
    if (snap.checking_update) {
        ImGui::TextDisabled("正在联网检查 GitHub Releases...");
    } else if (snap.update_result.checked) {
        ImGui::Text("%s", snap.update_result.message.c_str());
    } else {
        ImGui::TextDisabled("仅在点击时联网检查，绝不自动下载安装。");
    }
    if (ImGui::Button("检查更新")) engine_.trigger_update_check();
    if (!snap.update_result.release_url.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("打开发布页")) {
            const auto& u = snap.update_result.release_url;
            if (u.rfind("https://github.com/", 0) == 0 || u.rfind("https://", 0) == 0) {
                ShellExecuteW(nullptr, L"open", utf8_to_wide(u).c_str(),
                              nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                show_toast("拒绝打开非 HTTPS 链接", true);
            }
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::BeginChild("AboutCard", ImVec2(0, dp(180)), true);
    ImGui::Text("关于 HD2-DG-LAB（原生 C++20 独立版）");
    ImGui::Separator();
    ImGui::Text("配置文件：%s", wide_to_utf8(engine_.config_path().wstring()).c_str());
    ImGui::Text("数据目录：%s", wide_to_utf8(engine_.data_dir().wstring()).c_str());
    ImGui::Text("桥接目录：%s", wide_to_utf8(engine_.bridge_dir().wstring()).c_str());
    ImGui::Spacing();
    ImGui::TextWrapped("纯 C++20 + Win32 + DirectX 11 + Dear ImGui 实现，深度适配 MDL3 3.0.0-dev.70 与 HD2 Data Hub 0.7.5（只读 HD2Data 接口、部位毁伤与 30Hz 状态采样 + bridge_state.json / UDP 双传输），内置 RFC 6455 WebSocket 服务端、二维码矢量生成与安全引擎，无需 Python、Rust、BSL 或 WebView2。");
    ImGui::EndChild();

    ImGui::EndChild();
}

bool DesktopUI::render(bool& dark_mode_out) {
    apply_theme(draft_.ui.theme, dark_mode_out);
    auto snap = engine_.snapshot();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##MainHost", nullptr, flags);

    render_top_bar(snap, dark_mode_out);
    ImGui::Spacing();

    float toast_h = (monotonic_now() < toast_until_) ? dp(34.0f) : 0.0f;
    ImGui::BeginChild("PageBody", ImVec2(0, -toast_h), false);
    switch (tab_) {
        case Tab::Home: render_home(snap); break;
        case Tab::Device: render_device(snap); break;
        case Tab::Rules: render_rules(snap); break;
        case Tab::Waves: render_waves(snap); break;
        case Tab::Bridge: render_bridge(); break;
        case Tab::Sources: render_sources(snap); break;
        case Tab::Diagnostics: render_diagnostics(snap); break;
        case Tab::Settings: render_settings(snap, dark_mode_out); break;
    }
    ImGui::EndChild();

    if (toast_h > 0.0f) {
        ImGui::Separator();
        ImGui::TextColored(toast_err_ ? ImVec4(0.90f, 0.25f, 0.20f, 1.0f) : ImVec4(0.16f, 0.68f, 0.36f, 1.0f),
                           "%s", toast_msg_.c_str());
    }

    if (open_undeploy_modal_) {
        ImGui::OpenPopup("确认撤销部署");
        open_undeploy_modal_ = false;
    }
    if (ImGui::BeginPopupModal("确认撤销部署", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("将移除 MDL3 Mods 中的 hd2coyote 目录：\n%s\\hd2coyote\n\n不会删除你的 bridge_config.lua 配置，重启游戏后生效。确认撤销部署吗？",
                    diag_.mdl3.mods_dir.c_str());
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.18f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        if (ImGui::Button("确认移除", ImVec2(dp(110), 0))) {
            std::string err;
            if (undeploy_mdl3_mod(utf8_to_wide(diag_.mdl3.mods_dir), err)) {
                engine_.refresh_mdl3_env();
                reload_bridge_diag();
                show_toast("已撤销部署（移除了 hd2coyote 桥 Mod），重启游戏后生效");
            } else {
                show_toast(err, true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(dp(90), 0))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (open_quit_modal_) {
        ImGui::OpenPopup("确认关闭程序");
        open_quit_modal_ = false;
    }
    if (ImGui::BeginPopupModal("确认关闭程序", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("关闭程序前会先请求归零输出、解除武装并断开设备连接。\n确认退出吗？");
        ImGui::Spacing();
        if (ImGui::Button("确认关闭", ImVec2(dp(110), 0))) {
            request_quit_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(dp(90), 0))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::End();
    return !request_quit_;
}

} // namespace hd2
