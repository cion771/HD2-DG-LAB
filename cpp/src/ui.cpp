// Desktop UI (Dear ImGui).
//
// Design rules (keep these when editing):
//   * No page titles, taglines, hint lines or secondary labels. If a control needs explanation,
//     change the layout (units go into the value format, choices become segmented controls).
//   * One pattern per concept:
//       - page toolbar      : segmented subtabs on the left, page actions right-aligned (toolbar_right)
//       - settings form     : row(label) + right-aligned control, rows separated by row_sep()
//       - read-only facts   : draw_kv_row()
//       - booleans          : row_switch()
//   * Every engine call path is unchanged; this file only decides layout.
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

// ------------------------------------------------------------------ palette
struct Palette {
    ImVec4 bg;
    ImVec4 surface;
    ImVec4 surface_hover;
    ImVec4 border;
    ImVec4 border_strong;
    ImVec4 ink;
    ImVec4 ink2;
    ImVec4 muted;
    ImVec4 primary;
    ImVec4 primary_ink;
    ImVec4 chan_a;
    ImVec4 chan_b;
    ImVec4 ok;
    ImVec4 warn;
    ImVec4 danger;
    ImVec4 danger_soft;
};

Palette palette_for(bool dark) {
    if (dark) {
        return {
            ImVec4(0.031f, 0.035f, 0.039f, 1.00f), // bg #08090a
            ImVec4(0.059f, 0.063f, 0.071f, 1.00f), // surface #0f1012
            ImVec4(0.086f, 0.094f, 0.110f, 1.00f), // surface-hover #16181c
            ImVec4(1.000f, 1.000f, 1.000f, 0.08f), // border
            ImVec4(1.000f, 1.000f, 1.000f, 0.15f), // border-strong
            ImVec4(0.957f, 0.957f, 0.961f, 1.00f), // ink #f4f4f5
            ImVec4(0.631f, 0.631f, 0.667f, 1.00f), // ink-2 #a1a1aa
            ImVec4(0.388f, 0.388f, 0.431f, 1.00f), // muted #63636e
            ImVec4(0.957f, 0.957f, 0.961f, 1.00f), // primary
            ImVec4(0.035f, 0.035f, 0.043f, 1.00f), // primary-ink
            ImVec4(0.220f, 0.741f, 0.973f, 1.00f), // chan-a #38bdf8
            ImVec4(0.918f, 0.702f, 0.031f, 1.00f), // chan-b #eab308
            ImVec4(0.133f, 0.773f, 0.369f, 1.00f), // ok
            ImVec4(0.961f, 0.620f, 0.043f, 1.00f), // warn
            ImVec4(0.898f, 0.282f, 0.302f, 1.00f), // danger
            ImVec4(0.898f, 0.282f, 0.302f, 0.16f), // danger-soft
        };
    }
    return {
        ImVec4(0.976f, 0.976f, 0.973f, 1.00f),
        ImVec4(1.000f, 1.000f, 1.000f, 1.00f),
        ImVec4(0.953f, 0.953f, 0.945f, 1.00f),
        ImVec4(0.000f, 0.000f, 0.000f, 0.08f),
        ImVec4(0.000f, 0.000f, 0.000f, 0.16f),
        ImVec4(0.067f, 0.067f, 0.067f, 1.00f),
        ImVec4(0.322f, 0.322f, 0.357f, 1.00f),
        ImVec4(0.557f, 0.557f, 0.576f, 1.00f),
        ImVec4(0.067f, 0.067f, 0.067f, 1.00f),
        ImVec4(1.000f, 1.000f, 1.000f, 1.00f),
        ImVec4(0.008f, 0.518f, 0.780f, 1.00f),
        ImVec4(0.792f, 0.541f, 0.016f, 1.00f),
        ImVec4(0.086f, 0.639f, 0.290f, 1.00f),
        ImVec4(0.851f, 0.467f, 0.024f, 1.00f),
        ImVec4(0.863f, 0.149f, 0.149f, 1.00f),
        ImVec4(0.863f, 0.149f, 0.149f, 0.10f),
    };
}

// ------------------------------------------------------------------ layout constants (dp)
constexpr float kTopBarH = 48.0f;
constexpr float kSideW = 168.0f;
constexpr float kBtnH = 30.0f;
constexpr float kCtlW = 200.0f;   // default width of a right-aligned form control
constexpr float kFormMaxW = 640.0f;

// ------------------------------------------------------------------ small utils
ImU32 u32(const ImVec4& c) { return ImGui::ColorConvertFloat4ToU32(c); }

void copy_str(char* dst, size_t n, const std::string& src) {
    if (n == 0) return;
    std::strncpy(dst, src.c_str(), n - 1);
    dst[n - 1] = '\0';
}

double safe_clamp(double v, double lo, double hi, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

bool has_item(const std::vector<std::string>& v, const std::string& k) {
    return std::find(v.begin(), v.end(), k) != v.end();
}

void set_item(std::vector<std::string>& v, const std::string& k, bool on) {
    auto it = std::find(v.begin(), v.end(), k);
    if (on && it == v.end()) v.push_back(k);
    else if (!on && it != v.end()) v.erase(it);
}

// Status effects: one table drives labels, colors and per-status rule keys.
struct StatusDef { const char* key; const char* label; ImVec4 color; };
const StatusDef kStatusDefs[] = {
    {"bleed",     "流血", ImVec4(0.898f, 0.282f, 0.302f, 1.0f)},
    {"fire",      "着火", ImVec4(0.976f, 0.451f, 0.086f, 1.0f)},
    {"acid",      "腐蚀", ImVec4(0.518f, 0.800f, 0.086f, 1.0f)},
    {"toxic_gas", "毒气", ImVec4(0.133f, 0.773f, 0.369f, 1.0f)},
    {"electric",  "触电", ImVec4(0.220f, 0.741f, 0.973f, 1.0f)},
    {"radiation", "辐射", ImVec4(0.918f, 0.702f, 0.031f, 1.0f)},
};

const char* effect_label_zh(const std::string& e) {
    for (const auto& d : kStatusDefs) if (e == d.key) return d.label;
    if (e == "thornbush") return "荆棘";
    if (e == "barbwire") return "铁丝网";
    return e.c_str();
}

ImVec4 effect_color(const std::string& e, const Palette& pal) {
    for (const auto& d : kStatusDefs) if (e == d.key) return d.color;
    return pal.warn;
}

// ------------------------------------------------------------------ buttons
float button_width(const char* label) {
    const char* end = std::strstr(label, "##");
    return ImGui::CalcTextSize(label, end).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

bool styled_button(const char* label, const ImVec4& bg, const ImVec4& hov, const ImVec4& act,
                   const ImVec4& border, const ImVec4& text, float h) {
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, act);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    bool clicked = ImGui::Button(label, ImVec2(0, h));
    ImGui::PopStyleColor(5);
    return clicked;
}

bool primary_button(const char* label, const Palette& pal, float h) {
    ImVec4 hov = pal.primary; hov.w = 0.88f;
    ImVec4 act = pal.primary; act.w = 0.78f;
    return styled_button(label, pal.primary, hov, act, pal.primary, pal.primary_ink, h);
}

bool secondary_button(const char* label, const Palette& pal, float h) {
    return styled_button(label, ImVec4(0, 0, 0, 0), pal.surface_hover, pal.surface_hover,
                         pal.border_strong, pal.ink, h);
}

bool ghost_button(const char* label, const Palette& pal, float h, const ImVec4* text = nullptr) {
    ImVec4 z(0, 0, 0, 0);
    return styled_button(label, z, pal.surface_hover, pal.surface_hover, z, text ? *text : pal.ink2, h);
}

bool danger_button(const char* label, const Palette& pal, float h) {
    ImVec4 hov = pal.danger; hov.w = 0.88f;
    return styled_button(label, pal.danger, hov, pal.danger, pal.danger, ImVec4(1, 1, 1, 1), h);
}

// ------------------------------------------------------------------ layout primitives
// Right-align the next item(s) of total width `w` on the current line.
void same_line_right(float w) {
    ImGui::SameLine();
    float a = ImGui::GetContentRegionAvail().x;
    if (a > w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + a - w);
}

// Settings row: label on the left, next control right-aligned with width ctl_w.
void row(const char* label, float ctl_w, const Palette& pal, bool dim = false) {
    float x0 = ImGui::GetCursorPosX();
    float avail = ImGui::GetContentRegionAvail().x;
    float lw = ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(dim ? pal.muted : pal.ink2, "%s", label);
    ImGui::SameLine(x0 + std::max(lw, avail - ctl_w));
    ImGui::SetNextItemWidth(std::max(10.0f, std::min(ctl_w, avail - lw)));
}

void draw_hairline(const Palette& pal) {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(p0, ImVec2(p0.x + w, p0.y), u32(pal.border), 1.0f);
    ImGui::Dummy(ImVec2(w, 1.0f));
}

void row_sep(const Palette& pal) { draw_hairline(pal); }

void gap(float h) { ImGui::Dummy(ImVec2(0, h)); }

// Pill toggle switch.
bool draw_switch(const char* id, bool* v, const Palette& pal, float scale, bool disabled = false) {
    float w = 32.0f * scale;
    float h = 18.0f * scale;
    float r = h * 0.5f;

    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool changed = false;
    if (disabled) ImGui::BeginDisabled();
    if (ImGui::InvisibleButton(id, ImVec2(w, h))) {
        *v = !(*v);
        changed = true;
    }
    if (disabled) ImGui::EndDisabled();

    ImVec4 track_col = (*v) ? pal.primary : pal.border_strong;
    ImVec4 knob_col = (*v) ? pal.primary_ink : pal.bg;
    if (disabled) {
        track_col.w *= 0.45f;
        knob_col.w *= 0.7f;
    }
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), u32(track_col), r);
    float pad = 2.5f * scale;
    float cx = (*v) ? (p.x + w - r) : (p.x + r);
    dl->AddCircleFilled(ImVec2(cx, p.y + r), r - pad, u32(knob_col), 16);
    return changed;
}

// Settings row whose control is a switch.
bool row_switch(const char* label, const char* id, bool* v, const Palette& pal, float scale,
                bool disabled = false) {
    float sw = 32.0f * scale;
    float x0 = ImGui::GetCursorPosX();
    float avail = ImGui::GetContentRegionAvail().x;
    float lw = ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(disabled ? pal.muted : pal.ink2, "%s", label);
    ImGui::SameLine(x0 + std::max(lw, avail - sw));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - 18.0f * scale) * 0.5f);
    return draw_switch(id, v, pal, scale, disabled);
}

// Drag editor for a double field; units live in `fmt`, value is NaN-safe and clamped.
bool drag_d(const char* id, double& v, float speed, double lo, double hi, const char* fmt) {
    float f = (float)v;
    if (ImGui::DragFloat(id, &f, speed, (float)lo, (float)hi, fmt, ImGuiSliderFlags_AlwaysClamp)) {
        v = safe_clamp((double)f, lo, hi, v);
        return true;
    }
    return false;
}

// Pill status chip with colored dot.
void draw_status_chip(const char* text, const ImVec4& dot_col, const ImVec4& border_col,
                      const ImVec4& bg_col, const ImVec4& text_col, float scale) {
    ImVec2 tsz = ImGui::CalcTextSize(text);
    float px = 10.0f * scale;
    float dot_r = 3.2f * scale;
    float g = 7.0f * scale;
    float h = kBtnH * scale;
    float w = px * 2.0f + dot_r * 2.0f + g + tsz.x;

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + w, p0.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (bg_col.w > 0.001f) dl->AddRectFilled(p0, p1, u32(bg_col), h * 0.5f);
    dl->AddRect(p0, p1, u32(border_col), h * 0.5f, 0, 1.0f);
    dl->AddCircleFilled(ImVec2(p0.x + px + dot_r, p0.y + h * 0.5f), dot_r, u32(dot_col), 12);
    dl->AddText(ImVec2(p0.x + px + dot_r * 2.0f + g, p0.y + (h - tsz.y) * 0.5f), u32(text_col), text);
    ImGui::Dummy(ImVec2(w, h));
}

float status_chip_width(const char* text, float scale) {
    return ImGui::CalcTextSize(text).x + (10.0f * 2.0f + 3.2f * 2.0f + 7.0f) * scale;
}

// Slim meter bar.
void draw_slim_bar(float frac, float height_px, const ImVec4& fill_col, const ImVec4& track_col) {
    frac = std::clamp(frac, 0.0f, 1.0f);
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + w, p0.y + height_px);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, u32(track_col), height_px * 0.5f);
    if (frac > 0.001f) {
        dl->AddRectFilled(p0, ImVec2(p0.x + std::max(height_px, w * frac), p1.y),
                          u32(fill_col), height_px * 0.5f);
    }
    ImGui::Dummy(ImVec2(w, height_px));
}

// Read-only fact row: optional dot, key left, value right, hairline below.
void draw_kv_row(const char* key, const std::string& value, const Palette& pal, float scale,
                 const ImVec4* val_col = nullptr, const ImVec4* dot_col = nullptr, bool last = false) {
    float w = ImGui::GetContentRegionAvail().x;
    float row_h = 32.0f * scale;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float x = p0.x;
    if (dot_col) {
        float dr = 3.2f * scale;
        dl->AddCircleFilled(ImVec2(x + dr, p0.y + row_h * 0.5f), dr, u32(*dot_col), 12);
        x += dr * 2.0f + 8.0f * scale;
    }
    ImVec2 ksz = ImGui::CalcTextSize(key);
    dl->AddText(ImVec2(x, p0.y + (row_h - ksz.y) * 0.5f), u32(pal.ink2), key);

    ImVec2 vsz = ImGui::CalcTextSize(value.c_str());
    float vx = std::max(x + ksz.x + 12.0f * scale, p0.x + w - vsz.x);
    dl->PushClipRect(ImVec2(vx, p0.y), ImVec2(p0.x + w, p0.y + row_h), true);
    dl->AddText(ImVec2(vx, p0.y + (row_h - vsz.y) * 0.5f), u32(val_col ? *val_col : pal.ink), value.c_str());
    dl->PopClipRect();

    if (!last) {
        dl->AddLine(ImVec2(p0.x, p0.y + row_h), ImVec2(p0.x + w, p0.y + row_h), u32(pal.border), 1.0f);
    }
    ImGui::Dummy(ImVec2(w, row_h + (last ? 0.0f : 1.0f)));
    if (vx > p0.x + w - vsz.x && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", value.c_str());
}

// Segmented control (used for subtabs and small enum choices).
float segmented_width(const char* const* labels, int count, float scale) {
    float total = 3.0f * scale * 2.0f;
    for (int i = 0; i < count; ++i) {
        total += ImGui::CalcTextSize(labels[i]).x + 22.0f * scale;
        if (i + 1 < count) total += 2.0f * scale;
    }
    return total;
}

bool draw_segmented(const char* id, const char* const* labels, int count, int& current,
                    const Palette& pal, float scale) {
    ImGui::PushID(id);
    ImGui::BeginGroup();
    float pad = 3.0f * scale;
    float btn_h = 24.0f * scale;
    float total_w = segmented_width(labels, count, scale);
    float total_h = btn_h + pad * 2.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + total_w, p0.y + total_h), u32(pal.surface), 8.0f * scale);
    dl->AddRect(p0, ImVec2(p0.x + total_w, p0.y + total_h), u32(pal.border), 8.0f * scale, 0, 1.0f);

    bool changed = false;
    float cx = p0.x + pad;
    for (int i = 0; i < count; ++i) {
        bool active = (current == i);
        float bw = ImGui::CalcTextSize(labels[i]).x + 22.0f * scale;
        ImGui::SetCursorScreenPos(ImVec2(cx, p0.y + pad));
        ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.surface_hover : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.surface_hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.surface_hover);
        ImGui::PushStyleColor(ImGuiCol_Border, active ? pal.border : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, active ? pal.ink : pal.ink2);
        if (ImGui::Button(labels[i], ImVec2(bw, btn_h)) && current != i) {
            current = i;
            changed = true;
        }
        ImGui::PopStyleColor(5);
        cx += bw + 2.0f * scale;
    }
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(total_w, total_h));
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

// Settings row whose control is a segmented choice.
bool row_segmented(const char* label, const char* id, const char* const* labels, int count, int& current,
                   const Palette& pal, float scale) {
    float sw = segmented_width(labels, count, scale);
    row(label, sw, pal);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - 30.0f * scale) * 0.5f);
    return draw_segmented(id, labels, count, current, pal, scale);
}

// Dual-channel oscilloscope.
void draw_scope_canvas(float height_px, int out_a, int limit_a, int out_b, int limit_b,
                       float phase, const Palette& pal) {
    float w = ImGui::GetContentRegionAvail().x;
    if (w < 10.0f) return;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + w, p0.y + height_px);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    auto draw_wave = [&](float amp, const ImVec4& col, float off, bool active) {
        constexpr int kSteps = 96;
        ImVec2 prev{};
        float mid_y = p0.y + height_px * 0.5f;
        float thick = active ? 1.8f : 1.0f;
        ImU32 c = u32(col);
        for (int i = 0; i <= kSteps; ++i) {
            float u = (float)i / (float)kSteps;
            float t = u * 12.0f + phase + off;
            float y = mid_y + std::sin(t) * amp * (0.65f + 0.35f * std::cos(t * 0.45f));
            ImVec2 pt(p0.x + u * w, std::clamp(y, p0.y + 2.0f, p1.y - 2.0f));
            if (i > 0) dl->AddLine(prev, pt, c, thick);
            prev = pt;
        }
    };

    float frac_a = (limit_a > 0) ? (float)out_a / (float)limit_a : 0.0f;
    float frac_b = (limit_b > 0) ? (float)out_b / (float)limit_b : 0.0f;
    bool active = (out_a > 0 || out_b > 0);
    draw_wave(std::max(1.8f, frac_a * height_px * 0.38f), pal.chan_a, 0.0f, active);
    draw_wave(std::max(1.8f, frac_b * height_px * 0.34f), pal.chan_b, 1.4f, active);
    ImGui::Dummy(ImVec2(w, height_px));
}

// Body silhouette with 6 limb slots (0 head, 1 chest, 2 L arm, 3 R arm, 4 L leg, 5 R leg).
void draw_body_diagram(const std::vector<bool>& limbs, const std::vector<std::string>& names,
                       const Palette& pal, float scale) {
    float bw = 92.0f * scale;
    float bh = 138.0f * scale;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float sx = bw / 100.0f;
    float sy = bh / 155.0f;

    auto injured = [&](int idx) -> bool {
        return idx >= 0 && (size_t)idx < limbs.size() && limbs[(size_t)idx];
    };
    auto part_fill = [&](int idx) -> ImU32 { return u32(injured(idx) ? pal.danger_soft : pal.surface_hover); };
    auto part_stroke = [&](int idx) -> ImU32 { return u32(injured(idx) ? pal.danger : pal.border_strong); };
    auto part_thick = [&](int idx) -> float { return injured(idx) ? 1.8f : 1.3f; };
    auto rect_part = [&](int idx, float x, float y, float w, float h, float r) {
        ImVec2 a(p0.x + x * sx, p0.y + y * sy);
        ImVec2 b(p0.x + (x + w) * sx, p0.y + (y + h) * sy);
        dl->AddRectFilled(a, b, part_fill(idx), r * sx);
        dl->AddRect(a, b, part_stroke(idx), r * sx, 0, part_thick(idx));
    };

    ImVec2 hc(p0.x + 50.0f * sx, p0.y + 20.0f * sy);
    dl->AddCircleFilled(hc, 13.0f * sx, part_fill(0), 24);
    dl->AddCircle(hc, 13.0f * sx, part_stroke(0), 24, part_thick(0));
    rect_part(1, 33, 37, 34, 44, 7);
    rect_part(2, 15, 39, 14, 44, 6);
    rect_part(3, 71, 39, 14, 44, 6);
    rect_part(4, 33, 86, 15, 58, 6);
    rect_part(5, 52, 86, 15, 58, 6);

    ImGui::Dummy(ImVec2(bw, bh));
    if (ImGui::IsItemHovered()) {
        std::string tip;
        for (size_t i = 0; i < limbs.size(); ++i) {
            if (!limbs[i]) continue;
            if (!tip.empty()) tip += "、";
            tip += (i < names.size() ? names[i] : ("#" + std::to_string(i)));
        }
        ImGui::SetTooltip("%s", tip.empty() ? "完好" : tip.c_str());
    }
}

// Wave preview.
void draw_wave_preview_canvas(const std::vector<float>& samples, float height_px, const Palette& pal) {
    float w = ImGui::GetContentRegionAvail().x;
    if (w < 10.0f) return;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + w, p0.y + height_px);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, u32(pal.surface), 8.0f);
    dl->AddRect(p0, p1, u32(pal.border), 8.0f, 0, 1.0f);

    if (!samples.empty()) {
        float mid_y = p0.y + height_px * 0.5f;
        float max_amp = height_px * 0.38f;
        ImU32 line_col = u32(pal.ink);
        ImVec2 prev{};
        int n = (int)samples.size();
        int pts = std::max(64, n * 3);
        for (int i = 0; i <= pts; ++i) {
            float u = (float)i / (float)pts;
            int idx = std::clamp((int)(u * (float)(n - 1)), 0, n - 1);
            float env = samples[(size_t)idx] / 100.0f;
            float y = mid_y - std::sin(u * 26.0f * 3.1415926f) * env * max_amp;
            ImVec2 pt(p0.x + u * w, std::clamp(y, p0.y + 2.0f, p1.y - 2.0f));
            if (i > 0) dl->AddLine(prev, pt, line_col, 1.5f);
            prev = pt;
        }
    }
    ImGui::Dummy(ImVec2(w, height_px));
}

// Empty square in place of the QR code, with an optional centered word.
void draw_qr_placeholder(float size_px, const Palette& pal, const char* word) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + size_px, p0.y + size_px);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, u32(pal.surface), 8.0f);
    dl->AddRect(p0, p1, u32(pal.border), 8.0f, 0, 1.0f);
    if (word && *word) {
        ImVec2 ts = ImGui::CalcTextSize(word);
        dl->AddText(ImVec2(p0.x + (size_px - ts.x) * 0.5f, p0.y + (size_px - ts.y) * 0.5f), u32(pal.muted), word);
    }
    ImGui::Dummy(ImVec2(size_px, size_px));
}

void draw_qr_code(const std::string& payload, float size_px, const Palette& pal) {
    if (payload.empty()) {
        draw_qr_placeholder(size_px, pal, nullptr);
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
        draw_qr_placeholder(size_px, pal, "二维码生成失败");
        return;
    }

    int n = cached_n;
    int border = 3;
    float cell = size_px / (float)(n + border * 2);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + size_px, p0.y + size_px), IM_COL32(255, 255, 255, 255), 8.0f);
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            if (cached_mods[(size_t)y * (size_t)n + (size_t)x]) {
                ImVec2 a(p0.x + (x + border) * cell, p0.y + (y + border) * cell);
                dl->AddRectFilled(a, ImVec2(a.x + cell + 0.5f, a.y + cell + 0.5f), IM_COL32(17, 17, 17, 255));
            }
        }
    }
    ImGui::Dummy(ImVec2(size_px, size_px));
}

// Bordered, scrollable text box (logs / JSON previews).
template <typename Fn>
void text_box(const char* id, float h, const Palette& pal, float scale, Fn&& body) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.surface);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 10.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f * scale);
    ImGui::BeginChild(id, ImVec2(0, h), ImGuiChildFlags_Borders);
    body();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

} // namespace

// ================================================================== lifecycle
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
    toast_until_ = monotonic_now() + (is_error ? 4.5 : 3.0);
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

    Palette pal = palette_for(dark);
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 8);
    st.ItemInnerSpacing = ImVec2(6, 6);
    st.ScrollbarSize = 8.0f;
    st.WindowRounding = 0.0f;
    st.ChildRounding = 8.0f;
    st.FrameRounding = 6.0f;
    st.PopupRounding = 8.0f;
    st.ScrollbarRounding = 8.0f;
    st.GrabRounding = 6.0f;
    st.GrabMinSize = 8.0f;
    st.TabRounding = 6.0f;
    st.ChildBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.PopupBorderSize = 1.0f;
    st.WindowBorderSize = 1.0f;
    st.ScaleAllSizes(dpi_scale_);

    if (dark) ImGui::StyleColorsDark();
    else ImGui::StyleColorsLight();

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = pal.bg;
    c[ImGuiCol_ChildBg]          = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg]          = pal.surface;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, dark ? 0.55f : 0.25f);
    c[ImGuiCol_Border]           = pal.border;
    c[ImGuiCol_BorderShadow]     = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Text]             = pal.ink;
    c[ImGuiCol_TextDisabled]     = pal.muted;
    c[ImGuiCol_FrameBg]          = pal.bg;
    c[ImGuiCol_FrameBgHovered]   = pal.surface_hover;
    c[ImGuiCol_FrameBgActive]    = pal.surface_hover;
    c[ImGuiCol_TitleBg]          = pal.surface;
    c[ImGuiCol_TitleBgActive]    = pal.surface;
    c[ImGuiCol_Button]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ButtonHovered]    = pal.surface_hover;
    c[ImGuiCol_ButtonActive]     = pal.surface_hover;
    c[ImGuiCol_Header]           = pal.surface_hover;
    c[ImGuiCol_HeaderHovered]    = pal.surface_hover;
    c[ImGuiCol_HeaderActive]     = pal.surface_hover;
    c[ImGuiCol_SliderGrab]       = pal.ink;
    c[ImGuiCol_SliderGrabActive] = pal.ink;
    c[ImGuiCol_CheckMark]        = pal.ink;
    c[ImGuiCol_Separator]        = pal.border;
    c[ImGuiCol_ScrollbarBg]      = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab]    = pal.border_strong;
    c[ImGuiCol_NavHighlight]     = pal.border_strong;
}

// ================================================================== chrome
// Top bar: service dot + name on the left; arm state + emergency stop on the right.
void DesktopUI::render_top_bar(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);
    float bar_h = dp(kTopBarH);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float full_w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(dp(20), (bar_h - dp(kBtnH)) * 0.5f));
    ImGui::BeginChild("TopBar", ImVec2(0, bar_h), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    ImVec2 bp = ImGui::GetCursorScreenPos();
    ImVec4 svc_dot = snap.detecting ? pal.ok : (snap.device_running ? pal.warn : pal.muted);
    dl->AddCircleFilled(ImVec2(bp.x + dp(4.0f), bp.y + dp(kBtnH) * 0.5f), dp(3.5f), u32(svc_dot), 12);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + dp(16.0f));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (dp(kBtnH) - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::TextUnformatted("HD2-DG-LAB");

    bool tripped = !snap.armed && snap.mute_reason.find("急停") != std::string::npos;
    const char* chip_txt = tripped ? "已急停" : (snap.armed ? "已武装" : "已静音");
    ImVec4 chip_dot = tripped ? pal.danger : (snap.armed ? pal.ok : pal.muted);
    ImVec4 chip_border = tripped ? pal.danger : (snap.armed ? pal.ok : pal.border);
    ImVec4 chip_bg = tripped ? pal.danger_soft : ImVec4(0, 0, 0, 0);
    ImVec4 chip_fg = tripped ? pal.danger : (snap.armed ? pal.ink : pal.ink2);

    const char* stop_lbl = "急停";
    float right_w = status_chip_width(chip_txt, dpi_scale_) + ImGui::GetStyle().ItemSpacing.x + button_width(stop_lbl);
    ImGui::SameLine();
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, avail - right_w), bp.y - ImGui::GetWindowPos().y));

    draw_status_chip(chip_txt, chip_dot, chip_border, chip_bg, chip_fg, dpi_scale_);
    ImGui::SameLine();
    if (danger_button(stop_lbl, pal, dp(kBtnH))) {
        engine_.trip("点击顶栏急停按钮");
        show_toast("已急停，输出已归零", true);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("F12");

    ImGui::EndChild();
    ImGui::PopStyleVar();
    dl->AddLine(ImVec2(p0.x, p0.y + bar_h), ImVec2(p0.x + full_w, p0.y + bar_h), u32(pal.border), 1.0f);
}

void DesktopUI::render_sidebar() {
    Palette pal = palette_for(is_dark_);
    float side_w = dp(kSideW);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float h = ImGui::GetContentRegionAvail().y;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(dp(10), dp(16)));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(dp(10), dp(2)));
    ImGui::BeginChild("Sidebar", ImVec2(side_w, 0), ImGuiChildFlags_AlwaysUseWindowPadding);

    struct Nav { Tab tab; const char* label; };
    static constexpr Nav kNavs[] = {
        {Tab::Overview, "概览"},
        {Tab::Device,   "设备"},
        {Tab::Rules,    "规则"},
        {Tab::Sources,  "数据源"},
        {Tab::System,   "系统"},
    };
    for (const auto& n : kNavs) {
        bool active = (tab_ == n.tab);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.surface_hover : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.surface_hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.surface_hover);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, active ? pal.ink : pal.ink2);
        if (ImGui::Button(n.label, ImVec2(-1, dp(32)))) {
            tab_ = n.tab;
            if (tab_ == Tab::Sources || tab_ == Tab::System) reload_bridge_diag();
        }
        ImGui::PopStyleColor(5);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p0.x + side_w, p0.y), ImVec2(p0.x + side_w, p0.y + h),
                                        u32(pal.border), 1.0f);
}

// ================================================================== overview
// Left: live output (A/B + scope) and player body. Right: link status facts and recent events.
void DesktopUI::render_overview(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);
    scope_phase_ += (snap.output_a > 0 || snap.output_b > 0) ? 0.16f : 0.03f;
    float bh = dp(kBtnH);

    // Actions
    if (snap.detecting) {
        if (primary_button("停止检测", pal, bh)) {
            engine_.stop_all("用户点击停止检测");
            show_toast("已停止检测并解除武装");
        }
    } else if (primary_button("开始检测", pal, bh)) {
        std::string err;
        if (engine_.start_detection(err)) show_toast("已开始检测");
        else show_toast("启动失败：" + err, true);
    }
    ImGui::SameLine();
    if (snap.armed) {
        if (secondary_button("静音", pal, bh)) {
            engine_.trip("用户点击静音");
            show_toast("已静音并解除武装");
        }
    } else if (secondary_button("武装", pal, bh)) {
        open_arm_modal_ = true;
    }
    ImGui::SameLine();
    if (ghost_button("试打 5%", pal, bh)) {
        if (!snap.armed) {
            show_toast("请先武装", true);
        } else {
            pending_test_pct_ = 5.0f;
            pending_test_ms_ = 500.0f;
            pending_test_wave_ = "pinch";
            open_test_modal_ = true;
        }
    }
    gap(dp(20));

    float total_w = ImGui::GetContentRegionAvail().x;
    float col_gap = dp(32.0f);
    float left_w = std::max(dp(360.0f), (total_w - col_gap) * 0.6f);
    float right_w = std::max(dp(220.0f), total_w - left_w - col_gap);

    // ---- left
    ImGui::BeginChild("OverviewLeft", ImVec2(left_w, 0));

    float ch_gap = dp(24.0f);
    float ch_w = (ImGui::GetContentRegionAvail().x - ch_gap) * 0.5f;
    auto draw_channel = [&](const char* id, const char* name, int out_v, int lim_v, const ImVec4& col) {
        ImGui::BeginChild(id, ImVec2(ch_w, dp(84)), 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::TextColored(col, "%s", name);
        if (font_hero_) ImGui::PushFont(static_cast<ImFont*>(font_hero_));
        ImGui::Text("%d", out_v);
        if (font_hero_) ImGui::PopFont();
        ImGui::SameLine(0, dp(6));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + dp(14));
        ImGui::TextColored(pal.muted, "/ %d", lim_v);
        gap(dp(2));
        draw_slim_bar(lim_v > 0 ? (float)out_v / (float)lim_v : 0.0f, dp(3.0f), col, pal.border);
        ImGui::EndChild();
    };
    draw_channel("ChanA", "A", snap.output_a, snap.device_state.limit_a, pal.chan_a);
    ImGui::SameLine(0, ch_gap);
    draw_channel("ChanB", "B", snap.output_b, snap.device_state.limit_b, pal.chan_b);

    gap(dp(4));
    draw_scope_canvas(dp(48.0f), snap.output_a, snap.device_state.limit_a,
                      snap.output_b, snap.device_state.limit_b, scope_phase_, pal);
    gap(dp(20));

    // Body + HP + active effects
    ImGui::BeginChild("BodyWrap", ImVec2(dp(100), dp(144)), 0, ImGuiWindowFlags_NoScrollbar);
    draw_body_diagram(snap.limbs, snap.limb_names, pal, dpi_scale_);
    ImGui::EndChild();
    ImGui::SameLine(0, dp(20));
    ImGui::BeginChild("HpWrap", ImVec2(0, dp(144)), 0, ImGuiWindowFlags_NoScrollbar);
    float hp_frac = snap.hp.has_value() ? (float)(*snap.hp) : 0.0f;
    char hp_str[32];
    if (snap.hp.has_value()) std::snprintf(hp_str, sizeof(hp_str), "%.0f%%", hp_frac * 100.0f);
    else std::snprintf(hp_str, sizeof(hp_str), "--");
    if (font_hero_) ImGui::PushFont(static_cast<ImFont*>(font_hero_));
    ImGui::TextUnformatted(hp_str);
    if (font_hero_) ImGui::PopFont();
    ImVec4 hp_col = !snap.hp.has_value() ? pal.muted
                  : (hp_frac <= 0.30f ? pal.danger : (hp_frac <= 0.60f ? pal.warn : pal.ok));
    draw_slim_bar(hp_frac, dp(4.0f), hp_col, pal.border);
    gap(dp(6));
    bool first = true;
    for (const auto& e : snap.effects) {
        if (!first) ImGui::SameLine(0, dp(12));
        ImGui::TextColored(effect_color(e, pal), "%s", effect_label_zh(e));
        first = false;
    }
    if (snap.effects.empty() && !snap.life.empty() && snap.life != "alive") {
        ImGui::TextColored(pal.danger, "%s", snap.life == "dead" ? "阵亡" : (snap.life == "downed" ? "倒地" : snap.life.c_str()));
    }
    ImGui::EndChild();

    ImGui::EndChild();

    // ---- right
    ImGui::SameLine(0, col_gap);
    ImGui::BeginChild("OverviewRight", ImVec2(right_w, 0));

    ImVec4 d_svc = snap.detecting ? pal.ok : pal.muted;
    draw_kv_row("检测", snap.detecting ? "运行中" : "待机", pal, dpi_scale_, snap.detecting ? &pal.ink : &pal.ink2, &d_svc);

    bool bridge_ok = snap.mdl3_env.mdl3_installed && snap.mdl3_env.has_hd2data_source;
    ImVec4 d_br = snap.data_fresh ? pal.ok : (bridge_ok ? pal.warn : pal.muted);
    std::string br_val = snap.data_fresh
        ? (snap.active_source + (snap.build_tag.empty() ? "" : (" · " + snap.build_tag)))
        : (bridge_ok ? "已部署" : "未部署");
    draw_kv_row("游戏桥", br_val, pal, dpi_scale_, snap.data_fresh ? &pal.ink : &pal.ink2, &d_br);

    bool mock = (snap.device_kind == "mock");
    ImVec4 d_dev = (snap.device_running && (snap.device_state.connected || mock)) ? pal.ok
                 : (snap.device_running ? pal.warn : pal.muted);
    std::string dev_val = mock ? "Mock"
        : (snap.device_state.connected ? "已连接" : (snap.device_running ? "等待扫码" : "未启动"));
    draw_kv_row("DG-LAB", dev_val, pal, dpi_scale_, snap.device_running ? &pal.ink : &pal.ink2, &d_dev);

    char cap_buf[48];
    std::snprintf(cap_buf, sizeof(cap_buf), "%.0f%% / %d", snap.safety_max_pct, snap.safety_max_absolute);
    draw_kv_row("上限", cap_buf, pal, dpi_scale_);

    if (draft_.ramp.enabled) draw_kv_row("累积", snap.ramp_text, pal, dpi_scale_);

    // Session time row with inline reset
    {
        char sbuf[32];
        std::snprintf(sbuf, sizeof(sbuf), "%.0f s", snap.session_seconds);
        float x0 = ImGui::GetCursorPosX();
        float w = ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.ink2, "会话");
        float vw = ImGui::CalcTextSize(sbuf).x;
        float rw = vw + (snap.session_seconds > 0.0 ? button_width("重置") + ImGui::GetStyle().ItemSpacing.x : 0.0f);
        ImGui::SameLine(x0 + std::max(0.0f, w - rw));
        if (snap.session_seconds > 0.0) {
            if (ghost_button("重置", pal, ImGui::GetFrameHeight())) {
                engine_.reset_session_time();
                show_toast("已重置会话时长");
            }
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(sbuf);
    }

    gap(dp(20));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, dp(4)));
    if (ghost_button("事件 →", pal, 0.0f)) {
        tab_ = Tab::System;
        system_subtab_ = 0;
        diag_log_idx_ = 0;
        reload_bridge_diag();
    }
    ImGui::PopStyleVar();
    gap(dp(2));
    size_t n = std::min<size_t>(snap.recent_events.size(), 6);
    for (size_t i = 0; i < n; ++i) {
        const std::string& line = snap.recent_events[i];
        if (line.size() > 10) {
            ImGui::TextColored(pal.muted, "%s", line.substr(0, 8).c_str());
            ImGui::SameLine(0, dp(10));
            ImGui::TextWrapped("%s", line.substr(10).c_str());
        } else {
            ImGui::TextWrapped("%s", line.c_str());
        }
    }

    ImGui::EndChild();
}

// ================================================================== device
// Left: pairing QR + test pulse. Right: connection form.
void DesktopUI::render_device(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);
    float bh = dp(kBtnH);

    if (primary_button(snap.device_running ? "重启服务" : "启动服务", pal, bh)) {
        if (snap.device_running) engine_.stop_all("重启设备服务");
        std::string err;
        if (engine_.start_device(err)) show_toast("设备服务已启动");
        else show_toast("启动失败：" + err, true);
    }
    if (snap.device_running) {
        ImGui::SameLine();
        if (secondary_button("断开", pal, bh)) {
            engine_.stop_all("用户断开设备");
            show_toast("已断开设备并解除武装");
        }
    }
    gap(dp(20));

    float col_gap = dp(32.0f);
    float col_w = (ImGui::GetContentRegionAvail().x - col_gap) * 0.5f;

    // ---- left
    ImGui::BeginChild("DevLeft", ImVec2(col_w, 0));
    float qr = dp(156.0f);
    if (snap.device_kind == "socket") {
        if (snap.device_running) draw_qr_code(snap.qr_payload, qr, pal);
        else draw_qr_placeholder(qr, pal, nullptr);
        ImGui::SameLine(0, dp(18));
        ImGui::BeginGroup();
        if (snap.device_running) {
            ImGui::TextUnformatted(snap.device_state.status.c_str());
            ImGui::TextColored(pal.muted, "%s", snap.ws_url.c_str());
        }
        ImGui::EndGroup();
    } else {
        draw_qr_placeholder(qr, pal, "Mock");
    }

    gap(dp(24));
    float bw = button_width("测试");
    float sw = (ImGui::GetContentRegionAvail().x - bw - ImGui::GetStyle().ItemSpacing.x * 2.0f) * 0.5f;
    ImGui::SetNextItemWidth(sw);
    ImGui::SliderFloat("##tpct", &test_pct_, 0.1f, 100.0f, "%.1f%%", ImGuiSliderFlags_AlwaysClamp);
    test_pct_ = (float)safe_clamp((double)test_pct_, 0.1, 100.0, 5.0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(sw);
    ImGui::SliderFloat("##tms", &test_ms_, 100.0f, 5000.0f, "%.0f ms", ImGuiSliderFlags_AlwaysClamp);
    test_ms_ = (float)safe_clamp((double)test_ms_, 100.0, 5000.0, 700.0);
    ImGui::SameLine();
    if (primary_button("测试", pal, ImGui::GetFrameHeight())) {
        if (!snap.armed) {
            show_toast("请先武装", true);
        } else {
            pending_test_pct_ = test_pct_;
            pending_test_ms_ = test_ms_;
            pending_test_wave_ = "pinch";
            open_test_modal_ = true;
        }
    }
    ImGui::EndChild();

    // ---- right
    ImGui::SameLine(0, col_gap);
    ImGui::BeginChild("DevRight", ImVec2(col_w, 0));

    static const char* kKinds[] = {"Socket", "Mock"};
    int kind_idx = (draft_.device.kind == "mock") ? 1 : 0;
    if (row_segmented("类型", "devkind", kKinds, 2, kind_idx, pal, dpi_scale_)) {
        draft_.device.kind = (kind_idx == 1) ? "mock" : "socket";
    }
    row_sep(pal);
    bool sock = (kind_idx == 0);
    if (!sock) ImGui::BeginDisabled();
    row("地址", dp(kCtlW), pal);
    ImGui::InputTextWithHint("##devhost", "0.0.0.0", dev_host_, sizeof(dev_host_));
    row_sep(pal);
    row("端口", dp(kCtlW), pal);
    ImGui::InputInt("##devport", &draft_.device.port, 0, 0);
    draft_.device.port = std::clamp(draft_.device.port, 1024, 65535);
    row_sep(pal);
    row("局域网 IP", dp(kCtlW), pal);
    ImGui::InputTextWithHint("##devadv", "自动", dev_adv_ip_, sizeof(dev_adv_ip_));
    row_sep(pal);
    if (!sock) ImGui::EndDisabled();

    static const char* kChLabels[] = {"A+B", "A", "B"};
    static const char* kChVals[] = {"both", "A", "B"};
    int ch_idx = (draft_.device.channel == "A") ? 1 : (draft_.device.channel == "B" ? 2 : 0);
    if (row_segmented("通道", "devch", kChLabels, 3, ch_idx, pal, dpi_scale_)) {
        draft_.device.channel = kChVals[ch_idx];
    }
    gap(dp(16));
    if (primary_button("保存##dev", pal, bh)) {
        draft_.device.host = dev_host_;
        draft_.device.advertise_ip = dev_adv_ip_;
        commit_config_section([&](AppConfig& c) { c.device = draft_.device; }, true);
        show_toast("已保存，已停止旧连接，请重新启动服务");
    }
    ImGui::EndChild();
}

// ================================================================== rules
void DesktopUI::render_rules(const EngineSnapshot&) {
    Palette pal = palette_for(is_dark_);
    static const char* kSubs[] = {"强度", "累积", "波形"};
    draw_segmented("rules_sub", kSubs, 3, rules_subtab_, pal, dpi_scale_);
    if (rules_subtab_ == 0) render_rules_base();
    else if (rules_subtab_ == 1) render_rules_ramp();
    else render_rules_waves();
}

// Left: per-event rules (+ status submenu). Right: safety limits form. Toolbar: 高级 / 保存.
void DesktopUI::render_rules_base() {
    Palette pal = palette_for(is_dark_);
    const char* adv_lbl = show_advanced_rules_ ? "简洁" : "高级";
    const char* save_lbl = "保存##rules";
    same_line_right(button_width(adv_lbl) + ImGui::GetStyle().ItemSpacing.x + button_width(save_lbl));
    if (ghost_button(adv_lbl, pal, dp(kBtnH))) show_advanced_rules_ = !show_advanced_rules_;
    ImGui::SameLine();
    if (primary_button(save_lbl, pal, dp(kBtnH))) {
        draft_.safety.game_window_title = game_title_buf_;
        commit_config_section([&](AppConfig& c) {
            c.rules = draft_.rules;
            c.safety = draft_.safety;
            c.detect = draft_.detect;
        }, false);
        show_toast("规则与安全边界已保存");
    }
    gap(dp(16));

    float col_gap = dp(32.0f);
    float total_w = ImGui::GetContentRegionAvail().x;
    float left_w = std::max(dp(420.0f), (total_w - col_gap) * 0.58f);
    float right_w = std::max(dp(260.0f), total_w - left_w - col_gap);

    auto presets = waves::preset_names();
    for (const auto& [k, _] : draft_.waves.entries) {
        if (!has_item(presets, k)) presets.push_back(k);
    }

    ImGui::BeginChild("RulesBaseLeft", ImVec2(left_w, 0));

    auto draw_rule_row = [&](const std::string& key, const char* label, const ImVec4* dot_col, bool disabled, float indent_px) {
        auto& r = draft_.rules[key];
        ImGui::PushID(key.c_str());
        if (indent_px > 0.0f) ImGui::Indent(indent_px);
        float row_w = ImGui::GetContentRegionAvail().x;
        float label_w = dp(110.0f);
        float pct_w = dp(40.0f);
        float wave_w = dp(96.0f);
        float slider_w = std::max(dp(70.0f), row_w - label_w - pct_w - wave_w - dp(30.0f));

        float y0 = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y0 + (ImGui::GetFrameHeight() - dp(18.0f)) * 0.5f);
        draw_switch("##sw", &r.enabled, pal, dpi_scale_, disabled);
        ImGui::SameLine(0, dp(10));
        ImGui::SetCursorPosY(y0);
        float x_label = ImGui::GetCursorPosX();
        if (dot_col) {
            ImVec2 dp0 = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(
                ImVec2(dp0.x + dp(3.5f), dp0.y + ImGui::GetFrameHeight() * 0.5f), dp(3.2f), u32(*dot_col), 12);
            ImGui::SetCursorPosX(x_label + dp(13.0f));
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored((disabled || !r.enabled) ? pal.muted : pal.ink, "%s", label);
        ImGui::SameLine(x_label + label_w - dp(42.0f));

        bool ctl_dis = disabled || !r.enabled;
        if (ctl_dis) ImGui::BeginDisabled();
        float bp = (float)r.base_pct;
        ImGui::SetNextItemWidth(slider_w);
        if (ImGui::SliderFloat("##sl", &bp, 0.0f, 100.0f, "", ImGuiSliderFlags_AlwaysClamp)) {
            r.base_pct = safe_clamp((double)bp, 0.0, 100.0, r.base_pct);
        }
        ImGui::SameLine(0, dp(8));
        char pbuf[16];
        std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", r.base_pct);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.ink2, "%4s", pbuf);
        ImGui::SameLine(0, dp(8));
        ImGui::SetNextItemWidth(wave_w);
        if (ImGui::BeginCombo("##wv", r.wave.c_str(), ImGuiComboFlags_NoArrowButton)) {
            for (const auto& w : presets) {
                if (ImGui::Selectable(w.c_str(), w == r.wave)) r.wave = w;
            }
            ImGui::EndCombo();
        }

        if (show_advanced_rules_) {
            ImGui::SetCursorPosX(x_label);
            ImGui::SetNextItemWidth(dp(96));
            drag_d("##dur", r.duration_ms, 10.0f, 100.0, 8000.0, "%.0f ms");
            ImGui::SameLine();
            static const char* kChs[] = {"default", "A", "B", "both", "alternate"};
            int ci = 0;
            for (int i = 0; i < 5; ++i) if (r.channel == kChs[i]) ci = i;
            ImGui::SetNextItemWidth(dp(96));
            if (ImGui::Combo("##ch", &ci, kChs, 5)) r.channel = kChs[ci];
            ImGui::SameLine();
            ImGui::SetNextItemWidth(dp(128));
            drag_d("##cd", r.cooldown_ms, 10.0f, 0.0, 60000.0, "冷却 %.0f ms");
        }
        if (ctl_dis) ImGui::EndDisabled();

        if (indent_px > 0.0f) ImGui::Unindent(indent_px);
        row_sep(pal);
        ImGui::PopID();
    };

    struct CoreRule { const char* key; const char* label; };
    static constexpr CoreRule kCore[] = {
        {"damage",      "受到伤害"},
        {"limb_injury", "肢体损伤"},
        {"downed",      "倒地"},
        {"death",       "阵亡"},
        {"low_health",  "低血量"},
    };
    for (const auto& cr : kCore) draw_rule_row(cr.key, cr.label, nullptr, false, 0.0f);

    // Status group: master switch + clickable header that folds the six sub-rules.
    int abn_on = 0;
    for (const auto& d : kStatusDefs) {
        if (draft_.rules[std::string("status_effect.") + d.key].enabled) ++abn_on;
    }
    auto& master_rule = draft_.rules["status_effect"];
    {
        float y0 = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y0 + (ImGui::GetFrameHeight() - dp(18.0f)) * 0.5f);
        draw_switch("##abn_master", &master_rule.enabled, pal, dpi_scale_);
        ImGui::SameLine(0, dp(10));
        ImGui::SetCursorPosY(y0);
        ImVec2 hp = ImGui::GetCursorScreenPos();
        char hdr[48];
        std::snprintf(hdr, sizeof(hdr), "异常状态   %d/6##abn_hdr", abn_on);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        ImVec4 hdr_col = master_rule.enabled ? pal.ink : pal.muted;
        if (ghost_button(hdr, pal, ImGui::GetFrameHeight(), &hdr_col)) {
            status_rules_expanded_ = !status_rules_expanded_;
        }
        ImGui::PopStyleVar();
        // Chevron after the header label
        ImVec2 he = ImGui::GetItemRectMax();
        float cx = he.x + dp(8.0f);
        float cy = hp.y + ImGui::GetFrameHeight() * 0.5f;
        float s = dp(3.5f);
        ImU32 cc = u32(pal.muted);
        if (status_rules_expanded_) {
            ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - s, cy - s * 0.5f), ImVec2(cx + s, cy - s * 0.5f), ImVec2(cx, cy + s * 0.7f), cc);
        } else {
            ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(cx - s * 0.5f, cy - s), ImVec2(cx - s * 0.5f, cy + s), ImVec2(cx + s * 0.7f, cy), cc);
        }
        if (status_rules_expanded_) {
            const char* on_lbl = "全开";
            const char* off_lbl = "全关";
            same_line_right(button_width(on_lbl) + button_width(off_lbl) + ImGui::GetStyle().ItemSpacing.x);
            if (ghost_button(on_lbl, pal, ImGui::GetFrameHeight())) {
                master_rule.enabled = true;
                for (const auto& d : kStatusDefs) draft_.rules[std::string("status_effect.") + d.key].enabled = true;
            }
            ImGui::SameLine();
            if (ghost_button(off_lbl, pal, ImGui::GetFrameHeight())) {
                for (const auto& d : kStatusDefs) draft_.rules[std::string("status_effect.") + d.key].enabled = false;
            }
        }
    }
    row_sep(pal);
    if (status_rules_expanded_) {
        ImVec2 sub_start = ImGui::GetCursorScreenPos();
        for (const auto& d : kStatusDefs) {
            draw_rule_row(std::string("status_effect.") + d.key, d.label, &d.color, !master_rule.enabled, dp(18.0f));
        }
        ImVec2 sub_end = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(sub_start.x + dp(6.0f), sub_start.y + dp(4.0f)),
                                            ImVec2(sub_start.x + dp(6.0f), sub_end.y - dp(6.0f)),
                                            u32(pal.border_strong), 1.5f);
    }
    ImGui::EndChild();

    // ---- right: safety form
    ImGui::SameLine(0, col_gap);
    ImGui::BeginChild("RulesBaseRight", ImVec2(right_w, 0));
    float cw = dp(120.0f);

    row("总倍率", cw, pal);
    drag_d("##sm", draft_.safety.master_multiplier, 0.01f, 0.0, 2.0, "x%.2f");
    row_sep(pal);
    row("单次上限", cw, pal);
    drag_d("##smp", draft_.safety.max_pct, 0.5f, 0.0, 100.0, "%.0f%%");
    row_sep(pal);
    row("绝对上限", cw, pal);
    ImGui::DragInt("##sma", &draft_.safety.max_absolute, 0.5f, 0, 200, "%d", ImGuiSliderFlags_AlwaysClamp);
    draft_.safety.max_absolute = std::clamp(draft_.safety.max_absolute, 0, 200);
    row_sep(pal);
    row("A 倍率", cw, pal);
    drag_d("##scha", draft_.safety.channel_a_multiplier, 0.01f, 0.0, 2.0, "x%.2f");
    row_sep(pal);
    row("B 倍率", cw, pal);
    drag_d("##schb", draft_.safety.channel_b_multiplier, 0.01f, 0.0, 2.0, "x%.2f");
    row_sep(pal);
    row("伤害合并", cw, pal);
    drag_d("##sdw", draft_.detect.damage_merge_window_ms, 10.0f, 0.0, 5000.0, "%.0f ms");
    row_sep(pal);
    row("会话上限", cw, pal);
    drag_d("##sms", draft_.safety.max_session_seconds, 1.0f, 0.0, 86400.0,
           draft_.safety.max_session_seconds <= 0.0 ? "不限" : "%.0f s");
    row_sep(pal);
    row("游戏窗口", cw, pal);
    ImGui::InputTextWithHint("##sgwt", "HELLDIVERS", game_title_buf_, sizeof(game_title_buf_));
    row_sep(pal);
    row_switch("失焦静音", "##sfocus", &draft_.safety.mute_on_focus_loss, pal, dpi_scale_);
    ImGui::EndChild();
}

void DesktopUI::render_rules_ramp() {
    Palette pal = palette_for(is_dark_);
    const char* save_lbl = "保存##ramp";
    same_line_right(button_width(save_lbl));
    if (primary_button(save_lbl, pal, dp(kBtnH))) {
        commit_config_section([&](AppConfig& c) { c.ramp = draft_.ramp; }, false);
        show_toast("累积设置已保存");
    }
    gap(dp(16));

    float w = std::min(dp(kFormMaxW), ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("RampForm", ImVec2(w, 0));
    float cw = dp(140.0f);
    row_switch("惩罚累积", "##ramp_en", &draft_.ramp.enabled, pal, dpi_scale_);
    row_sep(pal);
    bool dis = !draft_.ramp.enabled;
    if (dis) ImGui::BeginDisabled();
    row("每次事件", cw, pal);
    drag_d("##rpev", draft_.ramp.per_event, 0.1f, 0.0, 100.0, "+%.1f%%");
    row_sep(pal);
    row("缺血权重", cw, pal);
    drag_d("##rphp", draft_.ramp.hp_missing_pct, 0.1f, 0.0, 100.0, "%.1f%%");
    row_sep(pal);
    row("封顶", cw, pal);
    drag_d("##rpceil", draft_.ramp.ceiling_pct, 0.5f, 0.0, 100.0, "%.0f%%");
    row_sep(pal);
    row("回落延迟", cw, pal);
    drag_d("##rpdel", draft_.ramp.decay_after_s, 0.1f, 0.0, 600.0, "%.1f s");
    row_sep(pal);
    row("回落速率", cw, pal);
    drag_d("##rpdec", draft_.ramp.decay_per_s, 0.1f, 0.0, 100.0, "%.1f%%/s");
    row_sep(pal);
    row_switch("阵亡或复活时清零", "##ramp_rst", &draft_.ramp.reset_on_death, pal, dpi_scale_, dis);
    if (dis) ImGui::EndDisabled();
    ImGui::EndChild();
}

// Left: wave list + JSON import/export. Right: editor with live preview. Toolbar: 新建.
void DesktopUI::render_rules_waves() {
    Palette pal = palette_for(is_dark_);
    auto presets = waves::preset_names();
    if (wave_preset_idx_ < 0 || (size_t)wave_preset_idx_ >= presets.size()) wave_preset_idx_ = 0;

    const char* new_lbl = "新建";
    same_line_right(button_width(new_lbl));
    if (secondary_button(new_lbl, pal, dp(kBtnH))) {
        copy_str(wave_name_, sizeof(wave_name_), "自定义波形");
        wave_preset_idx_ = 0;
        wave_freq_ = 85.0f;
        wave_peak_ = 85.0f;
        wave_units_buf_[0] = '\0';
    }
    gap(dp(16));

    float col_gap = dp(32.0f);
    float col_w = (ImGui::GetContentRegionAvail().x - col_gap) * 0.5f;

    // ---- left
    ImGui::BeginChild("WaveLeft", ImVec2(col_w, 0));
    ImGui::BeginChild("WaveItems", ImVec2(0, dp(260)));
    for (size_t i = 0; i < presets.size(); ++i) {
        if (ImGui::Selectable(presets[i].c_str(), presets[i] == wave_name_)) {
            copy_str(wave_name_, sizeof(wave_name_), presets[i]);
            wave_preset_idx_ = (int)i;
            wave_freq_ = (float)waves::preset_default_freq(presets[i]);
            wave_peak_ = 100.0f;
            wave_units_buf_[0] = '\0';
        }
    }
    if (!draft_.waves.entries.empty()) {
        gap(dp(2));
        row_sep(pal);
        gap(dp(2));
    }
    for (const auto& [name, entry] : draft_.waves.entries) {
        if (ImGui::Selectable(name.c_str(), name == wave_name_)) {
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

    gap(dp(12));
    ImGui::InputTextMultiline("##wjson", wave_json_buf_, sizeof(wave_json_buf_), ImVec2(-1, dp(110)));
    gap(dp(4));
    if (secondary_button("导入 JSON", pal, dp(kBtnH))) {
        std::string err;
        int n = waves::import_waves_json(draft_.waves, wave_json_buf_, err);
        if (n >= 0) {
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已导入 " + std::to_string(n) + " 条波形");
        } else {
            show_toast("导入失败：" + err, true);
        }
    }
    ImGui::SameLine();
    if (ghost_button("导出 JSON", pal, dp(kBtnH))) {
        copy_str(wave_json_buf_, sizeof(wave_json_buf_), waves::export_waves_json(draft_.waves));
        show_toast("已导出自定义波形");
    }
    ImGui::EndChild();

    // ---- right
    ImGui::SameLine(0, col_gap);
    ImGui::BeginChild("WaveRight", ImVec2(col_w, 0));

    std::vector<std::string> preview_units = waves::parse_units_text(wave_units_buf_);
    if (preview_units.empty()) {
        std::optional<double> fopt = (wave_freq_ >= 10.0f) ? std::optional<double>(wave_freq_) : std::nullopt;
        preview_units = waves::build_preset(presets[(size_t)wave_preset_idx_], 1200.0, wave_peak_, fopt);
    }
    draw_wave_preview_canvas(waves::decode_intensity_samples(preview_units, 120), dp(72.0f), pal);
    gap(dp(8));

    float cw = dp(150.0f);
    row("名称", cw, pal);
    ImGui::InputText("##wname", wave_name_, sizeof(wave_name_));
    row_sep(pal);
    row("基于预设", cw, pal);
    if (ImGui::BeginCombo("##wpre", presets[(size_t)wave_preset_idx_].c_str())) {
        for (size_t i = 0; i < presets.size(); ++i) {
            if (ImGui::Selectable(presets[i].c_str(), (int)i == wave_preset_idx_)) wave_preset_idx_ = (int)i;
        }
        ImGui::EndCombo();
    }
    row_sep(pal);
    row("频率", cw, pal);
    ImGui::DragFloat("##wfreq", &wave_freq_, 1.0f, 0.0f, 240.0f, wave_freq_ < 10.0f ? "默认" : "%.0f Hz",
                     ImGuiSliderFlags_AlwaysClamp);
    wave_freq_ = (float)safe_clamp((double)wave_freq_, 0.0, 240.0, 60.0);
    row_sep(pal);
    row("峰值", cw, pal);
    ImGui::DragFloat("##wpeak", &wave_peak_, 0.5f, 1.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
    wave_peak_ = (float)safe_clamp((double)wave_peak_, 1.0, 100.0, 100.0);
    row_sep(pal);
    gap(dp(4));
    ImGui::TextColored(pal.ink2, "HEX");
    ImGui::InputTextMultiline("##wunits", wave_units_buf_, sizeof(wave_units_buf_), ImVec2(-1, dp(76)));
    gap(dp(8));

    float bh = dp(kBtnH);
    if (primary_button("保存##wave", pal, bh)) {
        std::string nm = wave_name_;
        if (nm.empty()) {
            show_toast("请输入波形名称", true);
        } else {
            WaveEntry e;
            e.units = waves::parse_units_text(wave_units_buf_);
            e.preset = presets[(size_t)wave_preset_idx_];
            if (wave_freq_ >= 10.0f) e.freq = (double)wave_freq_;
            e.peak = (double)wave_peak_;
            draft_.waves.entries[nm] = std::move(e);
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已保存波形：" + nm);
        }
    }
    ImGui::SameLine();
    if (secondary_button("测试##wave", pal, bh)) {
        std::string nm = wave_name_[0] ? wave_name_ : presets[(size_t)wave_preset_idx_];
        std::string err;
        if (engine_.test_pulse(test_pct_, test_ms_, nm, err)) show_toast("已发送波形测试：" + nm);
        else show_toast(err, true);
    }
    if (draft_.waves.entries.count(wave_name_) > 0) {
        const char* del_lbl = "删除";
        same_line_right(button_width(del_lbl));
        if (ghost_button(del_lbl, pal, bh, &pal.danger)) {
            draft_.waves.entries.erase(wave_name_);
            commit_config_section([&](AppConfig& c) { c.waves = draft_.waves; }, false);
            show_toast("已删除自定义波形");
        }
    }
    ImGui::EndChild();
}

// ================================================================== sources
void DesktopUI::render_sources(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);

    // Consume completed region picker result regardless of active subtab
    {
        std::optional<Box> got;
        bool cancelled = false;
        {
            std::lock_guard<std::mutex> lk(pick_mu_);
            if (picked_box_.has_value()) { got = picked_box_; picked_box_.reset(); }
            if (pick_cancelled_) { cancelled = true; pick_cancelled_ = false; }
        }
        if (got.has_value()) {
            vision_box_[0] = got->x; vision_box_[1] = got->y;
            vision_box_[2] = got->w; vision_box_[3] = got->h;
            draft_.vision.hp_bar = *got;
            draft_.vision.brightness = safe_clamp((double)vision_bright_, 0.0, 255.0, draft_.vision.brightness);
            commit_config_section([&](AppConfig& c) { c.vision = draft_.vision; }, false);
            double hp = 0.0;
            if (SourceManager::sample_hp_bar_gdi(*got, vision_bright_, hp)) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "HP %.0f%%", hp * 100.0);
                vision_test_msg_ = buf;
            } else {
                vision_test_msg_.clear();
            }
            show_toast("已保存血条区域");
        } else if (cancelled) {
            show_toast("已取消框选");
        }
    }

    static const char* kSubs[] = {"事件源", "游戏桥", "血条"};
    draw_segmented("src_sub", kSubs, 3, sources_subtab_, pal, dpi_scale_);
    if (sources_subtab_ == 0) render_sources_list(snap);
    else if (sources_subtab_ == 1) render_sources_bridge();
    else render_sources_vision();
}

// Left: source switches + live telemetry snapshot. Right: manual injector + quick triggers + recent events.
void DesktopUI::render_sources_list(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);
    const char* save_lbl = "保存##src";
    same_line_right(button_width(save_lbl));
    if (primary_button(save_lbl, pal, dp(kBtnH))) {
        commit_config_section([&](AppConfig& c) { c.sources = draft_.sources; }, true);
        show_toast("事件源已保存，已停止旧检测");
    }
    gap(dp(18));

    float col_gap = dp(32.0f);
    float col_w = (ImGui::GetContentRegionAvail().x - col_gap) * 0.5f;

    // ---- left: sources & live feed snapshot
    ImGui::BeginChild("SrcListLeft", ImVec2(col_w, 0));
    ImGui::TextColored(pal.muted, "输入源");
    gap(dp(6));

    for (const auto& s : snap.sources) {
        ImGui::PushID(s.id.c_str());
        bool en = (s.id == "mdl3")
            ? (has_item(draft_.sources.enabled, "mdl3") ||
               has_item(draft_.sources.enabled, "game_bridge") ||
               has_item(draft_.sources.enabled, "bridge_file"))
            : has_item(draft_.sources.enabled, s.id);

        float x0 = ImGui::GetCursorPosX();
        float w = ImGui::GetContentRegionAvail().x;
        ImVec4 dot_c = s.receiving ? pal.ok : (s.running ? pal.warn : pal.muted);
        ImVec2 sp = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(sp.x + dp(4), sp.y + ImGui::GetFrameHeight() * 0.5f),
                                                    dp(3.2f), u32(dot_c), 12);
        ImGui::SetCursorPosX(x0 + dp(16));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(s.name.c_str());

        const char* st_txt = s.receiving ? "接收中" : (s.running ? "监听中" : "待机");
        char meta[64];
        std::snprintf(meta, sizeof(meta), "%s · %llu 包", st_txt, (unsigned long long)s.packets);
        float sw = dp(32.0f);
        float mw = ImGui::CalcTextSize(meta).x;
        ImGui::SameLine(x0 + w - sw - mw - dp(14));
        ImGui::TextColored(s.receiving ? pal.ok : pal.muted, "%s", meta);
        ImGui::SameLine(x0 + w - sw);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - dp(18.0f)) * 0.5f);
        if (draw_switch("##srcsw", &en, pal, dpi_scale_)) {
            if (s.id == "mdl3") {
                set_item(draft_.sources.enabled, "game_bridge", false);
                set_item(draft_.sources.enabled, "bridge_file", false);
            }
            set_item(draft_.sources.enabled, s.id, en);
        }

        // Detail line + direct link to subtab config
        ImGui::SetCursorPosX(x0 + dp(16));
        const char* cfg_lbl = (s.id == "mdl3") ? "配置桥 →" : (s.id == "vision" ? "校准 →" : nullptr);
        float cfg_w = cfg_lbl ? button_width(cfg_lbl) : 0.0f;
        float det_max = std::max(dp(60.0f), w - dp(16) - cfg_w - dp(10));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + det_max);
        ImGui::TextColored(pal.muted, "%s", s.detail.empty() ? "—" : s.detail.c_str());
        ImGui::PopTextWrapPos();
        if (cfg_lbl) {
            same_line_right(cfg_w);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(dp(4), dp(1)));
            if (ghost_button(cfg_lbl, pal, 0.0f)) {
                sources_subtab_ = (s.id == "mdl3") ? 1 : 2;
                if (sources_subtab_ == 1) reload_bridge_diag();
            }
            ImGui::PopStyleVar();
        }
        gap(dp(4));
        row_sep(pal);
        gap(dp(4));
        ImGui::PopID();
    }

    gap(dp(18));
    ImGui::TextColored(pal.muted, "实时数据");
    gap(dp(4));

    ImVec4 fresh_dot = snap.data_fresh ? pal.ok : (snap.detecting ? pal.warn : pal.muted);
    std::string fresh_val;
    if (snap.data_fresh) {
        char buf[48];
        if (snap.last_sample_age_s >= 0.0) std::snprintf(buf, sizeof(buf), "在线 · %.1f s", snap.last_sample_age_s);
        else std::snprintf(buf, sizeof(buf), "在线");
        fresh_val = buf;
    } else {
        fresh_val = snap.detecting ? "等待数据" : "未启动";
    }
    draw_kv_row("状态", fresh_val, pal, dpi_scale_, snap.data_fresh ? &pal.ok : &pal.ink2, &fresh_dot);

    std::string act_src = snap.active_source.empty()
        ? "—"
        : (snap.active_source + (snap.build_tag.empty() ? "" : (" · " + snap.build_tag)));
    draw_kv_row("活跃源", act_src, pal, dpi_scale_);

    std::string hp_val = "—";
    if (snap.hp.has_value()) {
        char buf[48];
        const char* lf = snap.life == "dead" ? " · 阵亡" : (snap.life == "downed" ? " · 倒地" : "");
        std::snprintf(buf, sizeof(buf), "%.0f%%%s", (*snap.hp) * 100.0, lf);
        hp_val = buf;
    }
    draw_kv_row("生命值", hp_val, pal, dpi_scale_);

    std::string limb_val;
    for (size_t i = 0; i < snap.limbs.size(); ++i) {
        if (snap.limbs[i]) {
            if (!limb_val.empty()) limb_val += "、";
            limb_val += (i < snap.limb_names.size() ? snap.limb_names[i] : ("#" + std::to_string(i)));
        }
    }
    if (limb_val.empty()) limb_val = "完好";
    draw_kv_row("肢体", limb_val, pal, dpi_scale_, limb_val == "完好" ? &pal.ink : &pal.danger);

    std::string fx_val;
    for (size_t i = 0; i < snap.effects.size(); ++i) {
        if (i > 0) fx_val += " / ";
        fx_val += effect_label_zh(snap.effects[i]);
    }
    if (fx_val.empty()) fx_val = "无";
    draw_kv_row("异常状态", fx_val, pal, dpi_scale_, snap.effects.empty() ? &pal.ink : &pal.warn, nullptr, true);
    ImGui::EndChild();

    // ---- right: injector + quick triggers + live event feed
    ImGui::SameLine(0, col_gap);
    ImGui::BeginChild("SrcListRight", ImVec2(col_w, 0));
    ImGui::TextColored(pal.muted, "手动注入");
    gap(dp(6));

    static const char* kKinds[] = {"受伤", "肢体损伤", "异常状态", "倒地", "阵亡", "复活", "低血量", "状态包"};
    static const char* kRawKinds[] = {"damage", "limb_injury", "status_effect", "downed",
                                      "death", "revive", "low_health", "state"};
    // Engine maps status_effect values: <25 bleed, 25+ toxic_gas, 50+ electric, 75+ fire.
    static const char* kEffects[] = {"流血", "毒气", "触电", "着火"};
    static const float kEffectVals[] = {10.0f, 30.0f, 60.0f, 90.0f};

    float cw = dp(180.0f);
    row("事件", cw, pal);
    ImGui::Combo("##injk", &inject_kind_idx_, kKinds, 8);
    row_sep(pal);
    bool is_status = (inject_kind_idx_ == 2);
    bool needs_value = !(inject_kind_idx_ == 3 || inject_kind_idx_ == 4 || inject_kind_idx_ == 5);
    if (is_status) {
        row_segmented("类型", "injfx", kEffects, 4, inject_effect_idx_, pal, dpi_scale_);
        row_sep(pal);
    } else if (needs_value) {
        row("数值", cw, pal);
        ImGui::SliderFloat("##injv", &inject_val_, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
        inject_val_ = (float)safe_clamp((double)inject_val_, 0.0, 100.0, 20.0);
        row_sep(pal);
    }
    gap(dp(10));
    if (primary_button("注入", pal, dp(kBtnH))) {
        float v = is_status ? kEffectVals[std::clamp(inject_effect_idx_, 0, 3)] : inject_val_;
        std::string err;
        if (engine_.inject_event(kRawKinds[inject_kind_idx_], v, err)) {
            show_toast(std::string("已注入：") + kKinds[inject_kind_idx_]);
        } else {
            show_toast(err, true);
        }
    }

    gap(dp(22));
    ImGui::TextColored(pal.muted, "快捷模拟");
    gap(dp(8));
    auto quick = [&](const char* label, const char* kind, double val) {
        if (secondary_button(label, pal, dp(28.0f))) {
            std::string err;
            if (engine_.inject_event(kind, val, err)) show_toast(std::string("已注入：") + label);
            else show_toast(err, true);
        }
    };
    quick("受击 18%", "damage", 18.0);
    ImGui::SameLine();
    quick("肢体伤", "limb_injury", 50.0);
    ImGui::SameLine();
    quick("阵亡", "death", 100.0);
    ImGui::SameLine();
    quick("复活", "revive", 100.0);
    gap(dp(2));
    quick("流血", "status_effect", 10.0);
    ImGui::SameLine();
    quick("毒气", "status_effect", 30.0);
    ImGui::SameLine();
    quick("触电", "status_effect", 60.0);
    ImGui::SameLine();
    quick("着火", "status_effect", 90.0);

    gap(dp(22));
    ImGui::TextColored(pal.muted, "最近事件");
    gap(dp(6));
    if (snap.recent_events.empty()) {
        ImGui::TextColored(pal.muted, "—");
    } else {
        size_t n = std::min<size_t>(snap.recent_events.size(), 5);
        for (size_t i = 0; i < n; ++i) {
            const std::string& line = snap.recent_events[i];
            if (line.size() > 10) {
                ImGui::TextColored(pal.muted, "%s", line.substr(0, 8).c_str());
                ImGui::SameLine(0, dp(10));
                ImGui::TextWrapped("%s", line.substr(10).c_str());
            } else {
                ImGui::TextWrapped("%s", line.c_str());
            }
        }
    }
    ImGui::EndChild();
}

// MDL3 deployment + bridge_config.lua form. Toolbar: 保存.
void DesktopUI::render_sources_bridge() {
    Palette pal = palette_for(is_dark_);
    const char* save_lbl = "保存##bridge";
    same_line_right(button_width(save_lbl));
    if (primary_button(save_lbl, pal, dp(kBtnH))) {
        bridge_draft_.profile = bridge_profile_;
        std::string err;
        if (write_bridge_config(engine_.bridge_dir(), bridge_draft_, err)) {
            reload_bridge_diag();
            show_toast("已写入 bridge_config.lua，重启游戏生效");
        } else {
            show_toast("写入失败：" + err, true);
        }
    }
    gap(dp(16));

    float w = std::min(dp(kFormMaxW), ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("BridgeFormWrap", ImVec2(w, 0));

    bool deployed = diag_.mdl3.has_hd2data_source;
    ImVec4 dep_dot = deployed ? pal.ok : pal.warn;
    draw_kv_row("桥 Mod", deployed ? "已部署" : "未部署", pal, dpi_scale_, deployed ? &pal.ink : &pal.warn, &dep_dot);
    draw_kv_row("MDL3", diag_.mdl3.mdl3_root, pal, dpi_scale_, &pal.ink2);
    draw_kv_row("Mods", diag_.mdl3.mods_dir, pal, dpi_scale_, &pal.ink2, nullptr, true);
    gap(dp(10));

    float bh = dp(kBtnH);
    if (!diag_.mdl3.local_addon_src.empty()) {
        if (secondary_button(diag_.mdl3.mod_deployed ? "更新" : "部署", pal, bh)) {
            std::string err;
            if (deploy_mdl3_mod(utf8_to_wide(diag_.mdl3.local_addon_src), utf8_to_wide(diag_.mdl3.mods_dir), err)) {
                engine_.refresh_mdl3_env();
                reload_bridge_diag();
                show_toast("已部署 hd2coyote，重启游戏生效");
            } else {
                show_toast("部署失败：" + err, true);
            }
        }
        ImGui::SameLine();
    }
    if (diag_.mdl3.mod_deployed) {
        if (ghost_button("撤销", pal, bh, &pal.danger)) open_undeploy_modal_ = true;
        ImGui::SameLine();
    }
    if (ghost_button("重新检测", pal, bh)) {
        engine_.refresh_mdl3_env();
        reload_bridge_diag();
    }
    gap(dp(20));

    static const char* kModes[] = {"safe", "net", "recon", "live"};
    int mi = 0;
    for (int i = 0; i < 4; ++i) if (bridge_draft_.mode == kModes[i]) mi = i;
    if (row_segmented("档位", "bmode", kModes, 4, mi, pal, dpi_scale_)) bridge_draft_.mode = kModes[mi];
    row_sep(pal);

    float cw = dp(160.0f);
    static const char* kSrc[] = {"auto", "hd2data", "direct"};
    int si = 0;
    for (int i = 0; i < 3; ++i) if (bridge_draft_.source == kSrc[i]) si = i;
    if (row_segmented("数据源", "bsrc", kSrc, 3, si, pal, dpi_scale_)) bridge_draft_.source = kSrc[si];
    row_sep(pal);

    static const char* kTr[] = {"auto", "file", "udp"};
    int ti = 0;
    for (int i = 0; i < 3; ++i) if (bridge_draft_.transport == kTr[i]) ti = i;
    if (row_segmented("传输", "btr", kTr, 3, ti, pal, dpi_scale_)) bridge_draft_.transport = kTr[ti];
    row_sep(pal);

    bool udp_dis = (bridge_draft_.transport == "file");
    if (udp_dis) ImGui::BeginDisabled();
    row("UDP 端口", cw, pal);
    ImGui::InputInt("##bport", &bridge_draft_.port, 0, 0);
    bridge_draft_.port = std::clamp(bridge_draft_.port, 1024, 65535);
    row_sep(pal);
    if (udp_dis) ImGui::EndDisabled();

    row("采样间隔", cw, pal);
    drag_d("##bint", bridge_draft_.interval, 0.005f, 0.02, 5.0, "%.2f s");
    row_sep(pal);
    row("Profile", cw, pal);
    ImGui::InputTextWithHint("##bprof", "default", bridge_profile_, sizeof(bridge_profile_));
    ImGui::EndChild();
}

// HUD hp bar region picker. Toolbar: 保存.
void DesktopUI::render_sources_vision() {
    Palette pal = palette_for(is_dark_);
    const char* save_lbl = "保存##vision";
    same_line_right(button_width(save_lbl));
    if (primary_button(save_lbl, pal, dp(kBtnH))) {
        draft_.vision.hp_bar = Box{vision_box_[0], vision_box_[1], vision_box_[2], vision_box_[3]};
        draft_.vision.brightness = safe_clamp((double)vision_bright_, 0.0, 255.0, draft_.vision.brightness);
        commit_config_section([&](AppConfig& c) { c.vision = draft_.vision; }, false);
        show_toast("已保存血条区域");
    }
    gap(dp(16));

    float w = std::min(dp(kFormMaxW), ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("VisionWrap", ImVec2(w, 0));

    auto start_picker = [&](int delay_sec) {
        if (picking_region_.exchange(true)) return;
        if (picker_thread_.joinable()) picker_thread_.join();
        picker_cancel_.store(false);
        pick_countdown_end_.store(delay_sec > 0 ? monotonic_now() + (double)delay_sec : 0.0);
        picker_thread_ = std::thread([this, delay_sec]() {
            if (delay_sec > 0) {
                int rem_ms = delay_sec * 1000;
                while (rem_ms > 0 && !picker_cancel_.load()) { Sleep(50); rem_ms -= 50; }
            }
            pick_countdown_end_.store(0.0);
            if (picker_cancel_.load()) { picking_region_.store(false); return; }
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

    float cw = dp(260.0f);
    row("区域", cw, pal);
    ImGui::InputInt4("##vbox", vision_box_);
    row_sep(pal);
    row("亮度阈值", cw, pal);
    ImGui::SliderFloat("##vbright", &vision_bright_, 0.0f, 255.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    vision_bright_ = (float)safe_clamp((double)vision_bright_, 0.0, 255.0, 165.0);
    row_sep(pal);
    gap(dp(10));

    float bh = dp(kBtnH);
    bool busy = picking_region_.load();
    if (busy) ImGui::BeginDisabled();
    if (secondary_button("3 秒后框选", pal, bh)) start_picker(3);
    ImGui::SameLine();
    if (ghost_button("立即框选", pal, bh)) start_picker(0);
    if (busy) ImGui::EndDisabled();
    ImGui::SameLine();
    if (ghost_button("采样", pal, bh)) {
        Box b{vision_box_[0], vision_box_[1], vision_box_[2], vision_box_[3]};
        double hp = 0.0;
        if (SourceManager::sample_hp_bar_gdi(b, vision_bright_, hp)) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "HP %.1f%%", hp * 100.0);
            vision_test_msg_ = buf;
        } else {
            vision_test_msg_ = "采样失败";
        }
    }

    double rem = pick_countdown_end_.load() - monotonic_now();
    ImGui::SameLine(0, dp(16));
    ImGui::AlignTextToFramePadding();
    if (busy && rem > 0.0) ImGui::TextColored(pal.warn, "%.1f s", rem);
    else if (busy) ImGui::TextColored(pal.muted, "Esc 取消");
    else if (!vision_test_msg_.empty()) ImGui::TextColored(pal.ink2, "%s", vision_test_msg_.c_str());
    ImGui::EndChild();
}

// ================================================================== system
void DesktopUI::render_system(const EngineSnapshot& snap, bool& dark_mode_out) {
    Palette pal = palette_for(is_dark_);
    static const char* kSubs[] = {"诊断", "设置"};
    draw_segmented("sys_sub", kSubs, 2, system_subtab_, pal, dpi_scale_);
    if (system_subtab_ == 0) render_system_diag(snap);
    else render_system_settings(snap, dark_mode_out);
}

// Bridge facts on top, then one log viewer with a source switch. Toolbar: 刷新.
void DesktopUI::render_system_diag(const EngineSnapshot& snap) {
    Palette pal = palette_for(is_dark_);
    if (monotonic_now() - last_diag_refresh_ > 3.0) reload_bridge_diag();

    const char* ref_lbl = "刷新";
    same_line_right(button_width(ref_lbl));
    if (ghost_button(ref_lbl, pal, dp(kBtnH))) reload_bridge_diag();
    gap(dp(16));

    float w = ImGui::GetContentRegionAvail().x;
    float kv_w = std::min(dp(kFormMaxW), w);
    ImGui::BeginChild("DiagFacts", ImVec2(kv_w, dp(32.0f) * 3.0f + dp(4.0f)), 0, ImGuiWindowFlags_NoScrollbar);
    draw_kv_row("档位", diag_.parsed.mode + " · " + diag_.parsed.source, pal, dpi_scale_);
    draw_kv_row("桥 Mod", diag_.mdl3.has_hd2data_source ? "已部署" : "未部署", pal, dpi_scale_,
                diag_.mdl3.has_hd2data_source ? &pal.ink : &pal.warn);
    draw_kv_row("状态", diag_.status_text.empty() ? "—" : diag_.status_text, pal, dpi_scale_, nullptr, nullptr, true);
    ImGui::EndChild();
    gap(dp(16));

    static const char* kLogs[] = {"事件", "桥日志", "桌面日志", "bridge_state.json"};
    draw_segmented("diag_log", kLogs, 4, diag_log_idx_, pal, dpi_scale_);
    gap(dp(8));
    text_box("LogBox", 0.0f, pal, dpi_scale_, [&]() {
        switch (diag_log_idx_) {
            case 0:
                for (size_t i = 0; i < std::min<size_t>(snap.recent_events.size(), 80); ++i) {
                    ImGui::TextUnformatted(snap.recent_events[i].c_str());
                }
                break;
            case 1:
                for (const auto& l : diag_.log_tail) ImGui::TextUnformatted(l.c_str());
                break;
            case 2:
                for (const auto& l : diag_.desktop_log_tail) ImGui::TextUnformatted(l.c_str());
                break;
            default:
                ImGui::TextWrapped("%s", diag_.bridge_state_preview.c_str());
                break;
        }
    });
}

// One column: theme, paths, version.
void DesktopUI::render_system_settings(const EngineSnapshot& snap, bool& dark_mode_out) {
    Palette pal = palette_for(is_dark_);
    gap(dp(16));
    float w = std::min(dp(kFormMaxW), ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("SysSettings", ImVec2(w, 0));

    static const char* kThemes[] = {"跟随系统", "浅色", "深色"};
    static const char* kThemeVals[] = {"system", "light", "dark"};
    int ti = (draft_.ui.theme == "light") ? 1 : (draft_.ui.theme == "dark" ? 2 : 0);
    if (row_segmented("主题", "theme", kThemes, 3, ti, pal, dpi_scale_)) {
        draft_.ui.theme = kThemeVals[ti];
        commit_config_section([&](AppConfig& c) { c.ui.theme = draft_.ui.theme; }, false);
        apply_theme(draft_.ui.theme, dark_mode_out);
    }
    row_sep(pal);
    draw_kv_row("配置文件", wide_to_utf8(engine_.config_path().filename().wstring()), pal, dpi_scale_, &pal.ink2);
    draw_kv_row("数据目录", wide_to_utf8(engine_.data_dir().wstring()), pal, dpi_scale_, &pal.ink2);
    draw_kv_row("桥接目录", wide_to_utf8(engine_.bridge_dir().wstring()), pal, dpi_scale_, &pal.ink2);
    draw_kv_row("版本", std::string("v") + APP_VERSION, pal, dpi_scale_);
    std::string lat = snap.checking_update ? "检查中…"
                    : (snap.update_result.checked ? snap.update_result.message : "—");
    draw_kv_row("最新", lat, pal, dpi_scale_,
                (snap.update_result.checked && snap.update_result.has_update) ? &pal.warn : nullptr);
    draw_kv_row("仓库", draft_.update.repo, pal, dpi_scale_, &pal.ink2, nullptr, true);
    gap(dp(12));

    float bh = dp(kBtnH);
    if (snap.checking_update) ImGui::BeginDisabled();
    if (secondary_button("检查更新", pal, bh)) engine_.trigger_update_check();
    if (snap.checking_update) ImGui::EndDisabled();
    if (!snap.update_result.release_url.empty()) {
        ImGui::SameLine();
        if (primary_button("打开发布页", pal, bh)) {
            const auto& u = snap.update_result.release_url;
            if (u.rfind("https://", 0) == 0) {
                ShellExecuteW(nullptr, L"open", utf8_to_wide(u).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                show_toast("拒绝打开非 HTTPS 链接", true);
            }
        }
    }
    ImGui::EndChild();
}

// ================================================================== root
void DesktopUI::render(bool& dark_mode_out) {
    apply_theme(draft_.ui.theme, dark_mode_out);
    Palette pal = palette_for(is_dark_);
    auto snap = engine_.snapshot();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##MainHost", nullptr, flags);
    ImGui::PopStyleVar();

    render_top_bar(snap);

    ImGui::SetCursorPosY(dp(kTopBarH) + 1.0f);
    render_sidebar();
    ImGui::SameLine(0, 1.0f);

    float toast_h = (monotonic_now() < toast_until_) ? dp(36.0f) : 0.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(dp(32), dp(24)));
    ImGui::BeginChild("MainContent", ImVec2(0, -toast_h), ImGuiChildFlags_AlwaysUseWindowPadding);
    switch (tab_) {
        case Tab::Overview: render_overview(snap); break;
        case Tab::Device:   render_device(snap); break;
        case Tab::Rules:    render_rules(snap); break;
        case Tab::Sources:  render_sources(snap); break;
        case Tab::System:   render_system(snap, dark_mode_out); break;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    if (toast_h > 0.0f) {
        ImVec2 tp(vp->Pos.x + dp(kSideW) + 1.0f, vp->Pos.y + vp->Size.y - toast_h);
        ImVec2 te(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(tp, te, u32(pal.surface));
        dl->AddLine(tp, ImVec2(te.x, tp.y), u32(toast_err_ ? pal.danger : pal.border_strong), 1.0f);
        ImVec2 tsz = ImGui::CalcTextSize(toast_msg_.c_str());
        dl->AddText(ImVec2(tp.x + dp(32), tp.y + (toast_h - tsz.y) * 0.5f),
                    u32(toast_err_ ? pal.danger : pal.ink), toast_msg_.c_str());
    }

    // ---- Confirmation modals (only for actions with physical or irreversible effect)
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(dp(20), dp(18)));
    float bh = dp(kBtnH);

    if (open_arm_modal_) { ImGui::OpenPopup("武装"); open_arm_modal_ = false; }
    if (ImGui::BeginPopupModal("武装", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("游戏事件将按上限 %.0f%% / %d 输出电刺激。", snap.safety_max_pct, snap.safety_max_absolute);
        gap(dp(10));
        if (secondary_button("取消##arm", pal, bh)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (primary_button("武装##arm", pal, bh)) {
            engine_.arm();
            show_toast("已武装");
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (open_test_modal_) { ImGui::OpenPopup("测试脉冲"); open_test_modal_ = false; }
    if (ImGui::BeginPopupModal("测试脉冲", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%.1f%% · %.0f ms · %s", pending_test_pct_, pending_test_ms_, pending_test_wave_.c_str());
        gap(dp(10));
        if (secondary_button("取消##test", pal, bh)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (primary_button("发送##test", pal, bh)) {
            std::string err;
            if (engine_.test_pulse(pending_test_pct_, pending_test_ms_, pending_test_wave_, err)) {
                show_toast("已发送测试脉冲");
            } else {
                show_toast(err, true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (open_undeploy_modal_) { ImGui::OpenPopup("撤销部署"); open_undeploy_modal_ = false; }
    if (ImGui::BeginPopupModal("撤销部署", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("移除 %s\\hd2coyote", diag_.mdl3.mods_dir.c_str());
        gap(dp(10));
        if (secondary_button("取消##undeploy", pal, bh)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (danger_button("移除##undeploy", pal, bh)) {
            std::string err;
            if (undeploy_mdl3_mod(utf8_to_wide(diag_.mdl3.mods_dir), err)) {
                engine_.refresh_mdl3_env();
                reload_bridge_diag();
                show_toast("已撤销部署，重启游戏生效");
            } else {
                show_toast(err, true);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::PopStyleVar();
    ImGui::End();
}

} // namespace hd2
