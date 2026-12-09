#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>

enum class AuraStyle : int {
    Classic = 0,
    Flame   = 1, // Fire / HeatUp / Unblockable-style flame aura
    Both    = 2  // Classic + Fire together with independent colors & glow!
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
    // Classic Charge Aura colors & glow
    float       coreRgb[3]      = { 1.0f, 1.0f, 1.0f };
    float       outerRgb[3]     = { 0.85f, 0.92f, 1.0f };
    float       intensity       = 1.35f; // Classic Glow Intensity (0.20 - 5.00)
    // Fire / Flame Aura colors & glow (separate from Classic!)
    float       flameCoreRgb[3] = { 1.0f, 0.95f, 0.80f };
    float       flameOuterRgb[3]= { 1.0f, 0.35f, 0.08f };
    float       flameIntensity  = 1.50f; // Fire Glow Intensity (0.20 - 5.00)
    float       auraScale       = 1.00f; // Live size scale (0.50x - 2.50x)
    bool        isRainbow       = false;
    float       rainbowSpd      = 0.35f;
    bool        isCustom        = false;
};

struct TargetSlot {
    std::string label;
    std::string ueAssetPrefix; // Primary ParticleSystem / Material prefix
    std::string firePrefix;    // Matching Fire / Heat / Phase01 material/PS prefix
    std::string charCode;      // Non-empty for Specific Character slots
    int         assignedPreset = -1; // -1 = Keep ~mods default
};

struct ModState {
    bool  menuOpen        = false;
    bool  slowMoEnabled   = false;
    float slowMoScale     = 0.35f;
    float comboSpeedScale = 1.00f;
    int   selectedSlot    = 0;
    int   selectedPreset  = 0;
    bool  liveEditSlot    = true;  // Live-update selected slot when sliders move
    bool  cacheDirty      = false;
    std::string detectedCharName = "None (Manual selection always works)";
    std::string detectedCharCode = "";

    std::vector<TargetSlot> slots;
    std::vector<AuraPreset> presets;

    void InitDefaults() {
        slots = {
            // === Form / Global Aura Slots ===
            { "Piccolo (Base)",              "PS_ACA_PBase",             "MI_cmn_PBaseAura",      "", -1 },
            { "Piccolo (Nail Fuse)",         "PS_ACA_Fuse",              "MI_cmn_FuseAura",       "", -1 },
            { "Piccolo (True Namek)",        "PS_ACA_TrueFuse",          "MI_cmn_TrueFuseAura",   "", -1 },
            { "Base White (All Base)",       "PS_skill_cmn_charge_aura", "aura_heat",             "", -1 },
            { "Kaioken",                     "PS_ACA_Kaio",              "MI_cmn_KaioAura",       "", -1 },
            { "Super Saiyan 1",              "PS_ACA_SuperS_",           "MI_cmn_SuperSAura",     "", -1 },
            { "Super Saiyan 2",              "PS_ACA_SuperS2",           "MI_cmn_SuperS2Aura",    "", -1 },
            { "Super Saiyan 3",              "PS_ACA_SuperS3",           "MI_cmn_SuperS3Aura",    "", -1 },
            { "Super Saiyan God",            "PS_ACA_SSGod",             "MI_cmn_SSGodAura",      "", -1 },
            { "SSGSS (Blue)",                "PS_ACA_SSGSS",             "ssgss_aura",            "", -1 },
            { "Gohan Potential Unleashed",   "PS_ACA_GoPower",           "MI_cmn_GoPowerAura",    "", -1 },
            { "Bardock (SotWR)",             "PS_ACA_BarSpirit",         "MI_cmn_BarSpiritAura",  "", -1 },
            { "Fire / Surge / Rage Aura",    "phese01_aura",             "SP_aura",               "", -1 },

            // === Specific Character Slots (Works immediately — no scanner required!) ===
            { "[Char] Goku (Base / Active)",         "PS_skill_cmn_charge_aura", "aura_heat",      "cpl001", -1 },
            { "[Char] Vegeta (Base / Active)",       "PS_skill_cmn_charge_aura", "aura_heat",      "cpl003", -1 },
            { "[Char] Gohan (Base / Active)",        "PS_skill_cmn_charge_aura", "aura_heat",      "cpl002", -1 },
            { "[Char] Piccolo (Base / Active)",      "PS_ACA_PBase",             "TrueFuseAura",   "cpl011", -1 },
            { "[Char] Future Trunks (Base / Active)","PS_skill_cmn_charge_aura", "aura_heat",      "cpl028", -1 },
            { "[Char] Vegito (Base / Active)",       "PS_skill_cmn_charge_aura", "aura_heat",      "cpl043", -1 },
            { "[Char] Bardock (Base / Active)",      "PS_ACA_BarSpirit",         "BarSpiritAura",  "cpl027", -1 },
            { "[Char] Krillin (Base / Active)",      "PS_skill_cmn_charge_aura", "aura_heat",      "cpl006", -1 },
            { "[Char] Frieza (Active)",              "PS_skill_cpl005",          "cpl005",         "cpl005", -1 },
            { "[Char] Cell (Active)",                "phese01_aura",             "phase01",        "cpl013", -1 },
            { "[Char] Majin Buu (Active)",           "cpl038B_Buff_aura",        "cpl037",         "cpl038", -1 }
        };

        auto mk = [](const char* n, const char* tag, AuraStyle st,
                     float cr, float cg, float cb, float or_, float og, float ob, float in_,
                     float fcr, float fcg, float fcb, float for_, float fog, float fob, float fin,
                     bool rb = false, float rbs = 0.35f) {
            AuraPreset p;
            p.name = n; p.assetTag = tag; p.style = st; p.size = AuraSize::Both;
            p.coreRgb[0]=cr; p.coreRgb[1]=cg; p.coreRgb[2]=cb;
            p.outerRgb[0]=or_; p.outerRgb[1]=og; p.outerRgb[2]=ob;
            p.intensity = in_;
            p.flameCoreRgb[0]=fcr; p.flameCoreRgb[1]=fcg; p.flameCoreRgb[2]=fcb;
            p.flameOuterRgb[0]=for_; p.flameOuterRgb[1]=fog; p.flameOuterRgb[2]=fob;
            p.flameIntensity = fin;
            p.auraScale = 1.0f;
            p.isRainbow = rb; p.rainbowSpd = rbs; p.isCustom = false;
            return p;
        };

        presets = {
            mk("Piccolo Emerald Green",       "PS_ACA_PBase",     AuraStyle::Both,    0.70f,1.00f,0.72f, 0.10f,0.90f,0.28f, 1.50f,  0.80f,1.00f,0.75f, 0.10f,0.95f,0.25f, 1.60f),
            mk("Rainbow Nonstop Cycle",       "PS_ACA_Rainbow",   AuraStyle::Both,    1.00f,0.30f,0.30f, 0.30f,0.90f,1.00f, 1.80f,  1.00f,0.30f,0.30f, 0.30f,0.90f,1.00f, 1.80f, true, 0.45f),
            mk("Base White (Classic + Fire)", "PS_skill_cmn",     AuraStyle::Both,    1.00f,1.00f,1.00f, 0.82f,0.90f,1.00f, 1.25f,  1.00f,1.00f,1.00f, 0.78f,0.88f,1.00f, 1.40f),
            mk("Crimson Fire (Unblockable)",  "phese01_aura",     AuraStyle::Flame,   1.00f,0.60f,0.40f, 0.95f,0.12f,0.08f, 1.50f,  1.00f,0.55f,0.25f, 1.00f,0.08f,0.05f, 2.00f),
            mk("Golden SSJ Fire",             "PS_ACA_SuperS_",   AuraStyle::Both,    1.00f,0.98f,0.65f, 1.00f,0.80f,0.10f, 1.45f,  1.00f,0.98f,0.55f, 1.00f,0.75f,0.05f, 1.85f),
            mk("SSGSS Cyan Fire",             "PS_ACA_SSGSS",     AuraStyle::Both,    0.82f,0.98f,1.00f, 0.06f,0.68f,1.00f, 1.50f,  0.78f,0.98f,1.00f, 0.04f,0.62f,1.00f, 1.85f),
            mk("Super Saiyan God Fire",       "PS_ACA_SSGod",     AuraStyle::Both,    1.00f,0.82f,0.35f, 1.00f,0.22f,0.08f, 1.50f,  1.00f,0.76f,0.24f, 1.00f,0.16f,0.05f, 1.90f),
            mk("Kaioken Crimson",             "PS_ACA_Kaio",      AuraStyle::Both,    1.00f,0.55f,0.45f, 0.95f,0.08f,0.12f, 1.45f,  1.00f,0.48f,0.32f, 0.98f,0.05f,0.08f, 1.80f),
            mk("Ultra Instinct Silver",       "PS_skill_cmn",     AuraStyle::Both,    0.96f,0.98f,1.00f, 0.60f,0.78f,1.00f, 1.65f,  0.95f,0.98f,1.00f, 0.55f,0.72f,1.00f, 1.90f),
            mk("SSJ Rose Pink Fire",          "PS_ACA_SSGSS",     AuraStyle::Both,    1.00f,0.75f,0.88f, 0.95f,0.15f,0.55f, 1.55f,  1.00f,0.68f,0.82f, 0.92f,0.10f,0.48f, 1.85f),
            mk("True Namek Fusion",           "PS_ACA_TrueFuse",  AuraStyle::Both,    0.95f,1.00f,0.68f, 0.42f,0.96f,0.25f, 1.40f,  1.00f,0.98f,0.60f, 0.32f,0.95f,0.22f, 1.70f),
            mk("Gohan Potential Unleashed",   "PS_ACA_GoPower",   AuraStyle::Both,    1.00f,1.00f,1.00f, 0.72f,0.86f,1.00f, 1.35f,  0.98f,1.00f,1.00f, 0.65f,0.82f,1.00f, 1.60f),
            mk("Bardock Spirit Blue",         "PS_ACA_BarSpirit", AuraStyle::Both,    0.95f,0.98f,1.00f, 0.38f,0.78f,1.00f, 1.35f,  0.92f,0.96f,1.00f, 0.25f,0.72f,1.00f, 1.65f),
            mk("Rage Villain Purple",         "phese01_aura",     AuraStyle::Flame,   0.95f,0.55f,1.00f, 0.58f,0.08f,0.92f, 1.45f,  0.92f,0.45f,1.00f, 0.52f,0.05f,0.95f, 1.85f),
            mk("Frieza Imperial Gold",        "PS_skill_cpl005",  AuraStyle::Both,    1.00f,0.95f,0.65f, 0.95f,0.70f,0.08f, 1.45f,  1.00f,0.92f,0.55f, 0.98f,0.68f,0.05f, 1.80f)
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
                << p.flameIntensity << "|" << p.auraScale << "|"
                << p.flameCoreRgb[0] << "," << p.flameCoreRgb[1] << "," << p.flameCoreRgb[2] << "|"
                << p.flameOuterRgb[0] << "," << p.flameOuterRgb[1] << "," << p.flameOuterRgb[2] << "\n";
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
                    if (parts.size() >= 14) {
                        sscanf_s(parts[12].c_str(), "%f,%f,%f", &p.flameCoreRgb[0], &p.flameCoreRgb[1], &p.flameCoreRgb[2]);
                        sscanf_s(parts[13].c_str(), "%f,%f,%f", &p.flameOuterRgb[0], &p.flameOuterRgb[1], &p.flameOuterRgb[2]);
                    } else {
                        for (int k = 0; k < 3; ++k) {
                            p.flameCoreRgb[k] = p.coreRgb[k];
                            p.flameOuterRgb[k] = p.outerRgb[k];
                        }
                    }
                    p.isCustom = true;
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
