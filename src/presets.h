#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>

enum class AuraStyle : int {
    Classic = 0,
    Flame   = 1,
    Both    = 2
};

enum class AuraSize : int {
    Small = 0,
    Big   = 1,
    Both  = 2
};

struct AuraPreset {
    std::string name;
    std::string assetTag;
    AuraStyle   style = AuraStyle::Both;
    AuraSize    size  = AuraSize::Both;
    float       coreRgb[3]     = { 1.0f, 1.0f, 1.0f };
    float       outerRgb[3]    = { 0.85f, 0.92f, 1.0f };
    float       intensity      = 1.35f; // Classic / Main Glow Intensity (up to 5.0!)
    float       flameIntensity = 1.35f; // Flame / HeatUp Glow Intensity (up to 5.0!)
    float       auraScale      = 1.00f; // Live size scale (0.5x - 2.5x)
    bool        isRainbow      = false;
    float       rainbowSpd     = 0.35f;
    bool        isCustom       = false;
};

struct TargetSlot {
    std::string label;
    std::string ueAssetPrefix; // Matches loaded UParticleSystem / MaterialInstance prefix
    std::string charCode;      // Non-empty for Specific Character slots (e.g. "cpl001" for Goku)
    int         assignedPreset = -1; // -1 = Keep ~mods default
};

struct ModState {
    bool  menuOpen        = false;
    bool  slowMoEnabled   = false;
    float slowMoScale     = 0.35f;
    float comboSpeedScale = 1.00f;
    int   selectedSlot    = 0;
    int   selectedPreset  = 0;
    bool  cacheDirty      = false;
    std::string detectedCharName = "None (Not in battle/world)";
    std::string detectedCharCode = "";

    std::vector<TargetSlot> slots;
    std::vector<AuraPreset> presets;

    void InitDefaults() {
        slots = {
            // === Form / Global Aura Slots ===
            { "Piccolo (Base)",              "PS_ACA_PBase",             "", -1 },
            { "Piccolo (Nail Fuse)",         "PS_ACA_Fuse",              "", -1 },
            { "Piccolo (True Namek)",        "PS_ACA_TrueFuse",          "", -1 },
            { "Base White (All Base)",       "PS_skill_cmn_charge_aura", "", -1 },
            { "Kaioken",                     "PS_ACA_Kaio",              "", -1 },
            { "Super Saiyan 1",              "PS_ACA_SuperS_",           "", -1 },
            { "Super Saiyan 2",              "PS_ACA_SuperS2",           "", -1 },
            { "Super Saiyan 3",              "PS_ACA_SuperS3",           "", -1 },
            { "Super Saiyan God",            "PS_ACA_SSGod",             "", -1 },
            { "SSGSS (Blue)",                "PS_ACA_SSGSS",             "", -1 },
            { "Gohan Potential Unleashed",   "PS_ACA_GoPower",           "", -1 },
            { "Bardock (SotWR)",             "PS_ACA_BarSpirit",         "", -1 },
            { "Rage / Villain Aura",         "PS_skill_cmn_phase01",     "", -1 },

            // === Specific Character Base/Active Overrides ===
            { "[Char] Goku (Base / Active)",         "PS_skill_cmn_charge_aura", "cpl001", -1 },
            { "[Char] Vegeta (Base / Active)",       "PS_skill_cmn_charge_aura", "cpl003", -1 },
            { "[Char] Gohan (Base / Active)",        "PS_skill_cmn_charge_aura", "cpl002", -1 },
            { "[Char] Piccolo (Base / Active)",      "PS_ACA_PBase",             "cpl011", -1 },
            { "[Char] Future Trunks (Base / Active)","PS_skill_cmn_charge_aura", "cpl028", -1 },
            { "[Char] Vegito (Base / Active)",       "PS_skill_cmn_charge_aura", "cpl043", -1 },
            { "[Char] Bardock (Base / Active)",      "PS_ACA_BarSpirit",         "cpl027", -1 },
            { "[Char] Krillin (Base / Active)",      "PS_skill_cmn_charge_aura", "cpl006", -1 },
            { "[Char] Frieza (Active)",              "PS_skill_cpl005",          "cpl005", -1 },
            { "[Char] Cell (Active)",                "PS_skill_cmn_phase01",     "cpl013", -1 },
            { "[Char] Majin Buu (Active)",           "PS_Skill_cpl037",          "cpl038", -1 }
        };

        presets = {
            { "Piccolo Emerald Green",       "PS_ACA_PBase",     AuraStyle::Both,    AuraSize::Both, {0.70f, 1.00f, 0.72f}, {0.10f, 0.90f, 0.28f}, 1.50f, 1.50f, 1.0f, false, 0.35f, false },
            { "Rainbow Nonstop Cycle",       "PS_ACA_Rainbow",   AuraStyle::Both,    AuraSize::Both, {1.00f, 0.30f, 0.30f}, {0.30f, 0.90f, 1.00f}, 1.80f, 1.80f, 1.0f, true,  0.45f, false },
            { "Base White (Default)",        "PS_skill_cmn",     AuraStyle::Both,    AuraSize::Both, {1.00f, 1.00f, 1.00f}, {0.82f, 0.90f, 1.00f}, 1.15f, 1.15f, 1.0f, false, 0.35f, false },
            { "True Namek Fusion (Classic)", "PS_ACA_TrueFuse",  AuraStyle::Classic, AuraSize::Both, {0.95f, 1.00f, 0.68f}, {0.42f, 0.96f, 0.25f}, 1.35f, 1.35f, 1.0f, false, 0.35f, false },
            { "True Namek Fusion (Flame)",   "PS_ACA_TrueFuse",  AuraStyle::Flame,   AuraSize::Both, {1.00f, 0.98f, 0.60f}, {0.32f, 0.95f, 0.22f}, 1.45f, 1.65f, 1.0f, false, 0.35f, false },
            { "Kaioken (Classic)",           "PS_ACA_Kaio",      AuraStyle::Classic, AuraSize::Both, {1.00f, 0.55f, 0.45f}, {0.95f, 0.08f, 0.12f}, 1.40f, 1.40f, 1.0f, false, 0.35f, false },
            { "Kaioken (Flame)",             "PS_ACA_Kaio",      AuraStyle::Flame,   AuraSize::Both, {1.00f, 0.48f, 0.32f}, {0.98f, 0.05f, 0.08f}, 1.50f, 1.75f, 1.0f, false, 0.35f, false },
            { "Gohan PU (Classic)",          "PS_ACA_GoPower",   AuraStyle::Classic, AuraSize::Both, {1.00f, 1.00f, 1.00f}, {0.72f, 0.86f, 1.00f}, 1.30f, 1.30f, 1.0f, false, 0.35f, false },
            { "Gohan PU (Flame)",            "PS_ACA_GoPower",   AuraStyle::Flame,   AuraSize::Both, {0.98f, 1.00f, 1.00f}, {0.65f, 0.82f, 1.00f}, 1.40f, 1.60f, 1.0f, false, 0.35f, false },
            { "Bardock SotWR (Classic)",     "PS_ACA_BarSpirit", AuraStyle::Classic, AuraSize::Both, {0.95f, 0.98f, 1.00f}, {0.38f, 0.78f, 1.00f}, 1.30f, 1.30f, 1.0f, false, 0.35f, false },
            { "Bardock SotWR (Flame)",       "PS_ACA_BarSpirit", AuraStyle::Flame,   AuraSize::Both, {0.92f, 0.96f, 1.00f}, {0.25f, 0.72f, 1.00f}, 1.42f, 1.62f, 1.0f, false, 0.35f, false },
            { "Super Saiyan 1 (Classic)",    "PS_ACA_SuperS_",   AuraStyle::Classic, AuraSize::Both, {1.00f, 0.98f, 0.65f}, {1.00f, 0.80f, 0.10f}, 1.35f, 1.35f, 1.0f, false, 0.35f, false },
            { "Super Saiyan 2 (Classic)",    "PS_ACA_SuperS2",   AuraStyle::Classic, AuraSize::Both, {1.00f, 0.98f, 0.75f}, {1.00f, 0.85f, 0.18f}, 1.45f, 1.45f, 1.0f, false, 0.35f, false },
            { "Super Saiyan 3 (Classic)",    "PS_ACA_SuperS3",   AuraStyle::Classic, AuraSize::Both, {1.00f, 0.96f, 0.60f}, {1.00f, 0.76f, 0.05f}, 1.50f, 1.50f, 1.0f, false, 0.35f, false },
            { "Super Saiyan 3 (Flame)",      "PS_ACA_SuperS3",   AuraStyle::Flame,   AuraSize::Both, {1.00f, 0.94f, 0.55f}, {1.00f, 0.72f, 0.04f}, 1.55f, 1.80f, 1.0f, false, 0.35f, false },
            { "Super Saiyan God (Classic)",  "PS_ACA_SSGod",     AuraStyle::Classic, AuraSize::Both, {1.00f, 0.82f, 0.35f}, {1.00f, 0.22f, 0.08f}, 1.45f, 1.45f, 1.0f, false, 0.35f, false },
            { "Super Saiyan God (Flame)",    "PS_ACA_SSGod",     AuraStyle::Flame,   AuraSize::Both, {1.00f, 0.76f, 0.24f}, {1.00f, 0.16f, 0.05f}, 1.55f, 1.80f, 1.0f, false, 0.35f, false },
            { "SSGSS Blue (Classic)",        "PS_ACA_SSGSS",     AuraStyle::Classic, AuraSize::Both, {0.82f, 0.98f, 1.00f}, {0.06f, 0.68f, 1.00f}, 1.45f, 1.45f, 1.0f, false, 0.35f, false },
            { "SSGSS Blue (Flame)",          "PS_ACA_SSGSS",     AuraStyle::Flame,   AuraSize::Both, {0.78f, 0.98f, 1.00f}, {0.04f, 0.62f, 1.00f}, 1.55f, 1.80f, 1.0f, false, 0.35f, false },
            { "Rage Villain Purple",         "PS_skill_cmn_mag", AuraStyle::Flame,   AuraSize::Both, {0.95f, 0.55f, 1.00f}, {0.58f, 0.08f, 0.92f}, 1.40f, 1.65f, 1.0f, false, 0.35f, false },
            { "Rage Frieza Gold",            "PS_skill_cpl005",  AuraStyle::Flame,   AuraSize::Both, {1.00f, 0.95f, 0.65f}, {0.95f, 0.70f, 0.08f}, 1.40f, 1.65f, 1.0f, false, 0.35f, false }
        };
    }

    static void HsvToRgb(float h, float s, float v, float outRgb[3]) {
        h = std::fmod(h, 1.0f);
        if (h < 0.0f) h += 1.0f;
        float c = v * s;
        float x = c * (1.0f - std::fabs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
        float m = v - c;
        float r = 0, g = 0, b = 0;
        int seg = static_cast<int>(h * 6.0f) % 6;
        switch (seg) {
            case 0: r = c; g = x; b = 0; break;
            case 1: r = x; g = c; b = 0; break;
            case 2: r = 0; g = c; b = x; break;
            case 3: r = 0; g = x; b = c; break;
            case 4: r = x; g = 0; b = c; break;
            case 5: r = c; g = 0; b = x; break;
        }
        outRgb[0] = r + m;
        outRgb[1] = g + m;
        outRgb[2] = b + m;
    }

    void SaveCustomPresets(const std::string& path) const {
        std::ofstream out(path);
        if (!out) return;
        for (const auto& p : presets) {
            if (!p.isCustom) continue;
            out << "PRESET|" << p.name << "|" << p.assetTag << "|"
                << static_cast<int>(p.style) << "|" << static_cast<int>(p.size) << "|"
                << p.coreRgb[0] << "," << p.coreRgb[1] << "," << p.coreRgb[2] << "|"
                << p.outerRgb[0] << "," << p.outerRgb[1] << "," << p.outerRgb[2] << "|"
                << p.intensity << "|" << (p.isRainbow ? 1 : 0) << "|" << p.rainbowSpd << "|"
                << p.flameIntensity << "|" << p.auraScale << "\n";
        }
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].assignedPreset >= 0) {
                out << "ASSIGN|" << i << "|" << slots[i].assignedPreset << "\n";
            }
        }
    }

    void LoadCustomPresets(const std::string& path) {
        std::ifstream in(path);
        if (!in) return;
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("PRESET|", 0) == 0) {
                std::vector<std::string> parts;
                std::stringstream ss(line);
                std::string tok;
                while (std::getline(ss, tok, '|')) parts.push_back(tok);
                if (parts.size() >= 10) {
                    AuraPreset p;
                    p.name     = parts[1];
                    p.assetTag = parts[2];
                    p.style    = static_cast<AuraStyle>(std::stoi(parts[3]));
                    p.size     = static_cast<AuraSize>(std::stoi(parts[4]));
                    sscanf_s(parts[5].c_str(), "%f,%f,%f", &p.coreRgb[0], &p.coreRgb[1], &p.coreRgb[2]);
                    sscanf_s(parts[6].c_str(), "%f,%f,%f", &p.outerRgb[0], &p.outerRgb[1], &p.outerRgb[2]);
                    p.intensity      = std::stof(parts[7]);
                    p.isRainbow      = (std::stoi(parts[8]) != 0);
                    p.rainbowSpd     = std::stof(parts[9]);
                    p.flameIntensity = (parts.size() >= 11) ? std::stof(parts[10]) : p.intensity;
                    p.auraScale      = (parts.size() >= 12) ? std::stof(parts[11]) : 1.0f;
                    p.isCustom       = true;
                    presets.push_back(p);
                }
            } else if (line.rfind("ASSIGN|", 0) == 0) {
                int slotIdx = -1, presetIdx = -1;
                if (sscanf_s(line.c_str(), "ASSIGN|%d|%d", &slotIdx, &presetIdx) == 2) {
                    if (slotIdx >= 0 && slotIdx < static_cast<int>(slots.size()) &&
                        presetIdx >= 0 && presetIdx < static_cast<int>(presets.size())) {
                        slots[slotIdx].assignedPreset = presetIdx;
                    }
                }
            }
        }
    }
};

extern ModState g_modState;
