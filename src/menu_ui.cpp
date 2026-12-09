#include "menu_ui.h"
#include "presets.h"
#include "ue4_bridge.h"
#include "imgui.h"
#include <cmath>
#include <cstdio>

static char g_newPresetName[64] = "My Custom Aura";

static ImU32 ToCol(const float rgb[3], float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], alpha));
}

// Procedural animated sneak-peek aura preview (no character model needed)
static void DrawAuraPreview(const AuraPreset& p, float t) {
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float w = (avail.x > 180.0f) ? avail.x : 180.0f;
    float h = 190.0f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Dark arena backdrop
    dl->AddRectFilledMultiColor(
        pos, ImVec2(pos.x + w, pos.y + h),
        IM_COL32(10, 12, 22, 255), IM_COL32(10, 12, 22, 255),
        IM_COL32(18, 22, 38, 255), IM_COL32(18, 22, 38, 255));
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h), IM_COL32(255, 196, 56, 120), 6.0f);

    float cx = pos.x + w * 0.5f;
    float baseY = pos.y + h * 0.86f;
    float sizeMul = (p.size == AuraSize::Small) ? 0.72f : (p.size == AuraSize::Big ? 1.18f : 0.98f);
    float radX = 48.0f * sizeMul;
    float flameH = 122.0f * sizeMul;

    // Soft outer halo rings
    for (int r = 4; r >= 1; --r) {
        float frac = r / 4.0f;
        float pulse = 1.0f + 0.06f * std::sin(t * 7.0f + r);
        dl->AddCircleFilled(
            ImVec2(cx, baseY - flameH * 0.38f),
            radX * (0.75f + frac * 0.85f) * pulse,
            ToCol(p.outerRgb, 0.08f * p.intensity));
    }

    // Layered animated aura tongues (Classic = smooth ki waves, Flame = sharper roaring tongues)
    int tongues = (p.style == AuraStyle::Flame) ? 14 : 9;
    for (int i = 0; i < tongues; ++i) {
        float fi = static_cast<float>(i) / static_cast<float>(tongues - 1); // 0..1
        float offset = (fi - 0.5f) * 2.0f; // -1..1
        float phase = t * (p.style == AuraStyle::Flame ? 8.5f : 5.0f) + i * 1.17f;
        float sway = std::sin(phase) * (p.style == AuraStyle::Flame ? 11.0f : 6.0f);
        float tipH = flameH * (1.0f - std::fabs(offset) * 0.42f) * (0.86f + 0.16f * std::sin(phase * 1.3f));

        ImVec2 pLeft (cx + offset * radX - 16.0f * sizeMul, baseY);
        ImVec2 pRight(cx + offset * radX + 16.0f * sizeMul, baseY);
        ImVec2 pTip  (cx + offset * radX * 0.65f + sway, baseY - tipH);

        dl->AddTriangleFilled(pLeft, pRight, pTip, ToCol(p.outerRgb, 0.24f * (p.intensity > 1.0f ? 1.0f : p.intensity)));
    }

    // Bright inner core tongues
    for (int i = 0; i < 6; ++i) {
        float fi = static_cast<float>(i) / 5.0f;
        float offset = (fi - 0.5f) * 1.2f;
        float phase = t * 9.5f + i * 1.7f;
        float tipH = flameH * 0.68f * (1.0f - std::fabs(offset) * 0.35f) * (0.88f + 0.14f * std::cos(phase));
        ImVec2 pLeft (cx + offset * radX * 0.55f - 10.0f * sizeMul, baseY);
        ImVec2 pRight(cx + offset * radX * 0.55f + 10.0f * sizeMul, baseY);
        ImVec2 pTip  (cx + offset * radX * 0.35f + std::sin(phase) * 5.0f, baseY - tipH);
        dl->AddTriangleFilled(pLeft, pRight, pTip, ToCol(p.coreRgb, 0.48f));
    }

    // Rising ki sparks / particles
    for (int s = 0; s < 18; ++s) {
        float life = std::fmod(t * (0.65f + (s % 5) * 0.15f) + s * 0.29f, 1.0f);
        float sx = cx + std::sin(s * 2.3f + life * 4.0f) * radX * 1.15f;
        float sy = baseY - life * flameH * 1.18f;
        float alpha = (1.0f - life) * 0.85f;
        float r = (1.5f + (s % 3) * 1.1f) * (1.0f - life * 0.4f);
        dl->AddCircleFilled(ImVec2(sx, sy), r, ToCol((s % 2 == 0) ? p.coreRgb : p.outerRgb, alpha));
    }

    // Ground energy ring
    dl->AddEllipse(ImVec2(cx, baseY + 2.0f), ImVec2(radX * 1.05f, 8.0f), ToCol(p.outerRgb, 0.65f), 0.0f, 32, 2.0f);

    // Corner label
    const char* styleTxt = (p.style == AuraStyle::Flame) ? "FLAME" : "CLASSIC";
    const char* sizeTxt  = (p.size == AuraSize::Small) ? "SMALL" : (p.size == AuraSize::Big ? "BIG" : "BOTH");
    char badge[96];
    std::snprintf(badge, sizeof(badge), "%s  |  %s%s", styleTxt, sizeTxt, p.isRainbow ? "  |  RAINBOW" : "");
    dl->AddText(ImVec2(pos.x + 10.0f, pos.y + 8.0f), IM_COL32(255, 224, 130, 230), badge);

    ImGui::Dummy(ImVec2(w, h));
}

namespace MenuUI {

void ApplyTheme() {
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding    = 8.0f;
    st.FrameRounding     = 5.0f;
    st.TabRounding       = 5.0f;
    st.GrabRounding      = 4.0f;
    st.WindowPadding     = ImVec2(14, 12);
    st.ItemSpacing       = ImVec2(8, 7);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.06f, 0.07f, 0.11f, 0.94f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.10f, 0.11f, 0.17f, 1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.85f, 0.45f, 0.06f, 1.00f);
    c[ImGuiCol_Tab]              = ImVec4(0.14f, 0.16f, 0.24f, 1.00f);
    c[ImGuiCol_TabHovered]       = ImVec4(0.92f, 0.56f, 0.10f, 1.00f);
    c[ImGuiCol_TabActive]        = ImVec4(0.85f, 0.46f, 0.08f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.20f, 0.24f, 0.34f, 1.00f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.92f, 0.56f, 0.10f, 1.00f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.78f, 0.38f, 0.04f, 1.00f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.12f, 0.14f, 0.20f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.95f, 0.62f, 0.12f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(1.00f, 0.72f, 0.18f, 1.00f);
}

void Render(float totalTimeSec) {
    // 10-second startup toast banner so you instantly know the menu loaded
    if (!g_modState.menuOpen) {
        if (totalTimeSec < 10.0f) {
            ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.78f);
            ImGuiWindowFlags tf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
            if (ImGui::Begin("##KakarotToast", nullptr, tf)) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f), "Kakarot Mod Menu Hub Ready");
                ImGui::SameLine();
                ImGui::Text("| Press INSERT or F1 (or LB+RB+Back)");
            }
            ImGui::End();
        }
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(820, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("DBZ: Kakarot Mod Menu Hub  (INSERT / F1  or  LB+RB+Back)", &g_modState.menuOpen)) {
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabBar("MainHubTabs")) {

        // ==================== TAB 1: AURA STUDIO ====================
        if (ImGui::BeginTabItem("Aura Studio")) {
            ImGui::Columns(2, "AuraCols", true);
            ImGui::SetColumnWidth(0, 320.0f);

            // Character / Form Slot Selector
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "1. Target Character / Form Slot");
            if (ImGui::BeginCombo("##SlotCombo", g_modState.slots[g_modState.selectedSlot].label.c_str())) {
                for (int i = 0; i < static_cast<int>(g_modState.slots.size()); ++i) {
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
            ImGui::TextDisabled("Asset: %s", curSlot.ueAssetPrefix.c_str());
            if (curSlot.assignedPreset < 0) {
                ImGui::TextColored(ImVec4(0.6f, 0.9f, 0.6f, 1.0f), "Active: ~mods Default");
            } else {
                ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Active: %s",
                    g_modState.presets[curSlot.assignedPreset].name.c_str());
            }

            if (ImGui::Button("Reset Slot to ~mods Default", ImVec2(-1, 0))) {
                curSlot.assignedPreset = -1;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Reset ALL Slots to ~mods Defaults", ImVec2(-1, 0))) {
                for (auto& sl : g_modState.slots) sl.assignedPreset = -1;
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

            // Right Column: Live Sneak-Peek Preview + Editor + Save New
            ImGui::NextColumn();
            AuraPreset& active = g_modState.presets[g_modState.selectedPreset];

            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Live Sneak-Peek: %s", active.name.c_str());
            DrawAuraPreview(active, totalTimeSec);

            if (ImGui::Button("Apply to Selected Character Slot", ImVec2(-1, 28))) {
                curSlot.assignedPreset = g_modState.selectedPreset;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            if (ImGui::Button("Apply to ALL Active Player Auras (Current Fight)", ImVec2(-1, 28))) {
                for (auto& sl : g_modState.slots) sl.assignedPreset = g_modState.selectedPreset;
                g_modState.SaveCustomPresets("KakarotModMenu_presets.txt");
            }
            const auto& uest = UE4Bridge::GetStatus();
            ImGui::TextDisabled("Live UE4 Aura Modules Patched: %d  (GObj:%s GName:%s)",
                uest.lastAuraHits, uest.gObjectsAddr ? "OK" : "--", uest.gNamesAddr ? "OK" : "--");

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "Customize Colors, Style & Rainbow");

            int styleInt = static_cast<int>(active.style);
            if (ImGui::RadioButton("Classic", &styleInt, 0)) active.style = AuraStyle::Classic;
            ImGui::SameLine();
            if (ImGui::RadioButton("Flame", &styleInt, 1))   active.style = AuraStyle::Flame;

            ImGui::SameLine(0.0f, 24.0f);
            int sizeInt = static_cast<int>(active.size);
            if (ImGui::RadioButton("Small", &sizeInt, 0)) active.size = AuraSize::Small;
            ImGui::SameLine();
            if (ImGui::RadioButton("Big",   &sizeInt, 1)) active.size = AuraSize::Big;
            ImGui::SameLine();
            if (ImGui::RadioButton("Both",  &sizeInt, 2)) active.size = AuraSize::Both;

            ImGui::Checkbox("Rainbow Nonstop Color Cycle", &active.isRainbow);
            if (active.isRainbow) {
                ImGui::SliderFloat("Rainbow Speed", &active.rainbowSpd, 0.05f, 2.00f, "%.2fx");
            } else {
                ImGui::ColorEdit3("Inner Core RGB", active.coreRgb);
                ImGui::ColorEdit3("Outer Glow RGB", active.outerRgb);
            }
            ImGui::SliderFloat("Glow Intensity", &active.intensity, 0.40f, 2.50f, "%.2f");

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
            ImGui::TextWrapped("Note: Once you dump your v2.10 Scout Log from the next tab, we will lock in your exact AWorldSettings::TimeDilation and UAnimInstance::Montage_Play offsets so these drive the engine live.");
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
