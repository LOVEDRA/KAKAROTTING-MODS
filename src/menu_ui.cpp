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
    float h = 148.0f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilledMultiColor(
        pos, ImVec2(pos.x + w, pos.y + h),
        IM_COL32(10, 12, 22, 255), IM_COL32(10, 12, 22, 255),
        IM_COL32(18, 22, 38, 255), IM_COL32(18, 22, 38, 255));
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(255, 196, 56, 120), 6.0f);

    float cx = pos.x + w * 0.5f;
    float baseY = pos.y + h * 0.86f;
    float sizeMul = 0.74f + 0.26f * p.auraScale;
    float radX = 42.0f * sizeMul;
    float flameH = 96.0f * sizeMul;
    float glowVis = (p.intensity > 3.0f) ? 1.0f : (p.intensity / 3.0f);
    float flameVis = (p.flameIntensity > 3.0f) ? 1.0f : (p.flameIntensity / 3.0f);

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
            ImVec2 pL(cx + offset * radX - 16.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 16.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.65f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.outerRgb, 0.30f * glowVis));
        }
        for (int i = 0; i < 5; ++i) {
            float fi = static_cast<float>(i) / 4.0f;
            float offset = (fi - 0.5f) * 1.1f;
            float tipH = flameH * 0.62f * (1.0f - std::fabs(offset) * 0.35f);
            ImVec2 pL(cx + offset * radX * 0.50f - 8.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX * 0.50f + 8.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.30f, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(p.coreRgb, 0.48f * glowVis));
        }
    }

    if (p.style == AuraStyle::Flame || p.style == AuraStyle::Both) {
        const float* fOuter = g_modState.liveFire.enabled ? g_modState.liveFire.outerRgb : p.flameOuterRgb;
        const float* fCore  = g_modState.liveFire.enabled ? g_modState.liveFire.coreRgb  : p.flameCoreRgb;
        for (int i = 0; i < 16; ++i) {
            float fi = static_cast<float>(i) / 15.0f;
            float offset = (fi - 0.5f) * 2.15f;
            float phase = t * 10.5f + i * 1.43f;
            float sway = std::sin(phase) * 12.0f;
            float tipH = flameH * 1.10f * (1.0f - std::fabs(offset) * 0.36f) * (0.82f + 0.20f * std::sin(phase * 1.5f));
            ImVec2 pL(cx + offset * radX - 9.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX + 9.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.58f + sway, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(fOuter, 0.36f * flameVis));
        }
        for (int i = 0; i < 7; ++i) {
            float fi = static_cast<float>(i) / 6.0f;
            float offset = (fi - 0.5f) * 1.2f;
            float phase = t * 11.0f + i * 1.7f;
            float tipH = flameH * 0.68f * (1.0f - std::fabs(offset) * 0.35f) * (0.88f + 0.14f * std::cos(phase));
            ImVec2 pL(cx + offset * radX * 0.52f - 7.0f * sizeMul, baseY);
            ImVec2 pR(cx + offset * radX * 0.52f + 7.0f * sizeMul, baseY);
            ImVec2 pT(cx + offset * radX * 0.32f + std::sin(phase) * 6.0f, baseY - tipH);
            dl->AddTriangleFilled(pL, pR, pT, ToCol(fCore, 0.52f * flameVis));
        }
    }

    const float* sparkCol  = (p.style == AuraStyle::Flame) ? p.flameOuterRgb : p.outerRgb;
    const float* sparkCore = (p.style == AuraStyle::Flame) ? p.flameCoreRgb  : p.coreRgb;
    for (int s = 0; s < 16; ++s) {
        float life = std::fmod(t * (0.65f + (s % 5) * 0.15f) + s * 0.29f, 1.0f);
        float sx = cx + std::sin(s * 2.3f + life * 4.0f) * radX * 1.15f;
        float sy = baseY - life * flameH * 1.18f;
        float alpha = (1.0f - life) * 0.85f;
        float r = (1.5f + (s % 3) * 1.1f) * (1.0f - life * 0.4f);
        dl->AddCircleFilled(ImVec2(sx, sy), r, ToCol((s % 2 == 0) ? sparkCore : sparkCol, alpha));
    }

    dl->AddEllipse(ImVec2(cx, baseY + 2.0f), ImVec2(radX * 1.05f, 8.0f), ToCol(sparkCol, 0.65f), 0.0f, 32, 2.0f);

    const char* styleTxt = (p.style == AuraStyle::Flame) ? "SURGE / FIRE ONLY" : (p.style == AuraStyle::Classic ? "CLASSIC ONLY" : "BOTH (CLASSIC + FIRE)");
    char badge[128];
    std::snprintf(badge, sizeof(badge), "%s%s%s", styleTxt,
        p.colorShiftMode > 0 ? " | SHIFT" : "",
        (g_modState.liveFire.enabled || g_modState.liveFire.spawnOnEnemy) ? " | LIVE FIRE" : "");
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
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f), "Kakarot Mod Menu Hub v9.2");
                ImGui::SameLine();
                ImGui::Text("| INSERT / F1 | R3 = Slow-Mo | Parry + Vanish + Surge + 10x Barrage");
            }
            ImGui::End();
        }
        return;
    }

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

    ImGui::SetNextWindowSize(ImVec2(960, 740), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("DBZ: Kakarot Mod Menu Hub v9.2  (INSERT / F1  |  R3 = Slow-Mo)", &g_modState.menuOpen)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(ImVec4(0.45f, 0.92f, 1.0f, 1.0f), "Detected Character: %s", g_modState.detectedCharName.c_str());

    if (ImGui::BeginTabBar("MainHubTabs")) {

        // ==================== TAB 1: AURA STUDIO ====================
        if (ImGui::BeginTabItem("Aura Studio")) {
            ImGui::Columns(2, "AuraCols", true);
            ImGui::SetColumnWidth(0, 345.0f);

            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "1. Select Character or Form");
            if (ImGui::BeginCombo("##SlotCombo", g_modState.slots[g_modState.selectedSlot].label.c_str())) {
                SlotCategory lastCat = static_cast<SlotCategory>(-1);
                for (int i = 0; i < static_cast<int>(g_modState.slots.size()); ++i) {
                    if (g_modState.slots[i].category != lastCat) {
                        lastCat = g_modState.slots[i].category;
                        if (i > 0) ImGui::Separator();
                        const char* hdr = "--- Heroes ---";
                        if (lastCat == SlotCategory::Form)    hdr = "--- Transformations / Forms ---";
                        if (lastCat == SlotCategory::Villain) hdr = "--- Villains & Bosses ---";
                        if (lastCat == SlotCategory::Surge)   hdr = "--- Surge / Fire Aura ---";
                        ImGui::TextDisabled("%s", hdr);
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
            ImGui::TextDisabled("Classic: %s%s", curSlot.ueAssetPrefix.c_str(),
                curSlot.charCode.empty() ? "" : (" [" + curSlot.charCode + "]").c_str());
            if (curSlot.assignedPreset < 0) {
                ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "Saved Preset: ~mods Default");
            } else {
                ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Saved Preset: %s",
                    g_modState.presets[curSlot.assignedPreset].name.c_str());
            }

            if (ImGui::Button("Reset THIS Character/Form to Default", ImVec2(-1, 0))) {
                curSlot.assignedPreset = -1;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Reset ALL Saved Characters...", ImVec2(-1, 0))) {
                ImGui::OpenPopup("ConfirmResetAll");
            }
            if (ImGui::BeginPopupModal("ConfirmResetAll", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("Reset ALL characters & forms back to ~mods defaults?");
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
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "2. Color Presets (Assign to Selected)");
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

            // === LIVE DUAL-AURA FIRE SPAWNER (Independent Player vs Boss/Enemy Toggles!) ===
            if (ImGui::CollapsingHeader("Live Fire Aura Spawner (Independent Player & Boss/Enemy Toggles)", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f), "Fire Status: %s", g_modState.liveFire.liveStatus.c_str());
                if (ImGui::Checkbox("Player Fire Aura (Toggle On/Off)", &g_modState.liveFire.enabled)) {
                    g_modState.liveFire.dirtyRespawn = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Boss / Locked-On Enemy Fire Aura (Independent)", &g_modState.liveFire.spawnOnEnemy)) {
                    g_modState.liveFire.dirtyRespawn = true;
                }
                const char* fireStyles[] = {
                    "Dragon Flame (Intense Fire - Like a Dragon)",
                    "ACA Super Saiyan Surge Fire",
                    "Ambient Phase01 Fire (Ultra Instinct Style)",
                    "Super Saiyan God Flame",
                    "Base Heat Flame",
                    "SSGSS Blue Surge Fire",
                    "Kaioken Crimson Surge Fire"
                };
                if (ImGui::Combo("Fire Aura Style", &g_modState.liveFire.styleIndex, fireStyles, 7)) {
                    g_modState.liveFire.dirtyRespawn = true;
                }
                ImGui::Checkbox("Sync Fire Color with Color-Shift Effect Below", &g_modState.liveFire.syncColorShift);
                if (!g_modState.liveFire.syncColorShift) {
                    ImGui::ColorEdit3("Fire Inner RGB", g_modState.liveFire.coreRgb);
                    ImGui::ColorEdit3("Fire Outer RGB", g_modState.liveFire.outerRgb);
                }
                ImGui::SliderFloat("Fire Glow Intensity", &g_modState.liveFire.intensity, 0.20f, 5.00f, "%.2f");
                if (ImGui::SliderFloat("Fire Size Scale", &g_modState.liveFire.scale, 0.50f, 2.00f, "%.2fx")) {
                    g_modState.liveFire.dirtyRespawn = true;
                }
                if (ImGui::Button("1-Click: Ultra Instinct Pure White Fire", ImVec2(270, 0))) {
                    g_modState.liveFire.enabled = true;
                    g_modState.liveFire.syncColorShift = false;
                    g_modState.liveFire.coreRgb[0] = 0.96f; g_modState.liveFire.coreRgb[1] = 0.98f; g_modState.liveFire.coreRgb[2] = 1.00f;
                    g_modState.liveFire.outerRgb[0] = 0.62f; g_modState.liveFire.outerRgb[1] = 0.82f; g_modState.liveFire.outerRgb[2] = 1.00f;
                    g_modState.liveFire.intensity = 2.20f;
                    g_modState.liveFire.dirtyRespawn = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Respawn Fire Now", ImVec2(140, 0))) {
                    g_modState.liveFire.dirtyRespawn = true;
                }
            }

            ImGui::Spacing();
            if (ImGui::Button("Save & Apply ONLY to Selected Character/Form", ImVec2(-1, 28))) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            ImGui::Checkbox("Live-Update Selected Character While Moving Sliders", &g_modState.liveEditSlot);

            const auto& uest = UE4Bridge::GetStatus();
            ImGui::TextDisabled("Live Patched Modules/Mats: %d  (GObj:%s GName:%s)",
                uest.lastAuraHits, uest.gObjectsAddr ? "OK" : "--", uest.gNamesAddr ? "OK" : "--");

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Charge / Surge Aura Customization");

            bool edited = false;
            int styleInt = static_cast<int>(active.style);
            if (ImGui::RadioButton("Classic Only", &styleInt, 0)) { active.style = AuraStyle::Classic; edited = true; }
            ImGui::SameLine();
            if (ImGui::RadioButton("Surge / Fire Only", &styleInt, 1)) { active.style = AuraStyle::Flame; edited = true; }
            ImGui::SameLine();
            if (ImGui::RadioButton("Both (Classic + Surge)", &styleInt, 2)) { active.style = AuraStyle::Both; edited = true; }

            const char* shiftModes[] = {
                "Off (Static Colors)",
                "Rainbow Nonstop Cycle",
                "Custom: Whole Shift (All Together)",
                "Custom: Inner -> Outer Wave",
                "Custom: Outer -> Inner Wave",
                "Custom: Pulse / Breathe Shift"
            };
            if (ImGui::Combo("Color-Shifting Effect", &active.colorShiftMode, shiftModes, 6)) {
                active.isRainbow = (active.colorShiftMode > 0);
                edited = true;
            }
            if (active.colorShiftMode > 0) {
                if (ImGui::SliderFloat("Shift Speed", &active.rainbowSpd, 0.05f, 2.50f, "%.2fx")) edited = true;
                if (active.colorShiftMode >= 2) {
                    if (ImGui::SliderInt("Custom Color Count", &active.customStopCount, 2, 4)) edited = true;
                    for (int ci = 0; ci < active.customStopCount; ++ci) {
                        char lbl[32];
                        std::snprintf(lbl, sizeof(lbl), "Shift Color %d", ci + 1);
                        if (ImGui::ColorEdit3(lbl, active.customStops[ci])) edited = true;
                    }
                }
            } else {
                if (active.style == AuraStyle::Classic || active.style == AuraStyle::Both) {
                    if (ImGui::ColorEdit3("Classic Inner RGB", active.coreRgb)) edited = true;
                    if (ImGui::ColorEdit3("Classic Outer RGB", active.outerRgb)) edited = true;
                }
                if (active.style == AuraStyle::Flame || active.style == AuraStyle::Both) {
                    if (ImGui::ColorEdit3("Surge Inner RGB", active.flameCoreRgb)) edited = true;
                    if (ImGui::ColorEdit3("Surge Outer RGB", active.flameOuterRgb)) edited = true;
                }
            }

            if (active.style == AuraStyle::Classic || active.style == AuraStyle::Both) {
                if (ImGui::SliderFloat("Classic Glow Intensity", &active.intensity, 0.20f, 5.00f, "%.2f")) edited = true;
            }
            if (active.style == AuraStyle::Flame || active.style == AuraStyle::Both) {
                if (ImGui::SliderFloat("Surge Glow Intensity", &active.flameIntensity, 0.20f, 5.00f, "%.2f")) edited = true;
            }
            if (ImGui::SliderFloat("Aura Size Scale (Reversible)", &active.auraScale, 0.50f, 2.00f, "%.2fx")) edited = true;

            if (edited && g_modState.liveEditSlot && curSlot.assignedPreset != g_modState.selectedPreset) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.cacheDirty = true;
            }

            ImGui::Spacing();
            ImGui::InputText("New Preset Name", g_newPresetName, sizeof(g_newPresetName));
            if (ImGui::Button("Save New Preset & Assign to Selected Character", ImVec2(-1, 0))) {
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

        // ==================== TAB 2: COMBAT, PARRY, SURGE & BARRAGE ====================
        if (ImGui::BeginTabItem("Combat, Parry & Overdrive")) {

            // 1. FULL-KI -> SURGE & EXTENDED/PERMANENT SURGE
            if (ImGui::CollapsingHeader("Full-Ki -> Surge Bar Charge & Extended / Permanent Surge", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::TextColored(ImVec4(0.45f, 0.95f, 1.0f, 1.0f), "Surge Gauge: %s", g_modState.surge.gaugeStatus.c_str());
                ImGui::Checkbox("Hold Ki Charge (Y / Triangle) Builds Surge Bar", &g_modState.surge.fullKiToSurge);
                if (g_modState.surge.fullKiToSurge) {
                    ImGui::SliderFloat("Surge Charge Speed (units/sec)", &g_modState.surge.surgeChargeRate, 5.0f, 60.0f, "%.1f");
                }
                ImGui::Checkbox("Extended Surge Duration (Slower Drain)", &g_modState.surge.extendedSurge);
                if (g_modState.surge.extendedSurge && !g_modState.surge.permanentSurge) {
                    ImGui::SliderFloat("Surge Duration Multiplier", &g_modState.surge.surgeDurationMul, 1.00f, 10.00f, "%.1fx");
                }
                ImGui::Checkbox("Permanent Surge (Freeze Surge Bar While Active)", &g_modState.surge.permanentSurge);
            }

            // 2. INSTANT Z-VANISH / FLASH-STEP RECOVERY
            if (ImGui::CollapsingHeader("Instant Z-Vanish / Flash-Step Recovery (ATCharacterMoveParam)", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("Enable Instant Z-Vanish / Flash-Step Tweaks", &g_modState.vanish.enabled);
                if (g_modState.vanish.enabled) {
                    ImGui::SliderFloat("Step / Vanish Recovery Reduction", &g_modState.vanish.recoveryCutPct, 0.0f, 95.0f, "%.0f%%");
                    ImGui::SliderFloat("Step / Vanish Dash Speed", &g_modState.vanish.vanishSpeedMult, 1.00f, 2.50f, "%.2fx");
                    ImGui::TextDisabled("Cuts BattleStepStartWaitTime (+0x2CC) & BattleStepEndWaitTime (+0x2D4) for rapid anime vanish chains!");
                }
            }

            // 3. DEDICATED-BUTTON 1x -> 10x KI BLAST BARRAGE
            if (ImGui::CollapsingHeader("Dedicated-Button 1x -> 10x Ki Blast Barrage (Zero Melee Lag)", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("Enable 1x -> 10x Ki Blast Barrage Ramp", &g_modState.kiBarrage.enabled);
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "Live Ramp: %.2fx  (Ki Montages: %d)",
                    g_modState.kiBarrage.currentMult, g_modState.kiBarrage.cachedKiCount);
                if (g_modState.kiBarrage.enabled) {
                    const char* combos[] = {
                        "LB / L1 + Square (X)  [Recommended w/ Like a Dragon]",
                        "LT / L2 + Square (X)",
                        "RT / R2 + Square (X)"
                    };
                    ImGui::Combo("Barrage Trigger Combo", &g_modState.kiBarrage.triggerCombo, combos, 3);
                    ImGui::SliderFloat("Max Barrage Speed", &g_modState.kiBarrage.maxSpeedMult, 2.0f, 10.0f, "%.1fx");
                    ImGui::SliderFloat("Ramp-Up Time (1x -> Max)", &g_modState.kiBarrage.rampTimeSec, 0.40f, 4.00f, "%.2fs");
                }
            }

            // 4. TRUE ENEMY HP MULTIPLIER & BREAK MULTIPLIER
            if (ImGui::CollapsingHeader("True Enemy HP Multiplier & Stun / Break Multiplier", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::SliderFloat("True Enemy HP Multiplier (Full Player Damage!)", &g_modState.enemyHpMult, 1.00f, 20.00f, "%.1fx");
                ImGui::TextDisabled("Scales enemy Max + Current HP once per battle (Scaled Enemies This Session: %d). Your damage numbers stay 100%% full!",
                    g_modState.scaledEnemyCount);
                ImGui::SliderFloat("Player Break / Stun Damage Multiplier", &g_modState.breakDamageMult, 0.50f, 10.00f, "%.2fx");
                if (ImGui::Button("Reset Enemy HP & Break to 1.0x", ImVec2(240, 0))) {
                    g_modState.enemyHpMult = 1.00f;
                    g_modState.breakDamageMult = 1.00f;
                }
            }

            // 5. NATIVE PERFECT BLOCK / PARRY
            if (ImGui::CollapsingHeader("Perfect Block / Parry System (Native MomentAvoid - Grab & Unblockable Safe)")) {
                ImGui::Checkbox("Enable Perfect Block / Parry", &g_modState.parry.enabled);
                ImGui::TextDisabled("Active Guard States Patched: %d  |  %s",
                    g_modState.parry.patchedGuardCount,
                    (g_modState.parry.activeSlowMoLeft > 0.0f) ? "PARRY SLOW-MO ACTIVE!" :
                    (g_modState.parry.activeStunLeft   > 0.0f) ? "PARRY STUN-COUNTER BOOST ACTIVE!" : "Ready");
                if (g_modState.parry.enabled) {
                    ImGui::SliderFloat("Parry Timing Window (sec)",     &g_modState.parry.parryWindowSec,   0.10f, 0.50f, "%.2fs");
                    ImGui::Checkbox("Trigger Slow-Mo Burst on Parry",   &g_modState.parry.parrySlowMo);
                    if (g_modState.parry.parrySlowMo) {
                        ImGui::SliderFloat("Parry World Slow-Mo Speed", &g_modState.parry.parrySlowMoScale, 0.10f, 0.60f, "%.2fx");
                        ImGui::SliderFloat("Parry Your Counter Speed",  &g_modState.parry.parryPlayerSpeed, 1.00f, 3.00f, "%.2fx");
                        ImGui::SliderFloat("Parry Slow-Mo Duration",    &g_modState.parry.parrySlowMoDur,   0.20f, 1.20f, "%.2fs");
                    }
                    ImGui::SliderFloat("Parry Counter Stun / Break Boost", &g_modState.parry.parryStunMult, 1.00f, 10.00f, "%.2fx");
                }
            }

            // 6. SPLIT SLOW-MO & COMBAT SPEEDS
            if (ImGui::CollapsingHeader("Split-Second Slow-Mo (R3 / F2) & Combat / Movement Speeds")) {
                ImGui::Checkbox("Slow-Mo Active Now", &g_modState.slowMoEnabled);
                ImGui::SameLine();
                ImGui::Checkbox("R3 Click Toggles Slow-Mo", &g_modState.r3SlowMoToggle);
                ImGui::SliderFloat("World / Enemy Slow-Mo Speed", &g_modState.slowMoScale, 0.10f, 1.00f, "%.2fx");
                ImGui::SliderFloat("Your Speed During Slow-Mo",   &g_modState.slowMoPlayerScale, 0.25f, 3.00f, "%.2fx");
                if (ImGui::Button("Pure Reaction Slow-Mo", ImVec2(190, 0))) {
                    g_modState.slowMoScale = 0.35f; g_modState.slowMoPlayerScale = 1.00f;
                }
                ImGui::SameLine();
                if (ImGui::Button("Ultra Instinct (Fast Player)", ImVec2(220, 0))) {
                    g_modState.slowMoScale = 0.35f; g_modState.slowMoPlayerScale = 2.60f;
                }
                ImGui::Separator();
                ImGui::SliderFloat("Combo Attack Speed",       &g_modState.comboSpeedScale, 0.50f, 2.50f, "%.2fx");
                ImGui::SliderFloat("Dodge / Flash-Step Speed", &g_modState.dodgeSpeedScale, 0.50f, 2.50f, "%.2fx");
                ImGui::SliderFloat("General Movement / Fly",   &g_modState.moveSpeedScale,  0.50f, 2.50f, "%.2fx");
                if (ImGui::Button("Reset All Speeds to 1.00x", ImVec2(210, 0))) {
                    g_modState.comboSpeedScale = 1.00f;
                    g_modState.dodgeSpeedScale = 1.00f;
                    g_modState.moveSpeedScale  = 1.00f;
                }
            }

            ImGui::EndTabItem();
        }

        // ==================== TAB 3: OUTFIT COLOR STUDIO ====================
        if (ImGui::BeginTabItem("Outfit Studio")) {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Live Character Attire / Gi / Armor Color Changer");
            ImGui::TextDisabled("Safely tints character clothing materials (AmbientDFctor / AmbientDFctor2) while skipping eyes/head/mouth.");

            const char* charFilters[] = {
                "Active Player (Auto-Detected)",
                "Goku (cpl001)",
                "Piccolo (cpl011)",
                "Vegeta (cpl003)",
                "Gohan (cpl002)",
                "Future Trunks (cpl028)",
                "All Loaded Fighters"
            };
            ImGui::Combo("Target Character", &g_modState.outfit.charFilterIdx, charFilters, 7);

            if (ImGui::Button("Reset All Outfits to Vanilla Colors", ImVec2(280, 28))) {
                for (int i = 0; i < 6; ++i) g_modState.outfit.parts[i].enabled = false;
                g_modState.outfit.resetRequested = true;
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const char* partNames[6] = {
                "Top / Gi / Body",
                "Pants / Lower Gi",
                "Belt / Obi / Wristbands",
                "Undershirt / Cape / Cloth",
                "Boots / Shoes",
                "Turban / Hair / Accessories"
            };

            for (int i = 0; i < 6; ++i) {
                ImGui::PushID(i);
                OutfitPartConfig& pt = g_modState.outfit.parts[i];
                ImGui::Checkbox(partNames[i], &pt.enabled);
                if (pt.enabled) {
                    ImGui::Indent(20.0f);
                    ImGui::ColorEdit3("Tint Color", pt.rgb);
                    ImGui::SliderFloat("Brightness", &pt.brightness, 0.15f, 2.50f, "%.2fx");
                    ImGui::Unindent(20.0f);
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }

        // ==================== TAB 4: UE4 SCOUT & OFFSETS ====================
        if (ImGui::BeginTabItem("UE4 Scout & Offsets")) {
            const auto& st = UE4Bridge::GetStatus();
            ImGui::Text("Status: %s", st.statusMsg.c_str());
            ImGui::Spacing();
            ImGui::Text("Module Base : 0x%llX", static_cast<unsigned long long>(st.moduleBase));
            ImGui::Text("GWorld      : 0x%llX", static_cast<unsigned long long>(st.gWorldAddr));
            ImGui::Text("GUObjectArr : 0x%llX", static_cast<unsigned long long>(st.gObjectsAddr));
            ImGui::Text("GNames      : 0x%llX", static_cast<unsigned long long>(st.gNamesAddr));
            ImGui::Spacing();
            if (ImGui::Button("Quick Scout Log (KakarotModMenu_scout.log)", ImVec2(-1, 28))) {
                UE4Bridge::DumpScoutLog("KakarotModMenu_scout.log");
            }
            ImGui::Spacing();
            if (ImGui::Button("DEEP COMBAT COMPONENT DUMP (KakarotModMenu_COMPONENTS_scout.log)", ImVec2(-1, 30))) {
                UE4Bridge::DumpScoutLog("KakarotModMenu_COMPONENTS_scout.log");
            }
            ImGui::Spacing();
            if (ImGui::Button("DUMP LIVE BATTLE GAUGE MEMORY (KakarotModMenu_GAUGES_scout.log)", ImVec2(-1, 34))) {
                UE4Bridge::DumpScoutLog("KakarotModMenu_GAUGES_scout.log");
            }
            ImGui::TextDisabled("Use DUMP LIVE BATTLE GAUGE MEMORY if Surge or Enemy HP ever needs exact offset fine-tuning!");
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();
}

} // namespace MenuUI
