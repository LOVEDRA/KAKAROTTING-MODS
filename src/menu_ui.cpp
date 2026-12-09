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
    float h = 175.0f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilledMultiColor(
        pos, ImVec2(pos.x + w, pos.y + h),
        IM_COL32(10, 12, 22, 255), IM_COL32(10, 12, 22, 255),
        IM_COL32(18, 22, 38, 255), IM_COL32(18, 22, 38, 255));
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(255, 196, 56, 120), 6.0f);

    float cx = pos.x + w * 0.5f;
    float baseY = pos.y + h * 0.86f;
    float sizeMul = 0.72f + 0.28f * p.auraScale;
    float radX = 46.0f * sizeMul;
    float flameH = 112.0f * sizeMul;
    float glowVis = (p.intensity > 3.0f) ? 1.0f : (p.intensity / 3.0f);
    float flameVis = (p.flameIntensity > 3.0f) ? 1.0f : (p.flameIntensity / 3.0f);

    // Classic DBZ Charge Aura layer
    if (p.style == AuraStyle::Classic || p.style == AuraStyle::Both) {
        for (int r = 3; r >= 1; --r) {
            float frac = r / 3.0f;
            float pulse = 1.0f + 0.05f * std::sin(t * 7.0f + r);
            dl->AddCircleFilled(
                ImVec2(cx, baseY - flameH * 0.36f),
                radX * (0.72f + frac * 0.78f) * pulse,
                ToCol(p.outerRgb, 0.14f * glowVis));
        }
        for (int i = 0; i < 9; ++i) {
            float fi = static_cast<float>(i) / 8.0f;
            float offset = (fi - 0.5f) * 2.0f;
            float phase = t * 5.0f + i * 1.17f;
            float sway = std::sin(phase) * 6.0f;
            float tipH = flameH * (1.0f - std::fabs(offset) * 0.42f) * (0.86f + 0.14f * std::sin(phase * 1.2f));
            ImVec2 pL(cx + offset * radX - 18.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 18.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.65f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.outerRgb, 0.30f * glowVis));
        }
        for (int i = 0; i < 5; ++i) {
            float fi = static_cast<float>(i) / 4.0f;
            float offset = (fi - 0.5f) * 1.1f;
            float tipH = flameH * 0.62f * (1.0f - std::fabs(offset) * 0.35f);
            ImVec2 pL(cx + offset * radX * 0.50f - 9.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX * 0.50f + 9.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.30f, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.coreRgb, 0.48f * glowVis));
        }
    }

    // Fire / Flame Aura layer (rising colored fire tongues like Surge / Unblockable Rage!)
    if (p.style == AuraStyle::Flame || p.style == AuraStyle::Both) {
        for (int i = 0; i < 16; ++i) {
            float fi = static_cast<float>(i) / 15.0f;
            float offset = (fi - 0.5f) * 2.15f;
            float phase = t * 10.5f + i * 1.43f;
            float sway = std::sin(phase) * 13.0f;
            float tipH = flameH * 1.10f * (1.0f - std::fabs(offset) * 0.36f) * (0.82f + 0.20f * std::sin(phase * 1.5f));
            ImVec2 pL(cx + offset * radX - 10.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 10.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.58f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.flameOuterRgb, 0.36f * flameVis));
        }
        for (int i = 0; i < 7; ++i) {
            float fi = static_cast<float>(i) / 6.0f;
            float offset = (fi - 0.5f) * 1.2f;
            float phase = t * 11.0f + i * 1.7f;
            float tipH = flameH * 0.68f * (1.0f - std::fabs(offset) * 0.35f) * (0.88f + 0.14f * std::cos(phase));
            ImVec2 pL(cx + offset * radX * 0.52f - 8.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX * 0.52f + 8.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.32f + std::sin(phase) * 6.0f, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.flameCoreRgb, 0.52f * flameVis));
        }
    }

    // Rising ki sparks
    const float* sparkCol = (p.style == AuraStyle::Flame) ? p.flameOuterRgb : p.outerRgb;
    const float* sparkCore = (p.style == AuraStyle::Flame) ? p.flameCoreRgb : p.coreRgb;
    for (int s = 0; s < 16; ++s) {
        float life = std::fmod(t * (0.65f + (s % 5) * 0.15f) + s * 0.29f, 1.0f);
        float sx = cx + std::sin(s * 2.3f + life * 4.0f) * radX * 1.15f;
        float sy = baseY - life * flameH * 1.18f;
        float alpha = (1.0f - life) * 0.85f;
        float r = (1.5f + (s % 3) * 1.1f) * (1.0f - life * 0.4f);
        dl->AddCircleFilled(ImVec2(sx, sy), r, ToCol((s % 2 == 0) ? sparkCore : sparkCol, alpha));
    }

    dl->AddEllipse(ImVec2(cx, baseY + 2.0f), ImVec2(radX * 1.05f, 8.0f), ToCol(sparkCol, 0.65f), 0.0f, 32, 2.0f);

    const char* styleTxt = (p.style == AuraStyle::Flame) ? "FIRE AURA ONLY" : (p.style == AuraStyle::Classic ? "CLASSIC AURA ONLY" : "BOTH (CLASSIC + FIRE)");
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
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f), "Kakarot Mod Menu Hub v6.2");
                ImGui::SameLine();
                ImGui::Text("| INSERT / F1 or LB+RB+Back");
            }
            ImGui::End();
        }
        return;
    }

    // Optional auto-pick ONLY if detected character is valid (never blocks manual selection!)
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

    ImGui::SetNextWindowSize(ImVec2(880, 660), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("DBZ: Kakarot Mod Menu Hub v6.2  (INSERT / F1  or  LB+RB+Back)", &g_modState.menuOpen)) {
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
            ImGui::TextDisabled("Classic: %s", curSlot.ueAssetPrefix.c_str());
            ImGui::TextDisabled("Fire   : %s", curSlot.firePrefix.c_str());
            if (curSlot.assignedPreset < 0) {
                ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "Active: ~mods Default");
            } else {
                ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Active: %s",
                    g_modState.presets[curSlot.assignedPreset].name.c_str());
            }

            if (ImGui::Button("Reset THIS Slot to ~mods Default", ImVec2(-1, 0))) {
                curSlot.assignedPreset = -1;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Reset ALL Slots to ~mods Defaults", ImVec2(-1, 0))) {
                ImGui::OpenPopup("ConfirmResetAll");
            }
            if (ImGui::BeginPopupModal("ConfirmResetAll", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Reset ALL character & form aura slots back to ~mods defaults?");
                ImGui::Spacing();
                if (ImGui::Button("Yes, Reset All", ImVec2(140, 0))) {
                    for (auto& sl : g_modState.slots) sl.assignedPreset = -1;
                    g_modState.cacheDirty = true;
                    g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(100, 0))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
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

            if (ImGui::Button("Apply & Live-Update Selected Slot", ImVec2(-1, 28))) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            ImGui::Checkbox("Live-Update Selected Slot While Editing Sliders", &g_modState.liveEditSlot);

            if (ImGui::Button("Apply to ALL Slots (Requires Confirm)...", ImVec2(-1, 24))) {
                ImGui::OpenPopup("ConfirmApplyAll");
            }
            if (ImGui::BeginPopupModal("ConfirmApplyAll", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Apply '%s' to ALL Form Aura slots?", active.name.c_str());
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "Warning: This will overwrite Piccolo, SSJ, Kaioken, etc.");
                ImGui::Spacing();
                if (ImGui::Button("Yes, Apply to ALL", ImVec2(150, 0))) {
                    for (auto& sl : g_modState.slots) {
                        if (sl.charCode.empty()) sl.assignedPreset = g_modState.selectedPreset;
                    }
                    g_modState.cacheDirty = true;
                    g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(100, 0))) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }

            const auto& uest = UE4Bridge::GetStatus();
            ImGui::TextDisabled("Live Patched Modules/Mats: %d  (GObj:%s GName:%s)",
                uest.lastAuraHits, uest.gObjectsAddr ? "OK" : "--", uest.gNamesAddr ? "OK" : "--");

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Aura Layers: Classic Charge + Fire Aura");

            bool edited = false;
            int styleInt = static_cast<int>(active.style);
            if (ImGui::RadioButton("Classic Only", &styleInt, 0)) { active.style = AuraStyle::Classic; edited = true; }
            ImGui::SameLine();
            if (ImGui::RadioButton("Fire Aura Only", &styleInt, 1)) { active.style = AuraStyle::Flame; edited = true; }
            ImGui::SameLine();
            if (ImGui::RadioButton("Both (Classic + Fire)", &styleInt, 2)) { active.style = AuraStyle::Both; edited = true; }

            if (ImGui::Checkbox("Rainbow Nonstop Color Cycle", &active.isRainbow)) edited = true;
            if (active.isRainbow) {
                if (ImGui::SliderFloat("Rainbow Speed", &active.rainbowSpd, 0.05f, 2.50f, "%.2fx")) edited = true;
            } else {
                if (active.style == AuraStyle::Classic || active.style == AuraStyle::Both) {
                    if (ImGui::ColorEdit3("Classic Inner RGB", active.coreRgb)) edited = true;
                    if (ImGui::ColorEdit3("Classic Outer RGB", active.outerRgb)) edited = true;
                }
                if (active.style == AuraStyle::Flame || active.style == AuraStyle::Both) {
                    if (ImGui::ColorEdit3("Fire Inner RGB", active.flameCoreRgb)) edited = true;
                    if (ImGui::ColorEdit3("Fire Outer RGB", active.flameOuterRgb)) edited = true;
                }
            }

            if (active.style == AuraStyle::Classic || active.style == AuraStyle::Both) {
                if (ImGui::SliderFloat("Classic Glow Intensity", &active.intensity, 0.20f, 5.00f, "%.2f")) edited = true;
            }
            if (active.style == AuraStyle::Flame || active.style == AuraStyle::Both) {
                if (ImGui::SliderFloat("Fire Glow Intensity", &active.flameIntensity, 0.20f, 5.00f, "%.2f")) edited = true;
            }
            if (ImGui::SliderFloat("Aura Size Scale", &active.auraScale, 0.50f, 2.50f, "%.2fx")) edited = true;

            if (edited && g_modState.liveEditSlot) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
            }

            ImGui::Spacing();
            ImGui::InputText("New Preset Name", g_newPresetName, sizeof(g_newPresetName));
            if (ImGui::Button("Save New Preset & Apply to Selected Slot", ImVec2(-1, 0))) {
                AuraPreset copy = active;
                copy.name = (g_newPresetName[0] != '\0') ? g_newPresetName : "Custom Aura";
                copy.isCustom = true;
                g_modState.presets.push_back(copy);
                g_modState.selectedPreset = static_cast<int>(g_modState.presets.size()) - 1;
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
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
