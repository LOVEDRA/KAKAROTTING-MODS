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

enum class SlotCategory : int {
    Hero    = 0,
    Form    = 1,
    Villain = 2,
    Surge   = 3
};

struct AuraPreset {
    std::string name;
    std::string assetTag;
    AuraStyle   style = AuraStyle::Both;
    AuraSize    size  = AuraSize::Both;
    float       coreRgb[3]       = { 1.0f, 1.0f, 1.0f };
    float       outerRgb[3]      = { 0.85f, 0.92f, 1.0f };
    float       intensity        = 1.35f; // Classic Glow Intensity (0.20 - 5.00)
    float       flameCoreRgb[3]  = { 1.0f, 0.95f, 0.80f };
    float       flameOuterRgb[3] = { 1.0f, 0.35f, 0.08f };
    float       flameIntensity   = 1.50f; // Surge / Fire Glow Intensity (0.20 - 5.00)
    float       auraScale        = 1.00f; // Safe reversible scale (0.50x - 2.00x)
    bool        isRainbow        = false;
    int         colorShiftMode   = 0;    // 0=Off, 1=Rainbow, 2=Custom Whole Shift, 3=Inner->Outer Wave, 4=Outer->Inner Wave, 5=Pulse/Breathe
    int         customStopCount  = 3;    // 2 to 4 custom colors
    float       customStops[4][3] = {
        { 0.10f, 0.78f, 1.00f },
        { 0.65f, 0.15f, 1.00f },
        { 1.00f, 0.82f, 0.12f },
        { 1.00f, 0.18f, 0.22f }
    };
    float       rainbowSpd       = 0.35f;
    bool        isCustom         = false;
};

struct TargetSlot {
    std::string  label;
    std::string  ueAssetPrefix;
    std::string  firePrefix;
    std::string  charCode;
    SlotCategory category = SlotCategory::Hero;
    bool         isEnemySlot = false;
    int          assignedPreset = -1;
};

struct LiveFireConfig {
    bool  enabled        = false;
    int   styleIndex     = 0;     // 0..6 verified looping fire/surge PS assets
    float coreRgb[3]     = { 0.96f, 0.98f, 1.00f }; // Default: Ultra Instinct Silver-White
    float outerRgb[3]    = { 0.62f, 0.82f, 1.00f };
    float intensity      = 2.10f;
    float scale          = 1.00f;
    bool  syncColorShift = false; // Sync with currently selected AuraPreset's color-shift mode
    bool  spawnOnEnemy   = false; // Also attach a Fire Aura to locked-on enemy!
    bool  dirtyRespawn   = false;
    std::string liveStatus = "OFF";
};

struct PerfectParryConfig {
    bool  enabled           = true;  // Native ATActGuard MomentAvoid Perfect Parry!
    float parryWindowSec    = 0.28f; // MomentAvoidTime window (0.10s - 0.50s)
    bool  parrySlowMo       = true;  // Trigger brief Perfect-Dodge-style Slow-Mo on parry
    float parrySlowMoScale  = 0.22f; // World speed during parry slow-mo
    float parryPlayerSpeed  = 2.20f; // Your speed during parry slow-mo
    float parrySlowMoDur    = 0.45f; // Duration of parry slow-mo burst (sec)
    float parryStunMult     = 4.00f; // Counter-hit Stun / Break multiplier after parry (1.0x - 10.0x)
    float parryStunDur      = 2.50f; // How long the counter stun boost lasts (sec)
    int   patchedGuardCount = 0;
    float activeSlowMoLeft  = 0.0f;
    float activeStunLeft    = 0.0f;
};

struct OutfitPartConfig {
    bool  enabled    = false;
    float rgb[3]     = { 1.0f, 1.0f, 1.0f };
    float brightness = 1.0f;
};

struct OutfitStudioConfig {
    int charFilterIdx = 0; // 0=Active Player, 1=Goku, 2=Piccolo, 3=Vegeta, 4=Gohan, 5=Trunks, 6=All Loaded
    OutfitPartConfig parts[6]; // 0=Top/Gi, 1=Pants, 2=Belt/Obi, 3=Cloth/Cape, 4=Boots, 5=Turban/Hair
    bool resetRequested = false;
};

struct ModState {
    bool  menuOpen        = false;

    // === Slow-Mo & Split Combat Speeds ===
    bool  slowMoEnabled      = false;
    bool  r3SlowMoToggle     = true;  // Click R3 for instant split-second Slow-Mo
    float slowMoScale        = 0.35f; // World / Enemy speed during Slow-Mo (0.10x - 1.00x)
    float slowMoPlayerScale  = 1.00f; // Player speed relative to world in Slow-Mo (1.0 = match world, 2.5 = faster than opp)
    float comboSpeedScale    = 1.00f; // Melee / Combo attack montage speed (0.50x - 2.50x)
    float dodgeSpeedScale    = 1.00f; // Dodge / Flash-Step montage speed (0.50x - 2.50x)
    float moveSpeedScale     = 1.00f; // General Movement / Fly speed (0.50x - 2.50x)

    // === v9.0/v9.1 Combat, Parry & Difficulty ===
    float breakDamageMult    = 1.00f; // Live BuffTable Break/Stun damage multiplier (0.50x - 10.00x)
    PerfectParryConfig parry;

    // === v9.1 Live Dual-Aura Fire Spawner ===
    LiveFireConfig liveFire;

    // === v9.0 Outfit / Attire Color Studio ===
    OutfitStudioConfig outfit;

    bool  alwaysOnSurge   = false;
    int   selectedSlot    = 0;
    int   selectedPreset  = 0;
    bool  liveEditSlot    = true;
    bool  cacheDirty      = false;
    std::string detectedCharName = "None (Manual selection always works)";
    std::string detectedCharCode = "";

    std::vector<TargetSlot> slots;
    std::vector<AuraPreset> presets;

    void InitDefaults() {
        slots = {
            // === HEROES ===
            { "Goku (Base)",                    "PS_skill_cmn_charge_aura", "aura_heat",            "cpl001", SlotCategory::Hero, false, -1 },
            { "Piccolo (Base + Enemy Piccolo)", "PS_ACA_PBase",             "MI_cmn_PBaseAura",     "cpl011", SlotCategory::Hero, true,  -1 },
            { "Vegeta (Base + Enemy Vegeta)",   "PS_skill_cmn_charge_aura", "aura_heat",            "cpl003", SlotCategory::Hero, true,  -1 },
            { "Gohan (Base)",                   "PS_skill_cmn_charge_aura", "aura_heat",            "cpl002", SlotCategory::Hero, false, -1 },
            { "Future Trunks (Base)",           "PS_skill_cmn_charge_aura", "aura_heat",            "cpl028", SlotCategory::Hero, false, -1 },
            { "Vegito (Base)",                  "PS_skill_cmn_charge_aura", "aura_heat",            "cpl043", SlotCategory::Hero, false, -1 },
            { "Bardock (Base / SotWR)",         "PS_ACA_BarSpirit",         "MI_cmn_BarSpiritAura", "cpl027", SlotCategory::Hero, false, -1 },
            { "Krillin (Base)",                 "PS_skill_cmn_charge_aura", "aura_heat",            "cpl006", SlotCategory::Hero, false, -1 },
            { "Tien / Yamcha (Base)",           "PS_skill_cmn_charge_aura", "aura_heat",            "cpl008", SlotCategory::Hero, false, -1 },

            // === TRANSFORMATIONS / FORMS ===
            { "Kaioken",                        "PS_ACA_Kaio",              "MI_cmn_KaioAura",      "",       SlotCategory::Form, false, -1 },
            { "Super Saiyan 1",                 "PS_ACA_SuperS_",           "MI_cmn_SuperSAura",    "",       SlotCategory::Form, false, -1 },
            { "Super Saiyan 2",                 "PS_ACA_SuperS2",           "MI_cmn_SuperS2Aura",   "",       SlotCategory::Form, false, -1 },
            { "Super Saiyan 3",                 "PS_ACA_SuperS3",           "MI_cmn_SuperS3Aura",   "",       SlotCategory::Form, false, -1 },
            { "Super Saiyan God",               "PS_ACA_SSGod",             "MI_cmn_SSGodAura",     "",       SlotCategory::Form, false, -1 },
            { "SSGSS (Blue)",                   "PS_ACA_SSGSS",             "ssgss_aura",           "",       SlotCategory::Form, false, -1 },
            { "Gohan Potential Unleashed",      "PS_ACA_GoPower",           "MI_cmn_GoPowerAura",   "",       SlotCategory::Form, false, -1 },
            { "Piccolo (Nail / True Namek)",    "PS_ACA_TrueFuse",          "MI_cmn_TrueFuseAura",  "",       SlotCategory::Form, false, -1 },

            // === VILLAINS & BOSSES ===
            { "Raditz",                         "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl012", SlotCategory::Villain, true, -1 },
            { "Nappa",                          "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl021", SlotCategory::Villain, true, -1 },
            { "Frieza",                         "PS_skill_cpl005",                "cpl005",         "cpl005", SlotCategory::Villain, true, -1 },
            { "Android 17",                     "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl018", SlotCategory::Villain, true, -1 },
            { "Android 18",                     "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl019", SlotCategory::Villain, true, -1 },
            { "Cell (All Forms)",               "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl013", SlotCategory::Villain, true, -1 },
            { "Majin Buu (All Forms)",          "cpl038B_Buff_aura",              "cpl037",         "cpl038", SlotCategory::Villain, true, -1 },
            { "Beerus (God of Destruction)",    "PS_skill_cmn_charge_sign_enemy", "phese01_aura",   "cpl067", SlotCategory::Villain, true, -1 },
            { "Robots / Generic Enemies",       "PS_skill_cmn_charge_sign_enemy", "magic_aura",     "",       SlotCategory::Villain, false,-1 },

            // === SURGE / FIRE AURA GLOBAL ===
            { "Surge / Fire Aura (All SP & HeatUp)", "SP_aura",             "aura_heat",            "",       SlotCategory::Surge, false, -1 }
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
            p.isRainbow = rb; p.colorShiftMode = rb ? 1 : 0; p.rainbowSpd = rbs; p.isCustom = false;
            return p;
        };

        presets = {
            mk("Piccolo Light Greenish-White", "PS_ACA_PBase",     AuraStyle::Both,  0.90f,1.00f,0.92f, 0.45f,0.98f,0.58f, 1.45f,  0.88f,1.00f,0.90f, 0.35f,0.96f,0.48f, 1.65f),
            mk("Piccolo Emerald Green",        "PS_ACA_PBase",     AuraStyle::Both,  0.70f,1.00f,0.72f, 0.10f,0.90f,0.28f, 1.50f,  0.75f,1.00f,0.72f, 0.08f,0.95f,0.22f, 1.70f),
            mk("Cell Bio-Green",               "phese01_aura",     AuraStyle::Both,  0.78f,1.00f,0.62f, 0.18f,0.88f,0.20f, 1.55f,  0.82f,1.00f,0.55f, 0.14f,0.92f,0.16f, 1.80f),
            mk("Android 17/18 Electric Blue",  "phese01_aura",     AuraStyle::Both,  0.80f,0.95f,1.00f, 0.12f,0.55f,1.00f, 1.50f,  0.78f,0.94f,1.00f, 0.08f,0.48f,1.00f, 1.75f),
            mk("Raditz Villain Purple",        "phese01_aura",     AuraStyle::Both,  0.92f,0.62f,1.00f, 0.56f,0.10f,0.95f, 1.55f,  0.90f,0.52f,1.00f, 0.50f,0.06f,0.98f, 1.85f),
            mk("Rainbow Nonstop Cycle",        "PS_ACA_Rainbow",   AuraStyle::Both,  1.00f,0.30f,0.30f, 0.30f,0.90f,1.00f, 1.80f,  1.00f,0.30f,0.30f, 0.30f,0.90f,1.00f, 1.80f, true, 0.45f),
            mk("Base White (Classic + Fire)",  "PS_skill_cmn",     AuraStyle::Both,  1.00f,1.00f,1.00f, 0.82f,0.90f,1.00f, 1.25f,  1.00f,1.00f,1.00f, 0.78f,0.88f,1.00f, 1.45f),
            mk("Crimson Fire (Surge/Rage)",    "phese01_aura",     AuraStyle::Flame, 1.00f,0.60f,0.40f, 0.95f,0.12f,0.08f, 1.50f,  1.00f,0.55f,0.25f, 1.00f,0.08f,0.05f, 2.00f),
            mk("Golden SSJ Fire",              "PS_ACA_SuperS_",   AuraStyle::Both,  1.00f,0.98f,0.65f, 1.00f,0.80f,0.10f, 1.45f,  1.00f,0.98f,0.55f, 1.00f,0.75f,0.05f, 1.85f),
            mk("SSGSS Cyan Fire",              "PS_ACA_SSGSS",     AuraStyle::Both,  0.82f,0.98f,1.00f, 0.06f,0.68f,1.00f, 1.50f,  0.78f,0.98f,1.00f, 0.04f,0.62f,1.00f, 1.85f),
            mk("Super Saiyan God Fire",        "PS_ACA_SSGod",     AuraStyle::Both,  1.00f,0.82f,0.35f, 1.00f,0.22f,0.08f, 1.50f,  1.00f,0.76f,0.24f, 1.00f,0.16f,0.05f, 1.90f),
            mk("Kaioken Crimson",              "PS_ACA_Kaio",      AuraStyle::Both,  1.00f,0.55f,0.45f, 0.95f,0.08f,0.12f, 1.45f,  1.00f,0.48f,0.32f, 0.98f,0.05f,0.08f, 1.80f),
            mk("Ultra Instinct Silver",        "PS_skill_cmn",     AuraStyle::Both,  0.96f,0.98f,1.00f, 0.60f,0.78f,1.00f, 1.65f,  0.95f,0.98f,1.00f, 0.55f,0.72f,1.00f, 1.90f),
            mk("SSJ Rose Pink Fire",           "PS_ACA_SSGSS",     AuraStyle::Both,  1.00f,0.75f,0.88f, 0.95f,0.15f,0.55f, 1.55f,  1.00f,0.68f,0.82f, 0.92f,0.10f,0.48f, 1.85f),
            mk("Frieza Imperial Gold",         "PS_skill_cpl005",  AuraStyle::Both,  1.00f,0.95f,0.65f, 0.95f,0.70f,0.08f, 1.45f,  1.00f,0.92f,0.55f, 0.98f,0.68f,0.05f, 1.80f),
            mk("Majin Buu Bubblegum Pink",     "cpl038B_Buff_aura",AuraStyle::Both,  1.00f,0.82f,0.92f, 0.98f,0.35f,0.72f, 1.50f,  1.00f,0.78f,0.90f, 0.96f,0.28f,0.68f, 1.75f)
        };
    }

    static void EvalCustomGradient(const AuraPreset& p, float phase, float outRgb[3]) {
        int n = (p.customStopCount < 2) ? 2 : ((p.customStopCount > 4) ? 4 : p.customStopCount);
        phase = std::fmod(phase, 1.0f);
        if (phase < 0.0f) phase += 1.0f;
        float scaled = phase * static_cast<float>(n);
        int i0 = static_cast<int>(scaled) % n;
        int i1 = (i0 + 1) % n;
        float t = scaled - std::floor(scaled);
        for (int k = 0; k < 3; ++k) {
            outRgb[k] = p.customStops[i0][k] * (1.0f - t) + p.customStops[i1][k] * t;
        }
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
                << p.flameOuterRgb[0] << "," << p.flameOuterRgb[1] << "," << p.flameOuterRgb[2] << "|"
                << p.colorShiftMode << "|" << p.customStopCount << "\n";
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
                    p.colorShiftMode  = (parts.size() >= 15) ? std::stoi(parts[14]) : (p.isRainbow ? 1 : 0);
                    p.customStopCount = (parts.size() >= 16) ? std::stoi(parts[15]) : 3;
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
