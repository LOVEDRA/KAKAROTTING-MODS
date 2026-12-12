#include "ue4_bridge.h"
#include "presets.h"
#include "boot_log.h"
#include "xinput_proxy.h"
#include <windows.h>
#include <psapi.h>
#include <xinput.h>
#include <fstream>
#include <iomanip>
#include <vector>
#include <unordered_map>
#include <cstring>
#include <cmath>
#include <cctype>

static UE4ScanStatus g_status;
static uintptr_t g_gobjectsPtr         = 0;
static uintptr_t g_gobjectsNum         = 0;
static bool      g_gnamesIsInline      = false;
static int       g_fnameStrOffset      = 0x10;
static int       g_fobjectClassOffset  = 0x10;
static int       g_fobjectNameOffset   = 0x18;
static int       g_fobjectOuterOffset  = 0x20;
static uintptr_t g_cachedWorld         = 0;
static uintptr_t g_cachedWorldSettings = 0;
static size_t    g_timeDilationOff     = 0;
static size_t    g_customTimeDilOff    = 0; // AActor::CustomTimeDilation
static size_t    g_montageRateOff      = 0; // UAnimSequenceBase::RateScale
static size_t    g_maxWalkSpeedOff     = 0; // UCharacterMovementComponent::MaxWalkSpeed
static size_t    g_maxFlySpeedOff      = 0; // UCharacterMovementComponent::MaxFlySpeed
static size_t    g_pawnControllerOff   = 0; // APawn::Controller
static uintptr_t g_playerPawn          = 0;
static std::string g_worldSettingsCls  = "";
static bool      g_prevR3Down          = false;
static bool      g_reflectionDone      = false;

enum class TargetKind : int {
    ColorModule  = 0,
    MaterialInst = 1,
    SizeModule   = 2
};

struct OrigSizeBackup {
    uintptr_t arrData;
    int       count;
    float     vals[24];
};

struct CachedAuraTarget {
    uintptr_t  obj;
    int        slotIndex;
    TargetKind kind;
    bool       isFlameLayer;
    uintptr_t  matVecArrData;
    int        matVecIndices[8];
    int        matVecCount;
    float      lastAppliedScale;
};

struct CachedMontage {
    uintptr_t obj;
    bool      isDodge; // true = Dodge/Step/Avoid/Vanish, false = Combo/Attack
    float     origRate;
};

struct CachedMoveComp {
    uintptr_t obj;
    float     origWalk;
    float     origFly;
};

// Permanent vanilla backups (NEVER overwritten by cache refreshes — fixes size compounding permanently!)
static std::unordered_map<uintptr_t, OrigSizeBackup> g_origSizeMap;
static std::unordered_map<uintptr_t, float>          g_origMontageRateMap;
static std::unordered_map<uintptr_t, CachedMoveComp> g_origMoveMap;

static std::vector<CachedAuraTarget> g_cachedAuras;
static std::vector<CachedMontage>    g_cachedMontages;
static std::vector<std::string>      g_activeBattleChars;
static float g_cacheRefreshTimer  = 0.0f;
static float g_combatRefreshTimer = 0.0f;
static float g_charDetectTimer    = 0.0f;
static float g_slowMoCheckTimer   = 0.0f;
static float g_gnamesRetryTimer   = 0.0f;

// Verified Kakarot v2.1.2 RVAs
static constexpr uintptr_t KAKAROT_V212_GWORLD_RVA   = 0x566CEB8;
static constexpr uintptr_t KAKAROT_V212_GOBJECTS_RVA = 0x55759F0;
static constexpr uintptr_t KAKAROT_V212_GNAMES_RVA   = 0x535ADB8;

static inline bool FastValidPtr(uintptr_t addr) {
    return (addr >= 0x100000 && addr <= 0x7FFFFFFFFFFF && (addr & 0x3) == 0);
}

static bool SafeReadPtr(uintptr_t addr, uintptr_t* outVal) {
    if (!FastValidPtr(addr)) return false;
    __try { *outVal = *reinterpret_cast<const uintptr_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadI32(uintptr_t addr, int32_t* outVal) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *outVal = *reinterpret_cast<const int32_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadF32(uintptr_t addr, float* outVal) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *outVal = *reinterpret_cast<const float*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeWriteF32(uintptr_t addr, float val) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *reinterpret_cast<float*>(addr) = val; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}


static bool SafeReadU8(uintptr_t addr, uint8_t* outVal) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *outVal = *reinterpret_cast<const uint8_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeWriteU8(uintptr_t addr, uint8_t val) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *reinterpret_cast<uint8_t*>(addr) = val; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}


static bool SafeReadF64(uintptr_t addr, double* outVal) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *outVal = *reinterpret_cast<const double*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeWriteF64(uintptr_t addr, double val) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try { *reinterpret_cast<double*>(addr) = val; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadAscii(uintptr_t addr, char* outBuf, int maxLen) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try {
        const char* str = reinterpret_cast<const char*>(addr);
        int i = 0;
        for (; i < maxLen - 1; ++i) {
            char c = str[i];
            if (c == '\0') break;
            unsigned char uc = static_cast<unsigned char>(c);
            if (uc < 0x20 || uc > 0x7E) return false;
            outBuf[i] = c;
        }
        outBuf[i] = '\0';
        return (i > 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeStrEq(uintptr_t addr, const char* expected) {
    char buf[32]{};
    if (!SafeReadAscii(addr, buf, sizeof(buf))) return false;
    return (strcmp(buf, expected) == 0);
}

static int SafePatchColorModulePOD(uintptr_t modObj, const float core[3], const float outer[3], float intensity) {
    if (!FastValidPtr(modObj)) return 0;
    int patched = 0;
    __try {
        for (size_t off = 0x38; off <= 0xE8; off += 8) {
            uintptr_t arrData = *reinterpret_cast<const uintptr_t*>(modObj + off);
            int32_t   arrNum  = *reinterpret_cast<const int32_t*>(modObj + off + 8);
            int32_t   arrMax  = *reinterpret_cast<const int32_t*>(modObj + off + 12);
            if (arrNum >= 3 && arrNum <= 64 && arrMax >= arrNum && arrMax <= 128 &&
                (arrNum % 3 == 0 || arrNum == 4 || arrNum == 6) && FastValidPtr(arrData)) {
                float* vals = reinterpret_cast<float*>(arrData);
                bool looksLikeColor = true;
                bool hasNonZero = false;
                for (int k = 0; k < arrNum; ++k) {
                    if (!(vals[k] >= 0.0f && vals[k] <= 200.0f)) { looksLikeColor = false; break; }
                    if (vals[k] > 0.01f) hasNonZero = true;
                }
                if (!looksLikeColor || !hasNonZero) continue;

                int stride = (arrNum % 3 == 0) ? 3 : 4;
                int count = arrNum / stride;
                for (int c = 0; c < count; ++c) {
                    float t = (count > 1) ? (static_cast<float>(c) / static_cast<float>(count - 1)) : 0.0f;
                    vals[c * stride + 0] = (core[0] * (1.0f - t) + outer[0] * t) * intensity;
                    vals[c * stride + 1] = (core[1] * (1.0f - t) + outer[1] * t) * intensity;
                    vals[c * stride + 2] = (core[2] * (1.0f - t) + outer[2] * t) * intensity;
                }
                ++patched;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return patched;
}

static bool SafeReadMatVecParamsPOD(uintptr_t matObj, uintptr_t* outArrData, int32_t* outArrNum, int32_t outNameIds[16]) {
    if (!FastValidPtr(matObj)) return false;
    __try {
        for (size_t off = 0x90; off <= 0x160; off += 8) {
            uintptr_t arrData = *reinterpret_cast<const uintptr_t*>(matObj + off);
            int32_t   arrNum  = *reinterpret_cast<const int32_t*>(matObj + off + 8);
            int32_t   arrMax  = *reinterpret_cast<const int32_t*>(matObj + off + 12);
            if (arrNum >= 1 && arrNum <= 16 && arrMax >= arrNum && arrMax <= 32 && FastValidPtr(arrData)) {
                bool valid = true;
                for (int i = 0; i < arrNum; ++i) {
                    int32_t nameIdx = *reinterpret_cast<const int32_t*>(arrData + static_cast<size_t>(i) * 0x30);
                    const float* lc = reinterpret_cast<const float*>(arrData + static_cast<size_t>(i) * 0x30 + 0x10);
                    if (nameIdx <= 0 || nameIdx > 2000000 ||
                        !(lc[0] >= -10.0f && lc[0] <= 200.0f && lc[1] >= -10.0f && lc[1] <= 200.0f &&
                          lc[2] >= -10.0f && lc[2] <= 200.0f && lc[3] >= -10.0f && lc[3] <= 200.0f)) {
                        valid = false;
                        break;
                    }
                    outNameIds[i] = nameIdx;
                }
                if (valid) {
                    *outArrData = arrData;
                    *outArrNum  = arrNum;
                    return true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

static int SafePatchMatVecIndicesPOD(uintptr_t arrData, const int indices[8], int count,
                                     const float core[3], const float outer[3], float intensity) {
    if (!FastValidPtr(arrData) || count <= 0) return 0;
    int patched = 0;
    __try {
        for (int k = 0; k < count; ++k) {
            int idx = indices[k];
            float* lc = reinterpret_cast<float*>(arrData + static_cast<size_t>(idx) * 0x30 + 0x10);
            const float* rgb = (k % 2 == 0) ? outer : core;
            lc[0] = rgb[0] * intensity;
            lc[1] = rgb[1] * intensity;
            lc[2] = rgb[2] * intensity;
            ++patched;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return patched;
}

static bool SafeCaptureSizeModulePOD(uintptr_t modObj, uintptr_t* outArr, int* outCount, float outOrig[24]) {
    if (!FastValidPtr(modObj)) return false;
    __try {
        for (size_t off = 0x38; off <= 0xD8; off += 8) {
            uintptr_t arrData = *reinterpret_cast<const uintptr_t*>(modObj + off);
            int32_t   arrNum  = *reinterpret_cast<const int32_t*>(modObj + off + 8);
            int32_t   arrMax  = *reinterpret_cast<const int32_t*>(modObj + off + 12);
            if (arrNum >= 3 && arrNum <= 18 && arrMax >= arrNum && arrMax <= 48 &&
                (arrNum % 3 == 0) && FastValidPtr(arrData)) {
                const float* vals = reinterpret_cast<const float*>(arrData);
                bool ok = true;
                bool hasNonZero = false;
                for (int k = 0; k < arrNum; ++k) {
                    if (!(vals[k] >= 0.0f && vals[k] <= 220.0f)) { ok = false; break; }
                    if (vals[k] > 1.0f) hasNonZero = true;
                }
                if (!ok || !hasNonZero) continue;
                *outArr = arrData;
                *outCount = arrNum;
                for (int k = 0; k < arrNum; ++k) outOrig[k] = vals[k];
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

static int SafeApplySizeModulePOD(uintptr_t arrData, int count, const float origVals[24], float scale) {
    if (!FastValidPtr(arrData) || count <= 0 || count > 24) return 0;
    __try {
        float* vals = reinterpret_cast<float*>(arrData);
        for (int k = 0; k < count; ++k) {
            vals[k] = origVals[k] * scale;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static bool TestChunk0ForGNames(uintptr_t chunk0, int* outStrOff) {
    if (!FastValidPtr(chunk0) || chunk0 < 0x10000000) return false;
    uintptr_t e0 = 0, e1 = 0;
    if (!SafeReadPtr(chunk0, &e0) || !SafeReadPtr(chunk0 + 8, &e1)) return false;
    if (!FastValidPtr(e0) || !FastValidPtr(e1) || e0 < 0x10000000 || e1 < 0x10000000) return false;
    const int strOffs[] = { 0x10, 0x0C, 0x14, 0x18, 0x08 };
    for (int so : strOffs) {
        if (SafeStrEq(e0 + so, "None") && SafeStrEq(e1 + so, "ByteProperty")) {
            *outStrOff = so;
            return true;
        }
    }
    return false;
}

static std::string ToLowerStr(const std::string& s) {
    std::string r = s;
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

static bool IsColorParamName(const std::string& paramName) {
    std::string lo = ToLowerStr(paramName);
    if (lo.find("distort") != std::string::npos || lo.find("refract") != std::string::npos ||
        lo.find("fade") != std::string::npos || lo.find("fog") != std::string::npos ||
        lo.find("screen") != std::string::npos || lo.find("mask") != std::string::npos ||
        lo.find("uv") != std::string::npos || lo.find("offset") != std::string::npos) {
        return false;
    }
    return (lo.find("color") != std::string::npos || lo.find("col") != std::string::npos ||
            lo.find("emissive") != std::string::npos || lo.find("tint") != std::string::npos ||
            lo.find("glow") != std::string::npos || lo.find("rim") != std::string::npos ||
            lo.find("core") != std::string::npos || lo.find("fire") != std::string::npos ||
            lo.find("flame") != std::string::npos || lo.find("aura") != std::string::npos);
}

static bool IsScreenGlareAsset(const std::string& name) {
    std::string lo = ToLowerStr(name);
    return (lo.find("search_aura") != std::string::npos ||
            lo.find("screen") != std::string::npos ||
            lo.find("lens") != std::string::npos ||
            lo.find("flare") != std::string::npos ||
            lo.find("flash") != std::string::npos ||
            lo.find("fog") != std::string::npos ||
            lo.find("distort") != std::string::npos ||
            lo.find("smoke") != std::string::npos ||
            lo.find("dust") != std::string::npos ||
            lo.find("light") != std::string::npos ||
            lo.find("blur") != std::string::npos);
}

static std::string ReadFName(int32_t nameIdx) {
    if (!g_status.gNamesAddr || nameIdx < 0 || nameIdx > 2000000) return "";
    uintptr_t arrayAddr = g_status.gNamesAddr;
    if (!g_gnamesIsInline) {
        if (!SafeReadPtr(g_status.gNamesAddr, &arrayAddr) || !FastValidPtr(arrayAddr)) return "";
    }
    int chunkIdx = nameIdx / 16384;
    int withinIdx = nameIdx % 16384;
    if (chunkIdx < 0 || chunkIdx >= 128) return "";
    uintptr_t chunkPtr = 0;
    if (!SafeReadPtr(arrayAddr + static_cast<size_t>(chunkIdx) * 8, &chunkPtr) || !FastValidPtr(chunkPtr)) return "";
    uintptr_t entryPtr = 0;
    if (!SafeReadPtr(chunkPtr + static_cast<size_t>(withinIdx) * 8, &entryPtr) || !FastValidPtr(entryPtr)) return "";
    char buf[128]{};
    if (!SafeReadAscii(entryPtr + g_fnameStrOffset, buf, sizeof(buf))) return "";
    return std::string(buf);
}

static std::string GetUObjectName(uintptr_t obj) {
    int32_t idx = 0;
    if (!SafeReadI32(obj + g_fobjectNameOffset, &idx)) return "";
    return ReadFName(idx);
}

static std::string GetUObjectClassName(uintptr_t obj) {
    uintptr_t cls = 0;
    if (!SafeReadPtr(obj + g_fobjectClassOffset, &cls) || !FastValidPtr(cls)) return "";
    return GetUObjectName(cls);
}

static uintptr_t GetUObjectOuter(uintptr_t obj) {
    uintptr_t outer = 0;
    if (!SafeReadPtr(obj + g_fobjectOuterOffset, &outer)) return 0;
    return outer;
}

static bool ScanDataSectionForGNames() {
    uintptr_t base = g_status.moduleBase;
    if (!base) return false;

    if (KAKAROT_V212_GNAMES_RVA < g_status.moduleSize) {
        uintptr_t cand = base + KAKAROT_V212_GNAMES_RVA;
        uintptr_t ptr = 0, chunk0 = 0;
        int so = 0;
        if (SafeReadPtr(cand, &ptr) && SafeReadPtr(ptr, &chunk0) && TestChunk0ForGNames(chunk0, &so)) {
            g_status.gNamesAddr = cand;
            g_gnamesIsInline = false;
            g_fnameStrOffset = so;
            return true;
        }
    }

    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto* nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        if ((sec[s].Characteristics & IMAGE_SCN_MEM_WRITE) == 0) continue;
        uintptr_t secStart = base + sec[s].VirtualAddress;
        size_t    secSize  = sec[s].Misc.VirtualSize;
        if (secSize < 0x1000) continue;

        for (size_t off = 0; off + 0x18 <= secSize; off += 8) {
            uintptr_t addr = secStart + off;
            uintptr_t ptr = 0;
            if (!SafeReadPtr(addr, &ptr) || ptr < 0x10000000 || ptr > 0x7FFFFFFFFFFF) continue;
            if (ptr >= base && ptr < base + g_status.moduleSize) continue;

            int so = 0;
            if (TestChunk0ForGNames(ptr, &so)) {
                g_status.gNamesAddr = addr;
                g_gnamesIsInline = true;
                g_fnameStrOffset = so;
                return true;
            }
            uintptr_t chunk0 = 0;
            if (SafeReadPtr(ptr, &chunk0) && TestChunk0ForGNames(chunk0, &so)) {
                g_status.gNamesAddr = addr;
                g_gnamesIsInline = false;
                g_fnameStrOffset = so;
                return true;
            }
        }
    }
    return false;
}

static void SafeScanInternal() {
    HMODULE hMod = GetModuleHandleA(nullptr);
    if (!hMod) return;
    MODULEINFO mi{};
    if (!GetModuleInformation(GetCurrentProcess(), hMod, &mi, sizeof(mi))) return;

    g_status.moduleBase = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    g_status.moduleSize = static_cast<size_t>(mi.SizeOfImage);

    if (KAKAROT_V212_GWORLD_RVA < g_status.moduleSize) {
        g_status.gWorldAddr = g_status.moduleBase + KAKAROT_V212_GWORLD_RVA;
    }
    if (KAKAROT_V212_GOBJECTS_RVA < g_status.moduleSize) {
        g_status.gObjectsAddr = g_status.moduleBase + KAKAROT_V212_GOBJECTS_RVA;
        g_gobjectsPtr = g_status.gObjectsAddr;
        g_gobjectsNum = g_status.gObjectsAddr + 0x14;
    }

    ScanDataSectionForGNames();

    g_status.scanned = true;
    int found = (g_status.gWorldAddr ? 1 : 0) + (g_status.gObjectsAddr ? 1 : 0) + (g_status.gNamesAddr ? 1 : 0);
    g_status.statusMsg = "v9.2 Ready (" + std::to_string(found) + "/3 globals verified)!";
    BootLog::Write(g_status.statusMsg);
}


// ==================== v9.0 NEW GLOBALS & POD HELPERS ====================
static size_t    g_charMeshOff          = 0x398; // Verified Character::Mesh (+0x398)
static size_t    g_buffStructOff        = 0;     // ATCharacterBuffTable::Buff
static size_t    g_effectVal1Off        = 0;     // ATCharacterBuff::EffectValue1
static uintptr_t g_defaultGameplayStatics = 0;
static uintptr_t g_fnSpawnEmitterAttached = 0;
static uintptr_t g_fnDeactivate           = 0;
static uintptr_t g_fnSetVisibility        = 0;
static uintptr_t g_fnActivate             = 0;
static int32_t   g_seaOffAutoAct          = -1;
static uintptr_t g_spawnedEnemyFireComp   = 0;
static uintptr_t g_spawnedEnemyFireActor  = 0;

// Verified AT_Character & ATActGuard offsets from KakarotModMenu_COMPONENTS_scout.log
static constexpr size_t OFF_CHAR_TARGET_PTR        = 0xC98;
static constexpr size_t OFF_CHAR_AURA_ACTIVE       = 0xC20;
static constexpr size_t OFF_CHAR_CUR_ACTION_ID     = 0xAA1;
static constexpr size_t OFF_CHAR_PREV_ACTION_ID    = 0xAA2;
static constexpr size_t OFF_CHAR_IGNORE_BREAK_HEAL = 0x9F0;
static constexpr size_t OFF_GUARD_START_TIME       = 0xB8;
static constexpr size_t OFF_GUARD_MOMENT_AVOID_ON  = 0xBC;
static constexpr size_t OFF_GUARD_MOMENT_AVOID_TM  = 0xC0;

struct OrigGuardBackup {
    uint8_t origMomentOn;
    float   origMomentTime;
};
static std::vector<uintptr_t> g_cachedGuardObjs;
static std::unordered_map<uintptr_t, OrigGuardBackup> g_origGuardMap;
static float   g_guardRefreshTimer  = 0.0f;
static float   g_parryCooldown      = 0.0f;
static float   g_guardRecentTimer   = 0.0f;
static uint8_t g_lastPlayerActionId = 0;

// ==================== v9.2 VERIFIED OFFSETS & CONTAINERS ====================
static constexpr size_t OFF_CHAR_STATUS_CMP        = 0x8E0;
static constexpr size_t OFF_CHAR_HEALTH_CMP        = 0x900;
static constexpr size_t OFF_CHAR_SPARKING_CMP      = 0x980;
static constexpr size_t OFF_CHAR_MOVE_STATE        = 0xF30;
static constexpr size_t OFF_MOVESTATE_MOVEPARAM    = 0x200;
static constexpr size_t OFF_MP_STEP_START_SPD      = 0x2B8;
static constexpr size_t OFF_MP_STEP_LOOP_SPD       = 0x2BC;
static constexpr size_t OFF_MP_STEP_END_SPD        = 0x2C0;
static constexpr size_t OFF_MP_STEP_START_WAIT     = 0x2CC;
static constexpr size_t OFF_MP_STEP_START_RATE     = 0x2D0;
static constexpr size_t OFF_MP_STEP_END_WAIT       = 0x2D4;

struct OrigMoveParamBackup {
    float startSpd, loopSpd, endSpd;
    float startWait, startRate, endWait;
};
static std::unordered_map<uintptr_t, OrigMoveParamBackup> g_origMoveParamMap;

// Ki Blast Barrage (1x -> 10x)
static std::vector<CachedMontage> g_cachedKiMontages;
static std::unordered_map<uintptr_t, float> g_origKiMontageMap;
static float g_kiBarrageHoldSec = 0.0f;
static float g_kiCacheTimer     = 0.0f;

// True Enemy HP Multiplier
static std::unordered_map<uintptr_t, double> g_origEnemyHpBuffMap;
static std::vector<uintptr_t>                g_cachedEnemyHpBuffAddrs;
static std::unordered_map<uintptr_t, float>  g_scaledEnemyHpActors;
static float g_enemyHpTimer     = 0.0f;
static float g_lastEnemyHpMult  = 1.0f;

// Full-Ki -> Surge & Extended / Permanent Surge
static uintptr_t g_lastSparkComp    = 0;
static size_t    g_sparkGaugeOff    = 0;
static float     g_sparkGaugeMax    = 100.0f;
static float     g_sparkPrevSnap[80]{};
static bool      g_sparkHasSnap     = false;
static float     g_sparkLastVal     = -1.0f;

static int       g_processEventIdx        = -1;

// Reflected SpawnEmitterAttached parameter offsets
static int32_t g_seaParmsSize = 0x50;
static int32_t g_seaOffTemplate = 0x00;
static int32_t g_seaOffAttach   = 0x08;
static int32_t g_seaOffScale    = 0x30;
static int32_t g_seaOffLocType  = 0x3C;
static int32_t g_seaOffAutoDest = 0x3D;
static int32_t g_seaOffReturn   = 0x40;
static bool    g_seaParmsResolved = false;

static uintptr_t   g_spawnedFireComp    = 0;
static uintptr_t   g_spawnedFirePawn    = 0;
static int         g_spawnedFireStyle   = -1;
static std::string g_spawnedFirePsName  = "";

struct CachedFireTarget {
    uintptr_t  obj;
    TargetKind kind;
    uintptr_t  matVecArrData;
    int        matVecIndices[8];
    int        matVecCount;
};
static std::vector<CachedFireTarget> g_cachedFireTargets;
static float g_fireCacheTimer = 0.0f;

struct OutfitBackup {
    float rgba[4];
};
struct CachedOutfitMat {
    uintptr_t   obj;
    std::string nameLo;
    int         partIdx; // 0=body, 1=pants, 2=obi, 3=cloth, 4=boots, 5=turban/hair
    uintptr_t   arrData;
    int         paramIndices[4];
    int         paramCount;
};
static std::vector<CachedOutfitMat> g_cachedOutfits;
static std::unordered_map<uint64_t, OutfitBackup> g_origOutfitMap;
static float g_outfitRefreshTimer = 0.0f;

struct CachedBuffRow {
    uintptr_t floatAddr;
    float     origVal;
};
static std::vector<CachedBuffRow> g_cachedBreakRows;
static std::unordered_map<uintptr_t, float> g_origBuffValMap;
static float g_buffRefreshTimer = 0.0f;
static float g_lastBreakMult    = 1.0f;

// Pure POD SEH helpers (strictly zero C++ unwinding inside __try!)
static bool SafeReadMatVecColorPOD(uintptr_t arrData, int idx, float outRgba[4]) {
    if (!FastValidPtr(arrData) || idx < 0) return false;
    __try {
        const float* lc = reinterpret_cast<const float*>(arrData + static_cast<size_t>(idx) * 0x30 + 0x10);
        outRgba[0] = lc[0]; outRgba[1] = lc[1]; outRgba[2] = lc[2]; outRgba[3] = lc[3];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeWriteMatVecColorPOD(uintptr_t arrData, int idx, const float rgba[4]) {
    if (!FastValidPtr(arrData) || idx < 0) return false;
    __try {
        float* lc = reinterpret_cast<float*>(arrData + static_cast<size_t>(idx) * 0x30 + 0x10);
        lc[0] = rgba[0]; lc[1] = rgba[1]; lc[2] = rgba[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static int SafeFindProcessEventIdxPOD(uintptr_t obj, uintptr_t modBase, size_t modSize) {
    if (!FastValidPtr(obj)) return -1;
    __try {
        uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(obj);
        if (!FastValidPtr(vtable)) return -1;
        // Scan UE4.21 standard ProcessEvent window [58..72] for FUNC_Native (0x00000400) check
        for (int idx = 58; idx <= 72; ++idx) {
            uintptr_t fn = *reinterpret_cast<const uintptr_t*>(vtable + static_cast<size_t>(idx) * 8);
            if (fn < modBase || fn >= modBase + modSize) continue;
            const uint8_t* code = reinterpret_cast<const uint8_t*>(fn);
            for (int b = 0; b < 220; ++b) {
                if (code[b] == 0x00 && code[b + 1] == 0x04 && code[b + 2] == 0x00 && code[b + 3] == 0x00) {
                    return idx;
                }
            }
        }
        // Safe fallback to UE4.21 default ProcessEvent vtable slot 64 (0x200 / 8) if in module
        uintptr_t fn64 = *reinterpret_cast<const uintptr_t*>(vtable + 64 * 8);
        if (fn64 >= modBase && fn64 < modBase + modSize) return 64;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return -1;
}

static bool SafeCallProcessEventPOD(uintptr_t obj, uintptr_t fn, void* parms, int vIdx) {
    if (!FastValidPtr(obj) || !FastValidPtr(fn) || vIdx < 0) return false;
    __try {
        uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(obj);
        if (!FastValidPtr(vtable)) return false;
        uintptr_t peAddr = *reinterpret_cast<const uintptr_t*>(vtable + static_cast<size_t>(vIdx) * 8);
        if (!FastValidPtr(peAddr)) return false;
        using ProcessEventFn = void(__fastcall*)(void*, void*, void*);
        reinterpret_cast<ProcessEventFn>(peAddr)(reinterpret_cast<void*>(obj), reinterpret_cast<void*>(fn), parms);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeReadDataTableRowMapPOD(uintptr_t dtObj, uintptr_t* outData, int32_t* outNum) {
    if (!FastValidPtr(dtObj)) return false;
    __try {
        uintptr_t data = *reinterpret_cast<const uintptr_t*>(dtObj + 0x30);
        int32_t   num  = *reinterpret_cast<const int32_t*>(dtObj + 0x38);
        if (FastValidPtr(data) && num > 0 && num < 50000) {
            *outData = data;
            *outNum  = num;
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

template <typename Fn>
static void ForEachUObject(Fn&& cb) {
    if (!g_gobjectsPtr || !g_status.gNamesAddr) return;
    uintptr_t chunks = 0;
    int32_t numEl = 0;
    if (!SafeReadPtr(g_gobjectsPtr, &chunks) || !SafeReadI32(g_gobjectsNum, &numEl)) return;
    if (!FastValidPtr(chunks) || numEl <= 0 || numEl > 2500000) return;
    const int32_t perChunk = 65536;
    for (int32_t i = 0; i < numEl; ++i) {
        int32_t cIdx = i / perChunk;
        int32_t inIdx = i % perChunk;
        uintptr_t chunk = 0;
        if (!SafeReadPtr(chunks + static_cast<size_t>(cIdx) * 8, &chunk) || !FastValidPtr(chunk)) continue;
        uintptr_t obj = 0;
        if (!SafeReadPtr(chunk + static_cast<size_t>(inIdx) * 24, &obj)) continue;
        if (FastValidPtr(obj)) cb(obj);
    }
}

static void ResolveUE4ReflectionOffsets() {
    if (g_reflectionDone || !g_status.gNamesAddr || !g_gobjectsPtr) return;
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        std::string nm  = GetUObjectName(obj);

        if (cls == "GameplayStatics" && nm.find("Default__") != std::string::npos) {
            g_defaultGameplayStatics = obj;
        } else if (cls == "Function") {
            uintptr_t outer = GetUObjectOuter(obj);
            std::string onm = FastValidPtr(outer) ? GetUObjectName(outer) : "";
            if (nm == "SpawnEmitterAttached" && onm == "GameplayStatics") {
                g_fnSpawnEmitterAttached = obj;
            } else if (nm == "Deactivate" && onm == "ActorComponent") {
                g_fnDeactivate = obj;
            } else if (nm == "SetVisibility" && onm == "SceneComponent") {
                g_fnSetVisibility = obj;
            } else if (nm == "Activate" && onm == "ActorComponent") {
                g_fnActivate = obj;
            }
        }

        if (cls != "FloatProperty" && cls != "ObjectProperty" && cls != "StructProperty" &&
            cls != "BoolProperty" && cls != "ByteProperty" && cls != "EnumProperty") return;
        uintptr_t outer = GetUObjectOuter(obj);
        if (!FastValidPtr(outer)) return;
        std::string onm = GetUObjectName(outer);
        int32_t off44 = 0;
        if (!SafeReadI32(obj + 0x44, &off44) || off44 < 0 || off44 > 0x2000) return;

        if (cls == "FloatProperty") {
            if (!g_timeDilationOff && nm == "TimeDilation" && onm.find("WorldSettings") != std::string::npos) {
                g_timeDilationOff = static_cast<size_t>(off44);
            } else if (!g_customTimeDilOff && nm == "CustomTimeDilation" && onm == "Actor") {
                g_customTimeDilOff = static_cast<size_t>(off44);
            } else if (!g_montageRateOff && nm == "RateScale" && (onm == "AnimSequenceBase" || onm == "AnimMontage")) {
                g_montageRateOff = static_cast<size_t>(off44);
            } else if (!g_maxWalkSpeedOff && nm == "MaxWalkSpeed" && onm == "CharacterMovementComponent") {
                g_maxWalkSpeedOff = static_cast<size_t>(off44);
            } else if (!g_maxFlySpeedOff && nm == "MaxFlySpeed" && onm == "CharacterMovementComponent") {
                g_maxFlySpeedOff = static_cast<size_t>(off44);
            } else if (!g_effectVal1Off && nm == "EffectValue1" && onm == "ATCharacterBuff") {
                g_effectVal1Off = static_cast<size_t>(off44);
            }
        } else if (cls == "ObjectProperty") {
            if (!g_pawnControllerOff && nm == "Controller" && onm == "Pawn") {
                g_pawnControllerOff = static_cast<size_t>(off44);
            } else if (nm == "Mesh" && onm == "Character") {
                g_charMeshOff = static_cast<size_t>(off44);
            }
        } else if (cls == "StructProperty") {
            if (!g_buffStructOff && nm == "Buff" && onm.find("CharacterBuffTable") != std::string::npos) {
                g_buffStructOff = static_cast<size_t>(off44);
            }
        }

        // Reflect SpawnEmitterAttached parameter offsets dynamically!
        if (onm == "SpawnEmitterAttached") {
            if (nm == "EmitterTemplate")       { g_seaOffTemplate = off44; g_seaParmsResolved = true; }
            else if (nm == "AttachToComponent"){ g_seaOffAttach   = off44; }
            else if (nm == "Scale")            { g_seaOffScale    = off44; }
            else if (nm == "LocationType")     { g_seaOffLocType  = off44; }
            else if (nm == "bAutoDestroy")     { g_seaOffAutoDest = off44; }
            else if (nm == "bAutoActivate")    { g_seaOffAutoAct  = off44; }
            else if (nm == "ReturnValue")      { g_seaOffReturn   = off44; g_seaParmsSize = off44 + 8; }
        }
    });

    if (g_defaultGameplayStatics && g_processEventIdx < 0) {
        g_processEventIdx = SafeFindProcessEventIdxPOD(g_defaultGameplayStatics, g_status.moduleBase, g_status.moduleSize);
        BootLog::Write("ProcessEvent vtable idx = " + std::to_string(g_processEventIdx));
    }

    if (g_timeDilationOff || g_customTimeDilOff || g_montageRateOff) {
        g_reflectionDone = true;
    }
}

static std::string GetOwnerParticleSystemName(uintptr_t obj) {
    uintptr_t cur = GetUObjectOuter(obj);
    for (int depth = 0; depth < 6 && FastValidPtr(cur); ++depth) {
        if (GetUObjectClassName(cur) == "ParticleSystem") {
            return GetUObjectName(cur);
        }
        cur = GetUObjectOuter(cur);
    }
    return "";
}

static std::string FriendlyCharName(const std::string& raw) {
    if (raw.find("cpl001") != std::string::npos) return "Goku (" + raw + ")";
    if (raw.find("cpl002") != std::string::npos) return "Gohan (" + raw + ")";
    if (raw.find("cpl003") != std::string::npos) return "Vegeta (" + raw + ")";
    if (raw.find("cpl011") != std::string::npos) return "Piccolo (" + raw + ")";
    if (raw.find("cpl012") != std::string::npos) return "Raditz (" + raw + ")";
    if (raw.find("cpl013") != std::string::npos) return "Cell (" + raw + ")";
    if (raw.find("cpl018") != std::string::npos) return "Android 17 (" + raw + ")";
    if (raw.find("cpl019") != std::string::npos) return "Android 18 (" + raw + ")";
    if (raw.find("cpl021") != std::string::npos) return "Nappa (" + raw + ")";
    if (raw.find("cpl028") != std::string::npos) return "Future Trunks (" + raw + ")";
    if (raw.find("cpl043") != std::string::npos) return "Vegito (" + raw + ")";
    if (raw.find("cpl027") != std::string::npos) return "Bardock (" + raw + ")";
    if (raw.find("cpl006") != std::string::npos) return "Krillin (" + raw + ")";
    if (raw.find("cpl005") != std::string::npos) return "Frieza (" + raw + ")";
    if (raw.find("cpl067") != std::string::npos) return "Beerus (" + raw + ")";
    if (raw.find("cpl038") != std::string::npos || raw.find("cpl037") != std::string::npos) return "Majin Buu (" + raw + ")";
    return raw;
}

static void DetectActivePlayerPawn() {
    if (!g_status.gNamesAddr || !g_gobjectsPtr || !g_pawnControllerOff) return;
    uintptr_t foundPawn = 0;
    std::string foundCls;
    ForEachUObject([&](uintptr_t obj) {
        if (foundPawn) return;
        std::string cls = GetUObjectClassName(obj);
        if (cls.find("AT_Character_") == std::string::npos && cls.find("cpl0") == std::string::npos) return;
        if (GetUObjectName(obj).find("Default__") != std::string::npos) return;
        uintptr_t ctrl = 0;
        if (SafeReadPtr(obj + g_pawnControllerOff, &ctrl) && FastValidPtr(ctrl)) {
            std::string ccls = GetUObjectClassName(ctrl);
            if (ccls.find("PlayerController") != std::string::npos) {
                foundPawn = obj;
                foundCls = cls;
            }
        }
    });
    if (foundPawn != g_playerPawn) {
        g_playerPawn = foundPawn;
        if (g_modState.liveFire.enabled) g_modState.liveFire.dirtyRespawn = true;
    }
    if (foundPawn && g_modState.detectedCharCode != foundCls) {
        g_modState.detectedCharCode = foundCls;
        g_modState.detectedCharName = FriendlyCharName(foundCls);
        g_modState.cacheDirty = true;
    }
}

static bool IsCharInCurrentBattle(const std::string& charCode) {
    if (charCode.empty()) return false;
    for (const auto& ac : g_activeBattleChars) {
        if (ac.find(charCode) != std::string::npos) return true;
    }
    return false;
}

static bool SlotMatchesAsset(const TargetSlot& sl, const std::string& name) {
    if (!sl.ueAssetPrefix.empty() && name.find(sl.ueAssetPrefix) != std::string::npos) return true;
    if (!sl.firePrefix.empty() && name.find(sl.firePrefix) != std::string::npos) return true;
    if (sl.isEnemySlot && !sl.charCode.empty() && IsCharInCurrentBattle(sl.charCode)) {
        if (name.find("charge_sign_enemy") != std::string::npos || name.find("phese01_aura") != std::string::npos) {
            return true;
        }
    }
    return false;
}

static int FindSlotForAuraName(const std::string& name) {
    if (g_modState.selectedSlot >= 0 && g_modState.selectedSlot < static_cast<int>(g_modState.slots.size())) {
        const auto& sel = g_modState.slots[g_modState.selectedSlot];
        if (sel.assignedPreset >= 0 && SlotMatchesAsset(sel, name)) {
            return g_modState.selectedSlot;
        }
    }
    for (int s = 0; s < static_cast<int>(g_modState.slots.size()); ++s) {
        const auto& sl = g_modState.slots[s];
        if (!sl.charCode.empty() && sl.assignedPreset >= 0 && IsCharInCurrentBattle(sl.charCode) &&
            SlotMatchesAsset(sl, name)) {
            return s;
        }
    }
    for (int s = 0; s < static_cast<int>(g_modState.slots.size()); ++s) {
        const auto& sl = g_modState.slots[s];
        if (sl.assignedPreset >= 0 && SlotMatchesAsset(sl, name)) {
            return s;
        }
    }
    return -1;
}

static bool IsFireAssetName(const std::string& name) {
    std::string lo = ToLowerStr(name);
    return (lo.find("heat") != std::string::npos ||
            lo.find("flame") != std::string::npos ||
            lo.find("fire") != std::string::npos ||
            lo.find("dragonaura") != std::string::npos ||
            lo.find("dragon_aura") != std::string::npos ||
            lo.find("phese01") != std::string::npos ||
            lo.find("phase01") != std::string::npos ||
            lo.find("sp_aura") != std::string::npos ||
            lo.find("buff_aura") != std::string::npos ||
            lo.find("powerup_aura") != std::string::npos);
}

static void RefreshAuraCache() {
    g_cachedAuras.clear();
    g_activeBattleChars.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls.find("AT_Character_") != std::string::npos || cls.find("cpl0") != std::string::npos) {
            if (GetUObjectName(obj).find("Default__") == std::string::npos) {
                g_activeBattleChars.push_back(cls);
            }
        }
    });

    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls == "ParticleModuleColor" || cls == "ParticleModuleColorOverLife" || cls == "ParticleModuleColorScaleOverLife") {
            std::string psName = GetOwnerParticleSystemName(obj);
            if (psName.empty() || IsScreenGlareAsset(psName)) return;
            int s = FindSlotForAuraName(psName);
            if (s >= 0) {
                CachedAuraTarget t{};
                t.obj = obj; t.slotIndex = s; t.kind = TargetKind::ColorModule;
                t.isFlameLayer = IsFireAssetName(psName); t.lastAppliedScale = -1.0f;
                g_cachedAuras.push_back(t);
            }
        } else if (cls == "ParticleModuleSize" || cls == "ParticleModuleSizeScale") {
            std::string psName = GetOwnerParticleSystemName(obj);
            if (psName.empty() || IsScreenGlareAsset(psName)) return;
            int s = FindSlotForAuraName(psName);
            if (s >= 0) {
                if (g_origSizeMap.find(obj) == g_origSizeMap.end()) {
                    OrigSizeBackup bak{};
                    if (SafeCaptureSizeModulePOD(obj, &bak.arrData, &bak.count, bak.vals)) {
                        g_origSizeMap[obj] = bak;
                    }
                }
                if (g_origSizeMap.find(obj) != g_origSizeMap.end()) {
                    CachedAuraTarget t{};
                    t.obj = obj; t.slotIndex = s; t.kind = TargetKind::SizeModule;
                    t.isFlameLayer = IsFireAssetName(psName); t.lastAppliedScale = -1.0f;
                    g_cachedAuras.push_back(t);
                }
            }
        } else if (cls == "MaterialInstanceConstant") {
            std::string mName = GetUObjectName(obj);
            if (mName.empty() || IsScreenGlareAsset(mName)) return;
            if (mName.find("Aura") == std::string::npos && mName.find("aura") == std::string::npos) return;
            int s = FindSlotForAuraName(mName);
            if (s >= 0) {
                uintptr_t arrData = 0; int32_t arrNum = 0; int32_t nameIds[16]{};
                if (SafeReadMatVecParamsPOD(obj, &arrData, &arrNum, nameIds)) {
                    CachedAuraTarget t{};
                    t.obj = obj; t.slotIndex = s; t.kind = TargetKind::MaterialInst;
                    t.isFlameLayer = true; t.matVecArrData = arrData; t.matVecCount = 0; t.lastAppliedScale = -1.0f;
                    for (int i = 0; i < arrNum && t.matVecCount < 8; ++i) {
                        if (IsColorParamName(ReadFName(nameIds[i]))) t.matVecIndices[t.matVecCount++] = i;
                    }
                    if (t.matVecCount > 0) g_cachedAuras.push_back(t);
                }
            }
        }
    });
}

// ==================== v9.0 LIVE DUAL-AURA FIRE SPAWNER ====================
static void DespawnSingleFireComp(uintptr_t& comp) {
    if (comp && g_processEventIdx >= 0) {
        if (g_fnDeactivate) {
            uint8_t emptyParms[16]{};
            SafeCallProcessEventPOD(comp, g_fnDeactivate, emptyParms, g_processEventIdx);
        }
        if (g_fnSetVisibility) {
            struct { bool bNewVis; bool bPropagate; } visParms = { false, true };
            SafeCallProcessEventPOD(comp, g_fnSetVisibility, &visParms, g_processEventIdx);
        }
    }
    comp = 0;
}

static void DespawnCurrentFireAura() {
    DespawnSingleFireComp(g_spawnedFireComp);
    DespawnSingleFireComp(g_spawnedEnemyFireComp);
    g_spawnedFirePawn = 0;
    g_spawnedEnemyFireActor = 0;
    g_spawnedFireStyle = -1;
    g_modState.liveFire.liveStatus = "OFF";
}

static uintptr_t SpawnFireOnActorMesh(uintptr_t actor, uintptr_t psObj, float sc) {
    uintptr_t meshComp = 0;
    if (!actor || !psObj || !SafeReadPtr(actor + g_charMeshOff, &meshComp) || !FastValidPtr(meshComp)) return 0;

    uint8_t parms[128]{};
    *reinterpret_cast<uintptr_t*>(parms + g_seaOffTemplate) = psObj;
    *reinterpret_cast<uintptr_t*>(parms + g_seaOffAttach)   = meshComp;
    float* scPtr = reinterpret_cast<float*>(parms + g_seaOffScale);
    scPtr[0] = sc; scPtr[1] = sc; scPtr[2] = sc;
    parms[g_seaOffLocType]  = 0; // KeepRelativeOffset
    parms[g_seaOffAutoDest] = 0; // false (stay alive!)
    if (g_seaOffAutoAct >= 0 && g_seaOffAutoAct < 120) {
        parms[g_seaOffAutoAct] = 1; // bAutoActivate = true!
    }

    if (!SafeCallProcessEventPOD(g_defaultGameplayStatics, g_fnSpawnEmitterAttached, parms, g_processEventIdx)) {
        return 0;
    }
    uintptr_t retComp = *reinterpret_cast<uintptr_t*>(parms + g_seaOffReturn);
    if (!FastValidPtr(retComp)) return 0;

    // Explicitly Activate(true) & SetVisibility(true, true) so the fire aura immediately renders!
    if (g_fnActivate) {
        struct { bool bReset; } actParms = { true };
        SafeCallProcessEventPOD(retComp, g_fnActivate, &actParms, g_processEventIdx);
    }
    if (g_fnSetVisibility) {
        struct { bool bNewVis; bool bPropagate; } visParms = { true, true };
        SafeCallProcessEventPOD(retComp, g_fnSetVisibility, &visParms, g_processEventIdx);
    }
    return retComp;
}

static void RefreshFireColorCache() {
    g_cachedFireTargets.clear();
    if (g_spawnedFirePsName.empty() || !g_status.gObjectsAddr || !g_status.gNamesAddr) return;
    std::string psLo = ToLowerStr(g_spawnedFirePsName);
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls == "ParticleModuleColor" || cls == "ParticleModuleColorOverLife" || cls == "ParticleModuleColorScaleOverLife") {
            std::string own = GetOwnerParticleSystemName(obj);
            if (!own.empty() && ToLowerStr(own) == psLo) {
                CachedFireTarget t{};
                t.obj = obj; t.kind = TargetKind::ColorModule;
                g_cachedFireTargets.push_back(t);
            }
        } else if (cls == "MaterialInstanceConstant") {
            std::string mLo = ToLowerStr(GetUObjectName(obj));
            bool matchMat = false;
            if (psLo.find("dragonaura") != std::string::npos && mLo.find("dragon_aura") != std::string::npos) matchMat = true;
            else if (psLo.find("heatup") != std::string::npos && (mLo.find("heat_inner") != std::string::npos || mLo.find("heat_outer") != std::string::npos || mLo.find("heatup") != std::string::npos)) matchMat = true;
            else if (psLo.find("phase01") != std::string::npos && mLo.find("phese01_aura") != std::string::npos) matchMat = true;
            else if (psLo.find("ssg_aura") != std::string::npos && mLo.find("ssg_aura") != std::string::npos) matchMat = true;
            else if (psLo.find("charge_aura_heat") != std::string::npos && mLo.find("aura_heat") != std::string::npos) matchMat = true;

            if (matchMat && !IsScreenGlareAsset(mLo)) {
                uintptr_t arrData = 0; int32_t arrNum = 0; int32_t nameIds[16]{};
                if (SafeReadMatVecParamsPOD(obj, &arrData, &arrNum, nameIds)) {
                    CachedFireTarget t{};
                    t.obj = obj; t.kind = TargetKind::MaterialInst; t.matVecArrData = arrData; t.matVecCount = 0;
                    for (int i = 0; i < arrNum && t.matVecCount < 8; ++i) {
                        if (IsColorParamName(ReadFName(nameIds[i]))) t.matVecIndices[t.matVecCount++] = i;
                    }
                    if (t.matVecCount > 0) g_cachedFireTargets.push_back(t);
                }
            }
        }
    });
}

static void UpdateLiveFireAura(float deltaSec) {
    bool wantPlayer = g_modState.liveFire.enabled;
    bool wantEnemy  = g_modState.liveFire.spawnOnEnemy;
    if (!wantPlayer && !wantEnemy) {
        if (g_spawnedFireComp || g_spawnedEnemyFireComp) DespawnCurrentFireAura();
        return;
    }
    if (!g_playerPawn || !g_defaultGameplayStatics || !g_fnSpawnEmitterAttached || g_processEventIdx < 0) return;

    uintptr_t targetEnemy = 0;
    if (wantEnemy) {
        SafeReadPtr(g_playerPawn + OFF_CHAR_TARGET_PTR, &targetEnemy);
        if (!FastValidPtr(targetEnemy) || targetEnemy == g_playerPawn) targetEnemy = 0;
    }
    if (!wantPlayer && g_spawnedFireComp) {
        DespawnSingleFireComp(g_spawnedFireComp);
        g_spawnedFirePawn = 0;
    }
    if (!wantEnemy && g_spawnedEnemyFireComp) {
        DespawnSingleFireComp(g_spawnedEnemyFireComp);
        g_spawnedEnemyFireActor = 0;
    }

    bool needPlayerSpawn = wantPlayer && (!g_spawnedFireComp || g_spawnedFirePawn != g_playerPawn ||
                           g_spawnedFireStyle != g_modState.liveFire.styleIndex || g_modState.liveFire.dirtyRespawn);
    bool needEnemySpawn  = wantEnemy && targetEnemy && (!g_spawnedEnemyFireComp || g_spawnedEnemyFireActor != targetEnemy ||
                           g_spawnedFireStyle != g_modState.liveFire.styleIndex || g_modState.liveFire.dirtyRespawn);
    bool needSpawn = (needPlayerSpawn || needEnemySpawn);
    if (needSpawn) {
        g_modState.liveFire.dirtyRespawn = false;
        DespawnCurrentFireAura();

        static const char* kFireAssets[7] = {
            "PS_DragonAura_Orange",
            "PS_ACA_SuperS_HeatUp_LP",
            "PS_skill_cmn_phase01_sign_00_LP",
            "PS_skill_cmn_ssg_aura_00_LP",
            "PS_skill_cmn_charge_aura_heat_01_00",
            "PS_ACA_SSGSS_HeatUp_LP",
            "PS_ACA_Kaio_HeatUp_LP"
        };
        int wantIdx = g_modState.liveFire.styleIndex;
        if (wantIdx < 0 || wantIdx >= 7) wantIdx = 0;

        uintptr_t chosenPS = 0;
        uintptr_t fallbackPS = 0;
        std::string chosenName, fallbackName;
        ForEachUObject([&](uintptr_t obj) {
            if (chosenPS) return;
            if (GetUObjectClassName(obj) != "ParticleSystem") return;
            std::string nm = GetUObjectName(obj);
            if (nm == kFireAssets[wantIdx]) {
                chosenPS = obj; chosenName = nm;
            } else if (!fallbackPS) {
                for (int k = 0; k < 7; ++k) {
                    if (nm == kFireAssets[k]) { fallbackPS = obj; fallbackName = nm; break; }
                }
            }
        });
        if (!chosenPS) { chosenPS = fallbackPS; chosenName = fallbackName; }

        if (chosenPS) {
            g_spawnedFireStyle  = wantIdx;
            g_spawnedFirePsName = chosenName;
            if (wantPlayer) {
                uintptr_t retComp = SpawnFireOnActorMesh(g_playerPawn, chosenPS, g_modState.liveFire.scale);
                if (retComp) {
                    g_spawnedFireComp = retComp;
                    g_spawnedFirePawn = g_playerPawn;
                    SafeWriteU8(g_playerPawn + OFF_CHAR_AURA_ACTIVE, 1);
                }
            }
            if (wantEnemy && targetEnemy) {
                uintptr_t eComp = SpawnFireOnActorMesh(targetEnemy, chosenPS, g_modState.liveFire.scale);
                if (eComp) {
                    g_spawnedEnemyFireComp  = eComp;
                    g_spawnedEnemyFireActor = targetEnemy;
                    SafeWriteU8(targetEnemy + OFF_CHAR_AURA_ACTIVE, 1);
                }
            }
            RefreshFireColorCache();
            if (g_spawnedFireComp || g_spawnedEnemyFireComp) {
                std::string who = (g_spawnedFireComp && g_spawnedEnemyFireComp) ? "Player + Enemy" :
                                  (g_spawnedFireComp ? "Player" : "Boss/Enemy");
                g_modState.liveFire.liveStatus = "ACTIVE [" + who + "] (" + chosenName + ")";
            } else {
                g_modState.liveFire.liveStatus = "Waiting for battle target / fighter...";
            }
        } else {
            g_modState.liveFire.liveStatus = "No fire ParticleSystem loaded in this map yet";
        }
    }

    if (g_spawnedFireComp || g_spawnedEnemyFireComp) {
        g_fireCacheTimer -= deltaSec;
        if (g_fireCacheTimer <= 0.0f) {
            g_fireCacheTimer = 4.0f;
            RefreshFireColorCache();
        }
        const float* useCore  = g_modState.liveFire.coreRgb;
        const float* useOuter = g_modState.liveFire.outerRgb;
        if (g_modState.liveFire.syncColorShift &&
            g_modState.selectedPreset >= 0 && g_modState.selectedPreset < static_cast<int>(g_modState.presets.size())) {
            useCore  = g_modState.presets[g_modState.selectedPreset].flameCoreRgb;
            useOuter = g_modState.presets[g_modState.selectedPreset].flameOuterRgb;
        }
        float useInt = g_modState.liveFire.intensity;
        for (const auto& ft : g_cachedFireTargets) {
            if (ft.kind == TargetKind::ColorModule) {
                SafePatchColorModulePOD(ft.obj, useCore, useOuter, useInt);
            } else if (ft.kind == TargetKind::MaterialInst) {
                SafePatchMatVecIndicesPOD(ft.matVecArrData, ft.matVecIndices, ft.matVecCount, useCore, useOuter, useInt);
            }
        }
    }
}

// ==================== v9.0 OUTFIT / ATTIRE COLOR STUDIO ====================
static void RefreshOutfitCache() {
    g_cachedOutfits.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;
    ForEachUObject([&](uintptr_t obj) {
        if (GetUObjectClassName(obj) != "MaterialInstanceConstant") return;
        std::string nm = GetUObjectName(obj);
        std::string lo = ToLowerStr(nm);
        if (lo.find("_mt_inst") == std::string::npos) return;
        if (lo.find("cpl0") == std::string::npos) return;
        // Skip face/eyes/mouth so skin/eyes stay clean!
        if (lo.find("eye") != std::string::npos || lo.find("oral") != std::string::npos ||
            lo.find("head") != std::string::npos || lo.find("face") != std::string::npos) return;

        int partIdx = -1;
        if (lo.find("bodycloth") != std::string::npos || lo.find("_cloth_") != std::string::npos) partIdx = 3;
        else if (lo.find("_body_") != std::string::npos)   partIdx = 0;
        else if (lo.find("_pants_") != std::string::npos)  partIdx = 1;
        else if (lo.find("_obi_") != std::string::npos)    partIdx = 2;
        else if (lo.find("_boots_") != std::string::npos || lo.find("_foot_") != std::string::npos) partIdx = 4;
        else if (lo.find("_turban_") != std::string::npos || lo.find("_hair_") != std::string::npos) partIdx = 5;
        if (partIdx < 0) return;

        uintptr_t arrData = 0; int32_t arrNum = 0; int32_t nameIds[16]{};
        if (!SafeReadMatVecParamsPOD(obj, &arrData, &arrNum, nameIds)) return;

        CachedOutfitMat om{};
        om.obj = obj; om.nameLo = lo; om.partIdx = partIdx; om.arrData = arrData; om.paramCount = 0;
        for (int i = 0; i < arrNum && om.paramCount < 4; ++i) {
            std::string pn = ToLowerStr(ReadFName(nameIds[i]));
            if (pn.find("ambientdfctor") != std::string::npos) {
                om.paramIndices[om.paramCount++] = i;
                uint64_t key = (static_cast<uint64_t>(obj) << 4) | static_cast<uint64_t>(i & 0xF);
                if (g_origOutfitMap.find(key) == g_origOutfitMap.end()) {
                    OutfitBackup bak{};
                    if (SafeReadMatVecColorPOD(arrData, i, bak.rgba)) {
                        g_origOutfitMap[key] = bak;
                    }
                }
            }
        }
        if (om.paramCount > 0) g_cachedOutfits.push_back(om);
    });
}

static bool OutfitMatchesFilter(const std::string& nameLo) {
    int f = g_modState.outfit.charFilterIdx;
    if (f == 6) return true; // All Loaded
    if (f == 0) {
        std::string dc = ToLowerStr(g_modState.detectedCharCode);
        size_t pos = dc.find("cpl0");
        if (pos != std::string::npos && pos + 6 <= dc.size()) {
            return nameLo.find(dc.substr(pos, 6)) != std::string::npos;
        }
        return true;
    }
    static const char* kCodes[6] = { "", "cpl001", "cpl011", "cpl003", "cpl002", "cpl028" };
    return (f >= 1 && f <= 5) ? (nameLo.find(kCodes[f]) != std::string::npos) : true;
}

static void UpdateOutfitStudio(float deltaSec) {
    bool anyEnabled = false;
    for (int i = 0; i < 6; ++i) {
        if (g_modState.outfit.parts[i].enabled) anyEnabled = true;
    }
    if (!anyEnabled && !g_modState.outfit.resetRequested) return;

    g_outfitRefreshTimer -= deltaSec;
    if (g_cachedOutfits.empty() || g_outfitRefreshTimer <= 0.0f) {
        g_outfitRefreshTimer = 3.0f;
        RefreshOutfitCache();
    }

    if (g_modState.outfit.resetRequested) {
        g_modState.outfit.resetRequested = false;
        for (const auto& om : g_cachedOutfits) {
            for (int k = 0; k < om.paramCount; ++k) {
                int idx = om.paramIndices[k];
                uint64_t key = (static_cast<uint64_t>(om.obj) << 4) | static_cast<uint64_t>(idx & 0xF);
                auto it = g_origOutfitMap.find(key);
                if (it != g_origOutfitMap.end()) {
                    SafeWriteMatVecColorPOD(om.arrData, idx, it->second.rgba);
                }
            }
        }
        return;
    }

    for (const auto& om : g_cachedOutfits) {
        if (!OutfitMatchesFilter(om.nameLo)) continue;
        const OutfitPartConfig& cfg = g_modState.outfit.parts[om.partIdx];
        if (!cfg.enabled) continue;
        float rgba[4] = {
            cfg.rgb[0] * cfg.brightness,
            cfg.rgb[1] * cfg.brightness,
            cfg.rgb[2] * cfg.brightness,
            1.0f
        };
        for (int k = 0; k < om.paramCount; ++k) {
            SafeWriteMatVecColorPOD(om.arrData, om.paramIndices[k], rgba);
        }
    }
}

// ==================== v9.0 LIVE BREAK / STUN MULTIPLIER (BuffTable) ====================
static void RefreshBuffTableBreakRows() {
    g_cachedBreakRows.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr || !g_effectVal1Off) return;
    ForEachUObject([&](uintptr_t obj) {
        if (GetUObjectClassName(obj) != "DataTable") return;
        if (GetUObjectName(obj) != "BuffTable") return;
        uintptr_t mapData = 0; int32_t mapNum = 0;
        if (!SafeReadDataTableRowMapPOD(obj, &mapData, &mapNum)) return;
        for (int32_t i = 0; i < mapNum; ++i) {
            int32_t keyId = 0;
            uintptr_t rowPtr = 0;
            uintptr_t elemAddr = mapData + static_cast<size_t>(i) * 0x18;
            if (!SafeReadI32(elemAddr, &keyId) || !SafeReadPtr(elemAddr + 8, &rowPtr)) continue;
            if (!FastValidPtr(rowPtr)) continue;
            std::string rName = ReadFName(keyId);
            if (rName == "MODE_EASY_PL_BRK_DMG" || rName == "MODE_NORMAL_PL_BRK_DMG" || rName == "MODE_HARD_PL_BRK_DMG") {
                uintptr_t fAddr = rowPtr + g_buffStructOff + g_effectVal1Off;
                float val = 0.0f;
                if (SafeReadF32(fAddr, &val) && val > 0.05f && val < 50.0f) {
                    if (g_origBuffValMap.find(fAddr) == g_origBuffValMap.end()) {
                        g_origBuffValMap[fAddr] = val;
                    }
                    g_cachedBreakRows.push_back({ fAddr, g_origBuffValMap[fAddr] });
                }
            }
        }
    });
}

static void UpdateBreakMultiplier(float deltaSec) {
    float effMult = g_modState.breakDamageMult;
    if (g_modState.parry.enabled && g_modState.parry.activeStunLeft > 0.0f) {
        effMult *= g_modState.parry.parryStunMult;
    }
    bool active = (std::fabs(effMult - 1.0f) > 0.01f);
    if (!active && std::fabs(g_lastBreakMult - 1.0f) <= 0.01f) return;

    g_buffRefreshTimer -= deltaSec;
    if (g_cachedBreakRows.empty() || g_buffRefreshTimer <= 0.0f) {
        g_buffRefreshTimer = 5.0f;
        RefreshBuffTableBreakRows();
    }
    for (const auto& br : g_cachedBreakRows) {
        SafeWriteF32(br.floatAddr, br.origVal * effMult);
    }
    g_lastBreakMult = effMult;
}

// ==================== COMBAT MONTAGES (FIXED FOR VANILLA + LIKE A DRAGON!) ====================
static void RefreshCombatCache() {
    g_cachedMontages.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls == "AnimMontage" && g_montageRateOff) {
            std::string nm = ToLowerStr(GetUObjectName(obj));
            bool isDodge = (nm.find("step") != std::string::npos || nm.find("dodge") != std::string::npos ||
                            nm.find("avoid") != std::string::npos || nm.find("vanish") != std::string::npos ||
                            nm.find("skillmovedash") != std::string::npos || nm.find("offsetboost") != std::string::npos);
            bool isCombo = (!isDodge && (nm.find("_cmb_") != std::string::npos || nm.find("_scmb_") != std::string::npos ||
                            nm.find("_dcdrag_") != std::string::npos || nm.find("_dcbraw_") != std::string::npos ||
                            nm.find("_dcturtle_") != std::string::npos || nm.find("blowoffchase") != std::string::npos ||
                            nm.find("backatk") != std::string::npos || nm.find("btl_atk") != std::string::npos ||
                            nm.find("combo") != std::string::npos || nm.find("smash") != std::string::npos ||
                            nm.find("rush") != std::string::npos));
            if (isDodge || isCombo) {
                float rate = 1.0f;
                if (g_origMontageRateMap.find(obj) == g_origMontageRateMap.end()) {
                    if (SafeReadF32(obj + g_montageRateOff, &rate) && rate > 0.05f && rate < 10.0f) {
                        g_origMontageRateMap[obj] = rate;
                    }
                }
                auto it = g_origMontageRateMap.find(obj);
                if (it != g_origMontageRateMap.end()) {
                    g_cachedMontages.push_back({ obj, isDodge, it->second });
                }
            }
        } else if (cls.find("CharacterMovementComponent") != std::string::npos && g_maxWalkSpeedOff && g_maxFlySpeedOff) {
            if (g_playerPawn && GetUObjectOuter(obj) == g_playerPawn) {
                if (g_origMoveMap.find(obj) == g_origMoveMap.end()) {
                    float w = 0.0f, fl = 0.0f;
                    if (SafeReadF32(obj + g_maxWalkSpeedOff, &w) && SafeReadF32(obj + g_maxFlySpeedOff, &fl) && w > 50.0f) {
                        g_origMoveMap[obj] = { obj, w, fl };
                    }
                }
            }
        }
    });
}

static void FindWorldSettingsNow(uintptr_t uworld) {
    g_cachedWorld = uworld;
    g_cachedWorldSettings = 0;
    g_worldSettingsCls.clear();

    uintptr_t level = 0;
    if (SafeReadPtr(uworld + 0x30, &level) && FastValidPtr(level)) {
        for (size_t off = 0x1A0; off <= 0x360; off += 8) {
            uintptr_t cand = 0;
            if (!SafeReadPtr(level + off, &cand) || !FastValidPtr(cand)) continue;
            std::string cls = GetUObjectClassName(cand);
            if (cls.find("WorldSettings") == std::string::npos) continue;
            g_cachedWorldSettings = cand;
            g_worldSettingsCls = cls;
            return;
        }
    }

    if (g_status.gNamesAddr && g_gobjectsPtr) {
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            if (cls.find("WorldSettings") == std::string::npos) return;
            if (GetUObjectName(obj).find("Default__") != std::string::npos) return;
            if (level && GetUObjectOuter(obj) == level) {
                g_cachedWorldSettings = obj; g_worldSettingsCls = cls;
            } else if (!g_cachedWorldSettings) {
                g_cachedWorldSettings = obj; g_worldSettingsCls = cls;
            }
        });
    }
}

static void PollR3SlowMoToggle() {
    if (!g_modState.r3SlowMoToggle) { g_prevR3Down = false; return; }
    bool r3Down = false;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE xs{};
        if (XInputProxy::GetStateDirect(i, &xs) == ERROR_SUCCESS) {
            if (xs.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) { r3Down = true; break; }
        }
    }
    if (r3Down && !g_prevR3Down) g_modState.slowMoEnabled = !g_modState.slowMoEnabled;
    g_prevR3Down = r3Down;
}



// ==================== v9.2 INSTANT Z-VANISH / FLASH-STEP RECOVERY ====================
static void UpdateVanishRecovery(float /*deltaSec*/) {
    static bool wasVanishEnabled = false;
    if (!g_modState.vanish.enabled) {
        if (wasVanishEnabled) {
            wasVanishEnabled = false;
            for (const auto& kv : g_origMoveParamMap) {
                uintptr_t mp = kv.first;
                const auto& b = kv.second;
                SafeWriteF32(mp + OFF_MP_STEP_START_SPD,  b.startSpd);
                SafeWriteF32(mp + OFF_MP_STEP_LOOP_SPD,   b.loopSpd);
                SafeWriteF32(mp + OFF_MP_STEP_END_SPD,    b.endSpd);
                SafeWriteF32(mp + OFF_MP_STEP_START_WAIT, b.startWait);
                SafeWriteF32(mp + OFF_MP_STEP_START_RATE, b.startRate);
                SafeWriteF32(mp + OFF_MP_STEP_END_WAIT,   b.endWait);
            }
        }
        return;
    }
    if (!g_playerPawn) return;
    uintptr_t moveState = 0, moveParam = 0;
    if (!SafeReadPtr(g_playerPawn + OFF_CHAR_MOVE_STATE, &moveState) || !FastValidPtr(moveState)) return;
    if (!SafeReadPtr(moveState + OFF_MOVESTATE_MOVEPARAM, &moveParam) || !FastValidPtr(moveParam)) return;

    if (g_origMoveParamMap.find(moveParam) == g_origMoveParamMap.end()) {
        OrigMoveParamBackup b{};
        if (SafeReadF32(moveParam + OFF_MP_STEP_START_SPD,  &b.startSpd) &&
            SafeReadF32(moveParam + OFF_MP_STEP_LOOP_SPD,   &b.loopSpd) &&
            SafeReadF32(moveParam + OFF_MP_STEP_END_SPD,    &b.endSpd) &&
            SafeReadF32(moveParam + OFF_MP_STEP_START_WAIT, &b.startWait) &&
            SafeReadF32(moveParam + OFF_MP_STEP_START_RATE, &b.startRate) &&
            SafeReadF32(moveParam + OFF_MP_STEP_END_WAIT,   &b.endWait)) {
            g_origMoveParamMap[moveParam] = b;
        }
    }
    auto it = g_origMoveParamMap.find(moveParam);
    if (it == g_origMoveParamMap.end()) return;
    wasVanishEnabled = true;

    float waitScale = 1.0f - (g_modState.vanish.recoveryCutPct / 100.0f);
    if (waitScale < 0.05f) waitScale = 0.05f;
    float spdMul = g_modState.vanish.vanishSpeedMult;

    SafeWriteF32(moveParam + OFF_MP_STEP_START_SPD,  it->second.startSpd  * spdMul);
    SafeWriteF32(moveParam + OFF_MP_STEP_LOOP_SPD,   it->second.loopSpd   * spdMul);
    SafeWriteF32(moveParam + OFF_MP_STEP_END_SPD,    it->second.endSpd    * spdMul);
    SafeWriteF32(moveParam + OFF_MP_STEP_START_WAIT, it->second.startWait * waitScale);
    SafeWriteF32(moveParam + OFF_MP_STEP_START_RATE, it->second.startRate * waitScale);
    SafeWriteF32(moveParam + OFF_MP_STEP_END_WAIT,   it->second.endWait   * waitScale);
}

// ==================== v9.2 DEDICATED-BUTTON 1x -> 10x KI BLAST BARRAGE ====================
static void RefreshKiBarrageCache() {
    g_cachedKiMontages.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr || !g_montageRateOff) return;
    ForEachUObject([&](uintptr_t obj) {
        if (GetUObjectClassName(obj) != "AnimMontage") return;
        std::string nm = ToLowerStr(GetUObjectName(obj));
        if (nm.find("cmb_l_range") != std::string::npos || nm.find("kidan") != std::string::npos) {
            float rate = 1.0f;
            if (g_origKiMontageMap.find(obj) == g_origKiMontageMap.end()) {
                if (SafeReadF32(obj + g_montageRateOff, &rate) && rate > 0.05f && rate < 10.0f) {
                    g_origKiMontageMap[obj] = rate;
                }
            }
            auto it = g_origKiMontageMap.find(obj);
            if (it != g_origKiMontageMap.end()) {
                g_cachedKiMontages.push_back({ obj, false, it->second });
            }
        }
    });
    g_modState.kiBarrage.cachedKiCount = static_cast<int>(g_cachedKiMontages.size());
}

static void UpdateKiBarrage(float deltaSec) {
    if (!g_modState.kiBarrage.enabled) {
        if (g_modState.kiBarrage.currentMult > 1.01f && g_montageRateOff) {
            for (const auto& km : g_cachedKiMontages) SafeWriteF32(km.obj + g_montageRateOff, km.origRate);
            g_modState.kiBarrage.currentMult = 1.0f;
            g_kiBarrageHoldSec = 0.0f;
        }
        return;
    }

    g_kiCacheTimer -= deltaSec;
    if (g_cachedKiMontages.empty() || g_kiCacheTimer <= 0.0f) {
        g_kiCacheTimer = 3.5f;
        RefreshKiBarrageCache();
    }

    bool comboHeld = false;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE xs{};
        if (XInputProxy::GetStateDirect(i, &xs) == ERROR_SUCCESS) {
            bool sqDown = (xs.Gamepad.wButtons & XINPUT_GAMEPAD_X) != 0;
            bool modDown = false;
            if (g_modState.kiBarrage.triggerCombo == 0)      modDown = (xs.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
            else if (g_modState.kiBarrage.triggerCombo == 1) modDown = (xs.Gamepad.bLeftTrigger > 45);
            else                                             modDown = (xs.Gamepad.bRightTrigger > 45);
            if (sqDown && modDown) { comboHeld = true; break; }
        }
    }

    if (comboHeld) {
        g_kiBarrageHoldSec += deltaSec;
        float frac = (g_modState.kiBarrage.rampTimeSec > 0.05f) ? (g_kiBarrageHoldSec / g_modState.kiBarrage.rampTimeSec) : 1.0f;
        if (frac > 1.0f) frac = 1.0f;
        float mult = 1.0f + frac * (g_modState.kiBarrage.maxSpeedMult - 1.0f);
        g_modState.kiBarrage.currentMult = mult;
        if (g_montageRateOff) {
            for (const auto& km : g_cachedKiMontages) {
                SafeWriteF32(km.obj + g_montageRateOff, km.origRate * mult);
            }
        }
    } else if (g_kiBarrageHoldSec > 0.0f) {
        g_kiBarrageHoldSec = 0.0f;
        g_modState.kiBarrage.currentMult = 1.0f;
        if (g_montageRateOff) {
            for (const auto& km : g_cachedKiMontages) {
                SafeWriteF32(km.obj + g_montageRateOff, km.origRate);
            }
        }
    }
}

// ==================== v9.2 TRUE ENEMY HP MULTIPLIER (FULL PLAYER DAMAGE!) ====================
static void RefreshEnemyHpBuffRows() {
    g_cachedEnemyHpBuffAddrs.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;
    ForEachUObject([&](uintptr_t obj) {
        if (GetUObjectClassName(obj) != "DataTable") return;
        if (GetUObjectName(obj) != "BuffTable") return;
        uintptr_t mapData = 0; int32_t mapNum = 0;
        if (!SafeReadDataTableRowMapPOD(obj, &mapData, &mapNum)) return;
        for (int32_t i = 0; i < mapNum; ++i) {
            int32_t keyId = 0; uintptr_t rowPtr = 0;
            uintptr_t elemAddr = mapData + static_cast<size_t>(i) * 0x18;
            if (!SafeReadI32(elemAddr, &keyId) || !SafeReadPtr(elemAddr + 8, &rowPtr)) continue;
            if (!FastValidPtr(rowPtr)) continue;
            std::string rName = ReadFName(keyId);
            if (rName == "MODE_EASY_EN_HP_DMG" || rName == "MODE_NORMAL_EN_HP_DMG" || rName == "MODE_HARD_EN_HP_DMG") {
                // Buff (+0x8) -> Status (+0x30) -> HitPoint double (+0x0) = rowPtr + 0x38
                uintptr_t hpAddr = rowPtr + g_buffStructOff + 0x30;
                double curD = 0.0;
                if (SafeReadF64(hpAddr, &curD)) {
                    if (g_origEnemyHpBuffMap.find(hpAddr) == g_origEnemyHpBuffMap.end()) {
                        g_origEnemyHpBuffMap[hpAddr] = curD;
                    }
                    g_cachedEnemyHpBuffAddrs.push_back(hpAddr);
                }
            }
        }
    });
}

static void ScaleLiveEnemyHealthComp(uintptr_t enemyActor, float mult) {
    if (!FastValidPtr(enemyActor) || enemyActor == g_playerPawn) return;
    auto it = g_scaledEnemyHpActors.find(enemyActor);
    if (it != g_scaledEnemyHpActors.end() && std::fabs(it->second - mult) < 0.05f) return;

    uintptr_t hpComp = 0;
    if (!SafeReadPtr(enemyActor + OFF_CHAR_HEALTH_CMP, &hpComp) || !FastValidPtr(hpComp)) return;

    float prevMul = (it != g_scaledEnemyHpActors.end()) ? it->second : 1.0f;
    double ratio = static_cast<double>(mult) / static_cast<double>(prevMul);

    // Scan CharacterHealthComponent for an adjacent equal (CurHP == MaxHP) double pair in [1000 .. 5e8]
    for (size_t off = 0xF0; off <= 0x220; off += 8) {
        double v0 = 0.0, v1 = 0.0;
        if (SafeReadF64(hpComp + off, &v0) && SafeReadF64(hpComp + off + 8, &v1)) {
            if (v0 >= 1000.0 && v0 <= 500000000.0 && std::fabs(v0 - v1) < 1.0) {
                SafeWriteF64(hpComp + off,     v0 * ratio);
                SafeWriteF64(hpComp + off + 8, v1 * ratio);
                g_scaledEnemyHpActors[enemyActor] = mult;
                g_modState.scaledEnemyCount = static_cast<int>(g_scaledEnemyHpActors.size());
                return;
            }
        }
    }
    // Fallback: adjacent equal float pair in [1000 .. 5e8]
    for (size_t off = 0xF0; off <= 0x220; off += 4) {
        float v0 = 0.0f, v1 = 0.0f;
        if (SafeReadF32(hpComp + off, &v0) && SafeReadF32(hpComp + off + 4, &v1)) {
            if (v0 >= 1000.0f && v0 <= 500000000.0f && std::fabs(v0 - v1) < 1.0f) {
                SafeWriteF32(hpComp + off,     v0 * static_cast<float>(ratio));
                SafeWriteF32(hpComp + off + 4, v1 * static_cast<float>(ratio));
                g_scaledEnemyHpActors[enemyActor] = mult;
                g_modState.scaledEnemyCount = static_cast<int>(g_scaledEnemyHpActors.size());
                return;
            }
        }
    }
}

static void UpdateEnemyHpMultiplier(float deltaSec) {
    bool active = (std::fabs(g_modState.enemyHpMult - 1.0f) > 0.01f);
    if (!active && std::fabs(g_lastEnemyHpMult - 1.0f) <= 0.01f) return;

    g_enemyHpTimer -= deltaSec;
    if (g_enemyHpTimer <= 0.0f || std::fabs(g_modState.enemyHpMult - g_lastEnemyHpMult) > 0.05f) {
        g_enemyHpTimer = 2.0f;
        if (g_cachedEnemyHpBuffAddrs.empty()) RefreshEnemyHpBuffRows();

        // 1) Patch BuffTable enemy HP bonus for upcoming battles
        double addBonus = (g_modState.enemyHpMult > 1.01f) ? (static_cast<double>(g_modState.enemyHpMult) - 1.0) : 0.0;
        for (uintptr_t addr : g_cachedEnemyHpBuffAddrs) {
            SafeWriteF64(addr, g_origEnemyHpBuffMap[addr] + addBonus);
        }

        // 2) Scale locked-on enemy's live CharacterHealthComponent if at full HP
        if (g_playerPawn) {
            uintptr_t targetEnemy = 0;
            if (SafeReadPtr(g_playerPawn + OFF_CHAR_TARGET_PTR, &targetEnemy) && FastValidPtr(targetEnemy)) {
                ScaleLiveEnemyHealthComp(targetEnemy, g_modState.enemyHpMult);
            }
        }
        g_lastEnemyHpMult = g_modState.enemyHpMult;
    }
}

// ==================== v9.2 FULL-KI -> SURGE CHARGE & EXTENDED / PERMANENT SURGE ====================
static void UpdateSurgePower(float deltaSec) {
    if (!g_modState.surge.fullKiToSurge && !g_modState.surge.extendedSurge && !g_modState.surge.permanentSurge) return;
    if (!g_playerPawn) return;

    uintptr_t sparkComp = 0;
    if (!SafeReadPtr(g_playerPawn + OFF_CHAR_SPARKING_CMP, &sparkComp) || !FastValidPtr(sparkComp)) return;

    if (sparkComp != g_lastSparkComp) {
        g_lastSparkComp = sparkComp;
        g_sparkHasSnap = false;
        g_sparkLastVal = -1.0f;
    }

    // Auto-detect the exact live SparkingGauge float inside ATCharacterSparkingComponent [+0xF8 .. +0x234]
    if (g_sparkGaugeOff == 0) {
        if (!g_sparkHasSnap) {
            for (int i = 0; i < 80; ++i) {
                float v = 0.0f;
                SafeReadF32(sparkComp + 0xF8 + static_cast<size_t>(i) * 4, &v);
                g_sparkPrevSnap[i] = v;
            }
            g_sparkHasSnap = true;
            return;
        }
        for (int i = 0; i < 80; ++i) {
            size_t off = 0xF8 + static_cast<size_t>(i) * 4;
            if (off == 0x160 || off == 0x164) continue; // RequestedFormChangingSkillId FName
            float v = 0.0f;
            if (!SafeReadF32(sparkComp + off, &v)) continue;
            float prev = g_sparkPrevSnap[i];
            g_sparkPrevSnap[i] = v;
            float diff = std::fabs(v - prev);
            if (diff > 0.005f && diff < 35.0f && v >= 0.0f && v <= 105.0f && prev >= 0.0f && prev <= 105.0f) {
                g_sparkGaugeOff = off;
                g_sparkGaugeMax = (v > 1.5f || prev > 1.5f) ? 100.0f : 1.0f;
                g_sparkLastVal  = v;
                char buf[64];
                std::snprintf(buf, sizeof(buf), "LOCKED (+0x%X, max=%.0f)", static_cast<unsigned>(off), g_sparkGaugeMax);
                g_modState.surge.gaugeStatus = buf;
                BootLog::Write(std::string("Surge Gauge auto-locked: ") + buf);
                break;
            }
        }
        return;
    }

    float curVal = 0.0f;
    if (!SafeReadF32(sparkComp + g_sparkGaugeOff, &curVal)) return;
    if (curVal < 0.0f || curVal > g_sparkGaugeMax * 2.0f) return;

    // 1) Hold Ki Charge (Y / Triangle) builds Surge bar!
    if (g_modState.surge.fullKiToSurge) {
        bool chargeHeld = false;
        for (DWORD i = 0; i < 4; ++i) {
            XINPUT_STATE xs{};
            if (XInputProxy::GetStateDirect(i, &xs) == ERROR_SUCCESS) {
                if (xs.Gamepad.wButtons & XINPUT_GAMEPAD_Y) { chargeHeld = true; break; }
            }
        }
        if (chargeHeld && curVal < g_sparkGaugeMax) {
            float scale = (g_sparkGaugeMax <= 1.5f) ? 0.01f : 1.0f;
            curVal += g_modState.surge.surgeChargeRate * scale * deltaSec;
            if (curVal > g_sparkGaugeMax) curVal = g_sparkGaugeMax;
            SafeWriteF32(sparkComp + g_sparkGaugeOff, curVal);
            g_sparkLastVal = curVal;
            return;
        }
    }

    // 2) Extended / Permanent Surge (slow or freeze drain while Surge is active!)
    if (g_sparkLastVal >= 0.0f && curVal < g_sparkLastVal && (g_sparkLastVal - curVal) < g_sparkGaugeMax * 0.25f) {
        if (g_modState.surge.permanentSurge) {
            curVal = g_sparkGaugeMax;
            SafeWriteF32(sparkComp + g_sparkGaugeOff, curVal);
        } else if (g_modState.surge.extendedSurge && g_modState.surge.surgeDurationMul > 1.05f) {
            float drain = g_sparkLastVal - curVal;
            float refund = drain * (1.0f - (1.0f / g_modState.surge.surgeDurationMul));
            curVal += refund;
            if (curVal > g_sparkGaugeMax) curVal = g_sparkGaugeMax;
            SafeWriteF32(sparkComp + g_sparkGaugeOff, curVal);
        }
    }
    g_sparkLastVal = curVal;
}

// ==================== v9.1 NATIVE PERFECT BLOCK / PARRY SYSTEM ====================
static void RefreshGuardObjects() {
    g_cachedGuardObjs.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls == "ATActGuard" || cls == "ATActGroundBattleGuard") {
            if (g_origGuardMap.find(obj) == g_origGuardMap.end()) {
                uint8_t on = 0; float tm = 0.0f;
                if (SafeReadU8(obj + OFF_GUARD_MOMENT_AVOID_ON, &on) && SafeReadF32(obj + OFF_GUARD_MOMENT_AVOID_TM, &tm)) {
                    g_origGuardMap[obj] = { on, tm };
                }
            }
            g_cachedGuardObjs.push_back(obj);
        }
    });
    g_modState.parry.patchedGuardCount = static_cast<int>(g_cachedGuardObjs.size());
}

static void UpdatePerfectParry(float deltaSec) {
    if (g_parryCooldown > 0.0f) g_parryCooldown -= deltaSec;
    if (g_guardRecentTimer > 0.0f) g_guardRecentTimer -= deltaSec;
    if (g_modState.parry.activeSlowMoLeft > 0.0f) {
        g_modState.parry.activeSlowMoLeft -= deltaSec;
        if (g_modState.parry.activeSlowMoLeft < 0.0f) g_modState.parry.activeSlowMoLeft = 0.0f;
    }
    if (g_modState.parry.activeStunLeft > 0.0f) {
        g_modState.parry.activeStunLeft -= deltaSec;
        if (g_modState.parry.activeStunLeft < 0.0f) g_modState.parry.activeStunLeft = 0.0f;
    }

    g_guardRefreshTimer -= deltaSec;
    if (g_cachedGuardObjs.empty() || g_guardRefreshTimer <= 0.0f) {
        g_guardRefreshTimer = 2.5f;
        RefreshGuardObjects();
    }

    // 1) Patch native ATActGuard MomentAvoid fields (Zero-Stagger, Zero-Damage, Grab & Unblockable Safe!)
    static bool wasParryEnabled = false;
    if (g_modState.parry.enabled) {
        wasParryEnabled = true;
        for (uintptr_t gObj : g_cachedGuardObjs) {
            SafeWriteU8(gObj + OFF_GUARD_MOMENT_AVOID_ON, 1);
            SafeWriteF32(gObj + OFF_GUARD_MOMENT_AVOID_TM, g_modState.parry.parryWindowSec);
        }
    } else if (wasParryEnabled) {
        wasParryEnabled = false;
        for (const auto& kv : g_origGuardMap) {
            SafeWriteU8(kv.first + OFF_GUARD_MOMENT_AVOID_ON, kv.second.origMomentOn);
            SafeWriteF32(kv.first + OFF_GUARD_MOMENT_AVOID_TM, kv.second.origMomentTime);
        }
        return;
    } else {
        return;
    }

    // 2) Detect Guard Press (LT / L2 / LB / L1) & Native MomentAvoid Parry Trigger on PlayerPawn
    bool guardBtnDown = false;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE xs{};
        if (XInputProxy::GetStateDirect(i, &xs) == ERROR_SUCCESS) {
            if (xs.Gamepad.bLeftTrigger > 45 || (xs.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER)) {
                guardBtnDown = true;
                break;
            }
        }
    }
    if (guardBtnDown) {
        g_guardRecentTimer = g_modState.parry.parryWindowSec + 0.25f;
    }

    if (g_playerPawn) {
        uint8_t curAct = 0;
        if (SafeReadU8(g_playerPawn + OFF_CHAR_CUR_ACTION_ID, &curAct)) {
            // If Guard was just pressed within the Parry Window and the character snapped into a new counter/avoid action
            if (g_guardRecentTimer > 0.0f && g_parryCooldown <= 0.0f &&
                curAct != g_lastPlayerActionId && g_lastPlayerActionId != 0) {
                // Check if any guard object had an active GuardStartTime > 0
                bool guardWasActive = false;
                for (uintptr_t gObj : g_cachedGuardObjs) {
                    float gst = 0.0f;
                    if (SafeReadF32(gObj + OFF_GUARD_START_TIME, &gst) && gst > 0.001f && gst <= g_modState.parry.parryWindowSec + 0.15f) {
                        guardWasActive = true;
                        break;
                    }
                }
                if (guardWasActive) {
                    g_parryCooldown = 0.65f;
                    if (g_modState.parry.parrySlowMo) {
                        g_modState.parry.activeSlowMoLeft = g_modState.parry.parrySlowMoDur;
                    }
                    g_modState.parry.activeStunLeft = g_modState.parry.parryStunDur;
                }
            }
            g_lastPlayerActionId = curAct;
        }

        // Keep locked-on enemy's Break Gauge from healing during our Parry Stun-Counter window!
        uintptr_t targetEnemy = 0;
        if (SafeReadPtr(g_playerPawn + OFF_CHAR_TARGET_PTR, &targetEnemy) && FastValidPtr(targetEnemy) && targetEnemy != g_playerPawn) {
            if (g_modState.parry.activeStunLeft > 0.0f) {
                SafeWriteU8(targetEnemy + OFF_CHAR_IGNORE_BREAK_HEAL, 1);
            } else {
                SafeWriteU8(targetEnemy + OFF_CHAR_IGNORE_BREAK_HEAL, 0);
            }
        }
    }
}

static void UpdateSlowMoAndCombat(float deltaSec) {
    PollR3SlowMoToggle();

    static bool wasSlowMo = false;
    bool parryBurst = (g_modState.parry.enabled && g_modState.parry.parrySlowMo && g_modState.parry.activeSlowMoLeft > 0.0f);
    bool wantSlowMo = (g_modState.slowMoEnabled || parryBurst);
    if ((wantSlowMo || wasSlowMo) && g_status.gWorldAddr) {
        uintptr_t uworld = 0;
        if (SafeReadPtr(g_status.gWorldAddr, &uworld) && FastValidPtr(uworld)) {
            if (uworld != g_cachedWorld || !g_cachedWorldSettings || !g_timeDilationOff) {
                g_slowMoCheckTimer -= deltaSec;
                if (g_slowMoCheckTimer <= 0.0f) { g_slowMoCheckTimer = 0.5f; FindWorldSettingsNow(uworld); }
            }
            if (g_cachedWorldSettings && g_timeDilationOff) {
                if (wantSlowMo) {
                    float wScale = parryBurst ? g_modState.parry.parrySlowMoScale : g_modState.slowMoScale;
                    float pScale = parryBurst ? g_modState.parry.parryPlayerSpeed : g_modState.slowMoPlayerScale;
                    SafeWriteF32(g_cachedWorldSettings + g_timeDilationOff, wScale);
                    if (g_playerPawn && g_customTimeDilOff) {
                        SafeWriteF32(g_playerPawn + g_customTimeDilOff, pScale);
                    }
                    wasSlowMo = true;
                } else if (wasSlowMo) {
                    SafeWriteF32(g_cachedWorldSettings + g_timeDilationOff, 1.0f);
                    if (g_playerPawn && g_customTimeDilOff) {
                        SafeWriteF32(g_playerPawn + g_customTimeDilOff, 1.0f);
                    }
                    wasSlowMo = false;
                }
            }
        }
    }

    bool anySpeedMod = (std::fabs(g_modState.comboSpeedScale - 1.0f) > 0.01f ||
                        std::fabs(g_modState.dodgeSpeedScale - 1.0f) > 0.01f ||
                        std::fabs(g_modState.moveSpeedScale  - 1.0f) > 0.01f);
    static bool wasSpeedMod = false;
    if (!anySpeedMod && !wasSpeedMod) return;
    wasSpeedMod = anySpeedMod;

    g_combatRefreshTimer -= deltaSec;
    if (g_combatRefreshTimer <= 0.0f) { g_combatRefreshTimer = 3.0f; RefreshCombatCache(); }

    if (g_montageRateOff) {
        for (const auto& cm : g_cachedMontages) {
            float mul = cm.isDodge ? g_modState.dodgeSpeedScale : g_modState.comboSpeedScale;
            SafeWriteF32(cm.obj + g_montageRateOff, cm.origRate * mul);
        }
    }
    if (g_maxWalkSpeedOff && g_maxFlySpeedOff) {
        for (const auto& kv : g_origMoveMap) {
            SafeWriteF32(kv.second.obj + g_maxWalkSpeedOff, kv.second.origWalk * g_modState.moveSpeedScale);
            SafeWriteF32(kv.second.obj + g_maxFlySpeedOff,  kv.second.origFly  * g_modState.moveSpeedScale);
        }
    }
}

namespace UE4Bridge {

void Initialize() { SafeScanInternal(); }
const UE4ScanStatus& GetStatus() { return g_status; }

void DumpScoutLog(const std::string& logPath) {
    if (!g_status.gNamesAddr) ScanDataSectionForGNames();
    ResolveUE4ReflectionOffsets();
    if (g_status.gWorldAddr) {
        uintptr_t uworld = 0;
        if (SafeReadPtr(g_status.gWorldAddr, &uworld) && FastValidPtr(uworld)) FindWorldSettingsNow(uworld);
    }
    DetectActivePlayerPawn();
    RefreshAuraCache();
    RefreshCombatCache();
    RefreshOutfitCache();
    RefreshBuffTableBreakRows();

    std::ofstream out(logPath);
    if (!out) return;
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v9.2) ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase      : 0x" << g_status.moduleBase << "\n";
    out << "GWorld          : 0x" << g_status.gWorldAddr << "\n";
    out << "GUObjectArr     : 0x" << g_status.gObjectsAddr << "\n";
    out << "GNames          : 0x" << g_status.gNamesAddr << "\n";
    out << "WorldSettings   : 0x" << g_cachedWorldSettings << " (" << g_worldSettingsCls << ") TimeDilOff=0x" << g_timeDilationOff << "\n";
    out << "PlayerPawn      : 0x" << g_playerPawn << " MeshOff=0x" << g_charMeshOff << " CustomTimeDilOff=0x" << g_customTimeDilOff << "\n";
    out << "ProcessEventIdx : " << std::dec << g_processEventIdx << "  SpawnEmitterAttached=0x" << std::hex << g_fnSpawnEmitterAttached << "\n";
    out << "BuffStructOff   : 0x" << g_buffStructOff << "  EffectVal1Off=0x" << g_effectVal1Off << "\n";
    out << std::dec;
    out << "DetectedChar    : " << g_modState.detectedCharName << "\n";
    out << "CachedAuras     : " << g_cachedAuras.size() << "\n";
    out << "CachedMontages  : " << g_cachedMontages.size() << "\n";
    out << "CachedOutfits   : " << g_cachedOutfits.size() << "\n";
    out << "CachedBreakRows : " << g_cachedBreakRows.size() << "\n";

    bool isCompDump = (logPath.find("COMPONENTS") != std::string::npos);
    bool isMega     = (logPath.find("MEGA") != std::string::npos);

    if (g_status.gNamesAddr && g_gobjectsPtr && isCompDump) {
        // ZERO-CAP targeted dump of the 6 key combat/aura components for v9.1!
        std::vector<std::string> compProps, compFuncs, enemyPsc;
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            std::string nm  = GetUObjectName(obj);
            uintptr_t outer = GetUObjectOuter(obj);
            std::string onm = FastValidPtr(outer) ? GetUObjectName(outer) : "";

            bool isTargetClass = (onm == "CharacterHealthComponent" || onm == "ATCharacterSparkingComponent" ||
                                  onm == "ATCharacterStatusComponent" || onm == "CharacterDamageComponent" ||
                                  onm == "CharacterAuraComponent" || onm == "ATCharacterMoveState" ||
                                  onm == "ATCharacterStatus" || onm == "ATCharacterBuff" ||
                                  onm == "AT_Character" || onm == "ATActGuard");
            if (isTargetClass && cls.find("Property") != std::string::npos) {
                int32_t off44 = 0;
                SafeReadI32(obj + 0x44, &off44);
                char buf[256];
                std::snprintf(buf, sizeof(buf), "[%s] %s::%s (+0x%X)", cls.c_str(), onm.c_str(), nm.c_str(), off44);
                compProps.push_back(buf);
            } else if (isTargetClass && cls == "Function") {
                compFuncs.push_back(onm + "::" + nm);
            } else if (cls == "ParticleSystemComponent") {
                std::string ocls = FastValidPtr(outer) ? GetUObjectClassName(outer) : "";
                if (ocls.find("AT_Character_") != std::string::npos || ocls.find("cpl0") != std::string::npos) {
                    // Read Template pointer (usually around +0x4E0..+0x5B0 on UParticleSystemComponent, scan for ParticleSystem)
                    std::string tplName = "(none)";
                    for (size_t off = 0x4A0; off <= 0x620; off += 8) {
                        uintptr_t cand = 0;
                        if (SafeReadPtr(obj + off, &cand) && FastValidPtr(cand) && GetUObjectClassName(cand) == "ParticleSystem") {
                            tplName = GetUObjectName(cand) + " (+0x" + std::to_string(off) + ")";
                            break;
                        }
                    }
                    enemyPsc.push_back(ocls + " -> " + nm + "  Template=" + tplName);
                }
            }
        });

        out << "\n=== [A] TARGET COMPONENT PROPERTIES (" << compProps.size() << ") ===\n";
        for (const auto& s : compProps) out << "  " << s << "\n";
        out << "\n=== [B] TARGET COMPONENT UFUNCTIONS (" << compFuncs.size() << ") ===\n";
        for (const auto& s : compFuncs) out << "  " << s << "\n";
        out << "\n=== [C] ACTIVE CHARACTER PARTICLE SYSTEM COMPONENTS (" << enemyPsc.size() << ") ===\n";
        for (const auto& s : enemyPsc) out << "  " << s << "\n";
    } else if (g_status.gNamesAddr && g_gobjectsPtr && logPath.find("GAUGES") != std::string::npos) {
        auto dumpCompMem = [&](const char* label, uintptr_t comp) {
            out << "\n=== " << label << " (0x" << std::hex << comp << std::dec << ") ===\n";
            if (!FastValidPtr(comp)) { out << "  (null)\n"; return; }
            for (size_t off = 0xE0; off <= 0x240; off += 4) {
                float fv = 0.0f;
                if (SafeReadF32(comp + off, &fv) && std::isfinite(fv) && std::fabs(fv) > 0.001f && std::fabs(fv) < 1e9f) {
                    out << "  +0x" << std::hex << off << std::dec << " float=" << fv;
                    if ((off & 7) == 0) {
                        double dv = 0.0;
                        if (SafeReadF64(comp + off, &dv) && std::isfinite(dv) && std::fabs(dv) > 0.001 && std::fabs(dv) < 1e10) {
                            out << "  double=" << dv;
                        }
                    }
                    out << "\n";
                }
            }
        };
        if (g_playerPawn) {
            uintptr_t sc = 0, hc = 0, stc = 0, te = 0, ehc = 0;
            SafeReadPtr(g_playerPawn + OFF_CHAR_SPARKING_CMP, &sc);
            SafeReadPtr(g_playerPawn + OFF_CHAR_HEALTH_CMP,   &hc);
            SafeReadPtr(g_playerPawn + OFF_CHAR_STATUS_CMP,   &stc);
            SafeReadPtr(g_playerPawn + OFF_CHAR_TARGET_PTR,   &te);
            dumpCompMem("Player::SparkingComponent", sc);
            dumpCompMem("Player::CharacterHealthComponent", hc);
            dumpCompMem("Player::StatusCmp", stc);
            if (FastValidPtr(te) && te != g_playerPawn) {
                SafeReadPtr(te + OFF_CHAR_HEALTH_CMP, &ehc);
                dumpCompMem("TargetEnemy::CharacterHealthComponent", ehc);
            }
        }
    } else if (g_status.gNamesAddr && g_gobjectsPtr && isMega) {
        out << "\n=== ACTIVE BATTLE FIGHTERS (" << g_activeBattleChars.size() << ") ===\n";
        for (const auto& s : g_activeBattleChars) out << "  " << s << "\n";
        out << "\n=== SPAWNED FIRE AURA ===\n";
        out << "  Comp=0x" << std::hex << g_spawnedFireComp << " PS=" << g_spawnedFirePsName << "\n" << std::dec;
    }

    out.flush();
    g_status.statusMsg = "Wrote " + logPath + "!";
}

void TickRuntime(float deltaSec, float totalSec) {
    if (!g_status.gNamesAddr) {
        g_gnamesRetryTimer -= deltaSec;
        if (g_gnamesRetryTimer <= 0.0f) {
            g_gnamesRetryTimer = 1.5f;
            if (ScanDataSectionForGNames()) {
                int found = (g_status.gWorldAddr ? 1 : 0) + (g_status.gObjectsAddr ? 1 : 0) + (g_status.gNamesAddr ? 1 : 0);
                g_status.statusMsg = "v9.2 Ready (" + std::to_string(found) + "/3 globals verified)!";
                BootLog::Write("Late GNames lock succeeded! " + g_status.statusMsg);
                g_modState.cacheDirty = true;
            }
        }
    }

    if (g_status.gNamesAddr && !g_reflectionDone) {
        ResolveUE4ReflectionOffsets();
    }

    for (auto& p : g_modState.presets) {
        int mode = p.colorShiftMode;
        if (mode == 0 && p.isRainbow) mode = 1;
        if (mode == 1) {
            float h1 = totalSec * p.rainbowSpd;
            float h2 = h1 + 0.14f;
            ModState::HsvToRgb(h1, 0.55f, 1.0f, p.coreRgb);
            ModState::HsvToRgb(h2, 0.95f, 1.0f, p.outerRgb);
            ModState::HsvToRgb(h1 + 0.05f, 0.60f, 1.0f, p.flameCoreRgb);
            ModState::HsvToRgb(h2 + 0.05f, 0.98f, 1.0f, p.flameOuterRgb);
        } else if (mode == 2) {
            float ph = totalSec * p.rainbowSpd * 0.45f;
            ModState::EvalCustomGradient(p, ph, p.coreRgb);
            ModState::EvalCustomGradient(p, ph, p.outerRgb);
            ModState::EvalCustomGradient(p, ph, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph, p.flameOuterRgb);
        } else if (mode == 3) {
            float ph = totalSec * p.rainbowSpd * 0.50f;
            ModState::EvalCustomGradient(p, ph, p.coreRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.outerRgb);
            ModState::EvalCustomGradient(p, ph, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.flameOuterRgb);
        } else if (mode == 4) {
            float ph = totalSec * p.rainbowSpd * 0.50f;
            ModState::EvalCustomGradient(p, ph - 0.25f, p.coreRgb);
            ModState::EvalCustomGradient(p, ph, p.outerRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph, p.flameOuterRgb);
        } else if (mode == 5) {
            float ph = totalSec * p.rainbowSpd * 0.40f;
            float pulse = 0.72f + 0.28f * std::sin(totalSec * p.rainbowSpd * 5.0f);
            ModState::EvalCustomGradient(p, ph, p.coreRgb);
            ModState::EvalCustomGradient(p, ph + 0.12f, p.outerRgb);
            for (int k = 0; k < 3; ++k) {
                p.coreRgb[k]  = (p.coreRgb[k]  * pulse > 1.0f) ? 1.0f : p.coreRgb[k]  * pulse;
                p.outerRgb[k] = (p.outerRgb[k] * pulse > 1.0f) ? 1.0f : p.outerRgb[k] * pulse;
                p.flameCoreRgb[k]  = p.coreRgb[k];
                p.flameOuterRgb[k] = p.outerRgb[k];
            }
        }
    }

    g_charDetectTimer -= deltaSec;
    if (g_charDetectTimer <= 0.0f) {
        g_charDetectTimer = 1.0f;
        DetectActivePlayerPawn();
    }

    UpdatePerfectParry(deltaSec);
    UpdateVanishRecovery(deltaSec);
    UpdateKiBarrage(deltaSec);
    UpdateEnemyHpMultiplier(deltaSec);
    UpdateSurgePower(deltaSec);
    UpdateSlowMoAndCombat(deltaSec);
    UpdateLiveFireAura(deltaSec);
    UpdateOutfitStudio(deltaSec);
    UpdateBreakMultiplier(deltaSec);

    bool anyAssigned = false;
    for (const auto& s : g_modState.slots) {
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            anyAssigned = true; break;
        }
    }
    if (!anyAssigned || !g_status.gObjectsAddr || !g_status.gNamesAddr) {
        g_status.lastAuraHits = 0;
        return;
    }

    g_cacheRefreshTimer -= deltaSec;
    if (g_modState.cacheDirty || g_cacheRefreshTimer <= 0.0f) {
        g_modState.cacheDirty = false;
        g_cacheRefreshTimer = 4.0f;
        RefreshAuraCache();
    }

    int hits = 0;
    for (auto& cm : g_cachedAuras) {
        int pidx = g_modState.slots[cm.slotIndex].assignedPreset;
        if (pidx < 0 || pidx >= static_cast<int>(g_modState.presets.size())) continue;
        const auto& pr = g_modState.presets[pidx];

        if (pr.style == AuraStyle::Classic && cm.isFlameLayer) continue;
        if (pr.style == AuraStyle::Flame   && !cm.isFlameLayer) continue;

        const float* useCore  = cm.isFlameLayer ? pr.flameCoreRgb  : pr.coreRgb;
        const float* useOuter = cm.isFlameLayer ? pr.flameOuterRgb : pr.outerRgb;
        float        useInt   = cm.isFlameLayer ? pr.flameIntensity : pr.intensity;

        if (cm.kind == TargetKind::MaterialInst) {
            hits += SafePatchMatVecIndicesPOD(cm.matVecArrData, cm.matVecIndices, cm.matVecCount, useCore, useOuter, useInt);
        } else if (cm.kind == TargetKind::ColorModule) {
            hits += SafePatchColorModulePOD(cm.obj, useCore, useOuter, useInt);
        } else if (cm.kind == TargetKind::SizeModule) {
            auto it = g_origSizeMap.find(cm.obj);
            if (it != g_origSizeMap.end() && std::fabs(pr.auraScale - cm.lastAppliedScale) > 0.004f) {
                hits += SafeApplySizeModulePOD(it->second.arrData, it->second.count, it->second.vals, pr.auraScale);
                cm.lastAppliedScale = pr.auraScale;
            }
        }
    }
    g_status.lastAuraHits = hits;
}

} // namespace UE4Bridge
