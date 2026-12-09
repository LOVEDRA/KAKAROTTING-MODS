#include "menu_ui.h"
#include "presets.h"
#include "ue4_bridge.h"
#include "imgui.h"
#include <cmath>
#include <cstdio>

static char g_newPresetName[64] = "My Custom Aura";
static bool g_wasMenuOpen = false;

static ImU32 ToCol(const float rgb[3], float alpha) {
    float a = (alpha > 1.0f) ? 1.0f : ((alpha < 0.0f) ? 0.0f : alpha);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], a));
}

static void DrawAuraPreview(const AuraPreset& p, float t) {
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float w = (avail.x > 180.0f) ? avail.x : 180.0f;
    float h = 185.0f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilledMultiColor(
        pos, ImVec2(pos.x + w, pos.y + h),
        IM_COL32(10, 12, 22, 255), IM_COL32(10, 12, 22, 255),
        IM_COL32(18, 22, 38, 255), IM_COL32(18, 22, 38, 255));
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(255, 196, 56, 120), 6.0f);

    float cx = pos.x + w * 0.5f;
    float baseY = pos.y + h * 0.86f;
    float sizeMul = ((p.size == AuraSize::Small) ? 0.72f : (p.size == AuraSize::Big ? 1.18f : 0.98f)) * (0.7f + 0.3f * p.auraScale);
    float radX = 48.0f * sizeMul;
    float flameH = 118.0f * sizeMul;
    float glowVis = (p.intensity > 3.0f) ? 1.0f : (p.intensity / 3.0f);
    float flameVis = (p.flameIntensity > 3.0f) ? 1.0f : (p.flameIntensity / 3.0f);

    // Outer halo rings
    for (int r = 4; r >= 1; --r) {
        float frac = r / 4.0f;
        float pulse = 1.0f + 0.06f * std::sin(t * 7.0f + r);
        dl->AddCircleFilled(
            ImVec2(cx, baseY - flameH * 0.38f),
            radX * (0.75f + frac * 0.85f) * pulse,
            ToCol(p.outerRgb, 0.14f * (glowVis + flameVis) * 0.5f));
    }

    // Classic ki wave layer
    if (p.style == AuraStyle::Classic || p.style == AuraStyle::Both) {
        for (int i = 0; i < 9; ++i) {
            float fi = static_cast<float>(i) / 8.0f;
            float offset = (fi - 0.5f) * 2.0f;
            float phase = t * 5.0f + i * 1.17f;
            float sway = std::sin(phase) * 6.0f;
            float tipH = flameH * (1.0f - std::fabs(offset) * 0.42f) * (0.86f + 0.14f * std::sin(phase * 1.2f));
            ImVec2 pL(cx + offset * radX - 18.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 18.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.65f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.outerRgb, 0.28f * glowVis));
        }
    }

    // Base-game Flame tongue layer
    if (p.style == AuraStyle::Flame || p.style == AuraStyle::Both) {
        for (int i = 0; i < 14; ++i) {
            float fi = static_cast<float>(i) / 13.0f;
            float offset = (fi - 0.5f) * 2.1f;
            float phase = t * 9.0f + i * 1.37f;
            float sway = std::sin(phase) * 12.0f;
            float tipH = flameH * 1.08f * (1.0f - std::fabs(offset) * 0.38f) * (0.84f + 0.18f * std::sin(phase * 1.4f));
            ImVec2 pL(cx + offset * radX - 11.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 11.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.60f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.outerRgb, 0.34f * flameVis));
        }
    }

    // Bright inner core
    for (int i = 0; i < 6; ++i) {
        float fi = static_cast<float>(i) / 5.0f;
        float offset = (fi - 0.5f) * 1.2f;
        float phase = t * 9.5f + i * 1.7f;
        float tipH = flameH * 0.68f * (1.0f - std::fabs(offset) * 0.35f) * (0.88f + 0.14f * std::cos(phase));
        ImVec2 pL(cx + offset * radX * 0.55f - 10.0f * sizeMul, baseY);
        ImVec2 pR(cx + offset * radX * 0.55f + 10.0f * sizeMul, baseY);
        ImVec2 pT(cx + offset * radX * 0.35f + std::sin(phase) * 5.0f, baseY - tipH);
        dl->AddTriangleFilled(pL, pR, pT, ToCol(p.coreRgb, 0.55f));
    }

    // Rising ki sparks
    for (int s = 0; s < 18; ++s) {
        float life = std::fmod(t * (0.65f + (s % 5) * 0.15f) + s * 0.29f, 1.0f);
        float sx = cx + std::sin(s * 2.3f + life * 4.0f) * radX * 1.15f;
        float sy = baseY - life * flameH * 1.18f;
        float alpha = (1.0f - life) * 0.85f;
        float r = (1.5f + (s % 3) * 1.1f) * (1.0f - life * 0.4f);
        dl->AddCircleFilled(ImVec2(sx, sy), r, ToCol((s % 2 == 0) ? p.coreRgb : p.outerRgb, alpha));
    }

    dl->AddEllipse(ImVec2(cx, baseY + 2.0f), ImVec2(radX * 1.05f, 8.0f), ToCol(p.outerRgb, 0.65f), 0.0f, 32, 2.0f);

    const char* styleTxt = (p.style == AuraStyle::Flame) ? "FLAME (DEFAULT)" : (p.style == AuraStyle::Classic ? "CLASSIC" : "BOTH (CLASSIC + FLAME)");
    char badge[112];
    std::snprintf(badge, sizeof(badge), "%s%s", styleTxt, p.isRainbow ? "  |  RAINBOW" : "");
    dl->AddText(ImVec2(pos.x + 10.0f, pos.y + 8.0f), IM_COL32(255, 224, 130, 235), badge);

    ImGui::Dummy(ImVec2(w, h));
}

namespace MenuUI {

void ApplyTheme() {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 8.0f;
    st.FrameRounding  = 5.0f;
    st.TabRounding    = 5.0f;
    st.GrabRounding   = 4.0f;
    st.WindowPadding  = ImVec2(14, 12);
    st.ItemSpacing    = ImVec2(8, 7);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]      = ImVec4(0.06f, 0.07f, 0.11f, 0.94f);
    c[ImGuiCol_TitleBg]       = ImVec4(0.10f, 0.11f, 0.17f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.85f, 0.45f, 0.06f, 1.00f);
    c[ImGuiCol_Tab]           = ImVec4(0.14f, 0.16f, 0.24f, 1.00f);
    c[ImGuiCol_TabHovered]    = ImVec4(0.92f, 0.56f, 0.10f, 1.00f);
    c[ImGuiCol_TabActive]     = ImVec4(0.85f, 0.46f, 0.08f, 1.00f);
    c[ImGuiCol_Button]        = ImVec4(0.20f, 0.24f, 0.34f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.92f, 0.56f, 0.10f, 1.00f);
    c[ImGuiCol_ButtonActive]  = ImVec4(0.78f, 0.38f, 0.04f, 1.00f);
    c[ImGuiCol_FrameBg]       = ImVec4(0.12f, 0.14f, 0.20f, 1.00f);
    c[ImGuiCol_SliderGrab]    = ImVec4(0.95f, 0.62f, 0.12f, 1.00f);
    c[ImGuiCol_CheckMark]     = ImVec4(1.00f, 0.72f, 0.18f, 1.00f);
}

void Render(float totalTimeSec) {
    if (!g_modState.menuOpen) {
        g_wasMenuOpen = false;
        if (totalTimeSec < 10.0f) {
            ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.78f);
            ImGuiWindowFlags tf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
            if (ImGui::Begin("##KakarotToast", nullptr, tf)) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f), "Kakarot Mod Menu Hub v6.1");
                ImGui::SameLine();
                ImGui::Text("| INSERT / F1 or LB+RB+Back");
            }
            ImGui::End();
        }
        return;
    }

    // Auto-pick the currently played character ONCE when opening the menu!
    if (!g_wasMenuOpen) {
        g_wasMenuOpen = true;
        if (!g_modState.detectedCharCode.empty()) {
            for (int i = 0; i < static_cast<int>(g_modState.slots.size()); ++i) {
                if (!g_modState.slots[i].charCode.empty() &&
                    g_modState.detectedCharCode.find(g_modState.slots[i].charCode) != std::string::npos) {
                    g_modState.selectedSlot = i;
                    if (g_modState.slots[i].assignedPreset >= 0) {
                        g_modState.selectedPreset = g_modState.slots[i].assignedPreset;
                    }
                    break;
                }
            }
        }
    }

    ImGui::SetNextWindowSize(ImVec2(860, 620), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("DBZ: Kakarot Mod Menu Hub v6.1  (INSERT / F1  or  LB+RB+Back)", &g_modState.menuOpen)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(ImVec4(0.45f, 0.92f, 1.0f, 1.0f), "Detected Character: %s", g_modState.detectedCharName.c_str());

    if (ImGui::BeginTabBar("MainHubTabs")) {

        // ==================== TAB 1: AURA STUDIO ====================
        if (ImGui::BeginTabItem("Aura Studio")) {
            ImGui::Columns(2, "AuraCols", true);
            ImGui::SetColumnWidth(0, 330.0f);

            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "1. Form or Specific Character");
            if (ImGui::BeginCombo("##SlotCombo", g_modState.slots[g_modState.selectedSlot].label.c_str())) {
                bool drewDivider = false;
                for (int i = 0; i < static_cast<int>(g_modState.slots.size()); ++i) {
                    if (!drewDivider && !g_modState.slots[i].charCode.empty()) {
                        drewDivider = true;
                        ImGui::Separator();
                        ImGui::TextDisabled("--- Specific Characters ---");
                    }
                    bool sel = (i == g_modState.selectedSlot);
                    if (ImGui::Selectable(g_modState.slots[i].label.c_str(), sel)) {
                        g_modState.selectedSlot = i;
                        if (g_modState.slots[i].assignedPreset >= 0) {
                            g_modState.selectedPreset = g_modState.slots[i].assignedPreset;
                        }
                    }
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            TargetSlot& curSlot = g_modState.slots[g_modState.selectedSlot];
            ImGui::TextDisabled("Target: %s%s", curSlot.ueAssetPrefix.c_str(),
                curSlot.charCode.empty() ? "" : (" (" + curSlot.charCode + ")").c_str());
            if (curSlot.assignedPreset < 0) {
                ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "Active: ~mods Default");
            } else {
                ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Active: %s",
                    g_modState.presets[curSlot.assignedPreset].name.c_str());
            }

            if (ImGui::Button("Reset Slot to ~mods Default", ImVec2(-1, 0))) {
                curSlot.assignedPreset = -1;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Reset ALL Slots to ~mods Defaults", ImVec2(-1, 0))) {
                for (auto& sl : g_modState.slots) sl.assignedPreset = -1;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "2. Aura Presets");
            ImGui::BeginChild("PresetListBox", ImVec2(0, -10), true);
            for (int i = 0; i < static_cast<int>(g_modState.presets.size()); ++i) {
                const auto& pr = g_modState.presets[i];
                ImGui::PushID(i);
                ImVec4 swatch(pr.outerRgb[0], pr.outerRgb[1], pr.outerRgb[2], 1.0f);
                ImGui::ColorButton("##sw", swatch, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(14, 14));
                ImGui::SameLine();
                bool isSel = (i == g_modState.selectedPreset);
                if (ImGui::Selectable(pr.name.c_str(), isSel)) {
                    g_modState.selectedPreset = i;
                }
                ImGui::PopID();
            }
            ImGui::EndChild();

            // Right Column
            ImGui::NextColumn();
            AuraPreset& active = g_modState.presets[g_modState.selectedPreset];

            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Live Sneak-Peek: %s", active.name.c_str());
            DrawAuraPreview(active, totalTimeSec);

            if (ImGui::Button("Apply to Selected Slot / Character", ImVec2(-1, 28))) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Apply to ALL Active Player Auras", ImVec2(-1, 26))) {
                for (auto& sl : g_modState.slots) {
                    if (sl.charCode.empty()) sl.assignedPreset = g_modState.selectedPreset;
                }
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            const auto& uest = UE4Bridge::GetStatus();
            ImGui::TextDisabled("Live Patched Modules/Mats: %d  (GObj:%s GName:%s)",
                uest.lastAuraHits, uest.gObjectsAddr ? "OK" : "--", uest.gNamesAddr ? "OK" : "--");

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Style, Glow Intensity (up to 5.0) & Rainbow");

            int styleInt = static_cast<int>(active.style);
            if (ImGui::RadioButton("Classic", &styleInt, 0)) active.style = AuraStyle::Classic;
            ImGui::SameLine();
            if (ImGui::RadioButton("Flame (Default)", &styleInt, 1)) active.style = AuraStyle::Flame;
            ImGui::SameLine();
            if (ImGui::RadioButton("Both (Classic + Flame)", &styleInt, 2)) active.style = AuraStyle::Both;

            ImGui::Checkbox("Rainbow Nonstop Color Cycle", &active.isRainbow);
            if (active.isRainbow) {
                ImGui::SliderFloat("Rainbow Speed", &active.rainbowSpd, 0.05f, 2.50f, "%.2fx");
            } else {
                ImGui::ColorEdit3("Inner Core RGB", active.coreRgb);
                ImGui::ColorEdit3("Outer Glow RGB", active.outerRgb);
            }

            if (active.style == AuraStyle::Both) {
                ImGui::SliderFloat("Classic Glow Intensity", &active.intensity, 0.20f, 5.00f, "%.2f");
                ImGui::SliderFloat("Flame Glow Intensity",   &active.flameIntensity, 0.20f, 5.00f, "%.2f");
            } else if (active.style == AuraStyle::Flame) {
                ImGui::SliderFloat("Flame Glow Intensity",   &active.flameIntensity, 0.20f, 5.00f, "%.2f");
                active.intensity = active.flameIntensity;
            } else {
                ImGui::SliderFloat("Classic Glow Intensity", &active.intensity, 0.20f, 5.00f, "%.2f");
                active.flameIntensity = active.intensity;
            }
            ImGui::SliderFloat("Aura Size Scale", &active.auraScale, 0.50f, 2.50f, "%.2fx");

            ImGui::Spacing();
            ImGui::InputText("New Preset Name", g_newPresetName, sizeof(g_newPresetName));
            if (ImGui::Button("Save New Preset", ImVec2(-1, 0))) {
                AuraPreset copy = active;
                copy.name = (g_newPresetName[0] != '\0') ? g_newPresetName : "Custom Aura";
                copy.isCustom = true;
                g_modState.presets.push_back(copy);
                g_modState.selectedPreset = static_cast<int>(g_modState.presets.size()) - 1;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }

            ImGui::Columns(1);
            ImGui::EndTabItem();
        }

        // ==================== TAB 2: COMBAT & SLOW-MO ====================
        if (ImGui::BeginTabItem("Combat & Slow-Mo")) {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "HUD-Style Toggleable Slow Motion");
            ImGui::Checkbox("Enable Slow-Mo (Hotkey: F2)", &g_modState.slowMoEnabled);
            ImGui::SliderFloat("Slow-Mo Speed", &g_modState.slowMoScale, 0.10f, 1.00f, "%.2fx");

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Combo & Move Speed Tuning");
            ImGui::SliderFloat("Combo Play-Rate Multiplier", &g_modState.comboSpeedScale, 0.50f, 2.50f, "%.2fx");
            ImGui::EndTabItem();
        }

        // ==================== TAB 3: UE4 SCOUT & LOG ====================
        if (ImGui::BeginTabItem("UE4 Scout & Offsets")) {
            const auto& st = UE4Bridge::GetStatus();
            ImGui::Text("Status: %s", st.statusMsg.c_str());
            ImGui::Spacing();
            ImGui::Text("Module Base : 0x%llX", static_cast<unsigned long long>(st.moduleBase));
            ImGui::Text("GWorld      : 0x%llX", static_cast<unsigned long long>(st.gWorldAddr));
            ImGui::Text("GUObjectArr : 0x%llX", static_cast<unsigned long long>(st.gObjectsAddr));
            ImGui::Text("GNames      : 0x%llX", static_cast<unsigned long long>(st.gNamesAddr));
            ImGui::Spacing();
            if (ImGui::Button("Dump Live Pointers to KakarotModMenu_scout.log", ImVec2(-1, 32))) {
                UE4Bridge::DumpScoutLog("KakarotModMenu_scout.log");
            }
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();
}

} // namespace MenuUI
