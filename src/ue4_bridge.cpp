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
    g_status.statusMsg = "v8.2 Ready (" + std::to_string(found) + "/3 globals verified)!";
    BootLog::Write(g_status.statusMsg);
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

// One-time UE4.21 reflection lookup for TimeDilation, CustomTimeDilation, RateScale, MaxWalkSpeed, MaxFlySpeed, Controller!
static void ResolveUE4ReflectionOffsets() {
    if (g_reflectionDone || !g_status.gNamesAddr || !g_gobjectsPtr) return;
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls != "FloatProperty" && cls != "ObjectProperty") return;
        std::string nm = GetUObjectName(obj);
        uintptr_t outer = GetUObjectOuter(obj);
        if (!FastValidPtr(outer)) return;
        std::string onm = GetUObjectName(outer);
        int32_t off44 = 0;
        if (!SafeReadI32(obj + 0x44, &off44) || off44 <= 0 || off44 > 0x2000) return;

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
            }
        } else if (cls == "ObjectProperty") {
            if (!g_pawnControllerOff && nm == "Controller" && onm == "Pawn") {
                g_pawnControllerOff = static_cast<size_t>(off44);
            }
        }
    });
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
    g_playerPawn = foundPawn;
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
                t.obj = obj;
                t.slotIndex = s;
                t.kind = TargetKind::ColorModule;
                t.isFlameLayer = IsFireAssetName(psName);
                t.lastAppliedScale = -1.0f;
                g_cachedAuras.push_back(t);
            }
        } else if (cls == "ParticleModuleSize" || cls == "ParticleModuleSizeScale") {
            std::string psName = GetOwnerParticleSystemName(obj);
            if (psName.empty() || IsScreenGlareAsset(psName)) return;
            int s = FindSlotForAuraName(psName);
            if (s >= 0) {
                // Capture true vanilla size ONLY ONCE per modObj in permanent g_origSizeMap!
                if (g_origSizeMap.find(obj) == g_origSizeMap.end()) {
                    OrigSizeBackup bak{};
                    if (SafeCaptureSizeModulePOD(obj, &bak.arrData, &bak.count, bak.vals)) {
                        g_origSizeMap[obj] = bak;
                    }
                }
                if (g_origSizeMap.find(obj) != g_origSizeMap.end()) {
                    CachedAuraTarget t{};
                    t.obj = obj;
                    t.slotIndex = s;
                    t.kind = TargetKind::SizeModule;
                    t.isFlameLayer = IsFireAssetName(psName);
                    t.lastAppliedScale = -1.0f;
                    g_cachedAuras.push_back(t);
                }
            }
        } else if (cls == "MaterialInstanceConstant") {
            std::string mName = GetUObjectName(obj);
            if (mName.empty() || IsScreenGlareAsset(mName)) return;
            if (mName.find("Aura") == std::string::npos && mName.find("aura") == std::string::npos) return;
            int s = FindSlotForAuraName(mName);
            if (s >= 0) {
                uintptr_t arrData = 0;
                int32_t arrNum = 0;
                int32_t nameIds[16]{};
                if (SafeReadMatVecParamsPOD(obj, &arrData, &arrNum, nameIds)) {
                    CachedAuraTarget t{};
                    t.obj = obj;
                    t.slotIndex = s;
                    t.kind = TargetKind::MaterialInst;
                    t.isFlameLayer = true;
                    t.matVecArrData = arrData;
                    t.matVecCount = 0;
                    t.lastAppliedScale = -1.0f;
                    for (int i = 0; i < arrNum && t.matVecCount < 8; ++i) {
                        std::string pName = ReadFName(nameIds[i]);
                        if (IsColorParamName(pName)) {
                            t.matVecIndices[t.matVecCount++] = i;
                        }
                    }
                    if (t.matVecCount > 0) {
                        g_cachedAuras.push_back(t);
                    }
                }
            }
        }
    });
}

static void RefreshCombatCache() {
    g_cachedMontages.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls == "AnimMontage" && g_montageRateOff) {
            std::string nm = ToLowerStr(GetUObjectName(obj));
            bool isDodge = (nm.find("step") != std::string::npos || nm.find("dodge") != std::string::npos ||
                            nm.find("avoid") != std::string::npos || nm.find("vanish") != std::string::npos);
            bool isCombo = (!isDodge && (nm.find("btl_atk") != std::string::npos || nm.find("combo") != std::string::npos ||
                            nm.find("smash") != std::string::npos || nm.find("rush") != std::string::npos ||
                            nm.find("btl_cmb") != std::string::npos));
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
                g_cachedWorldSettings = obj;
                g_worldSettingsCls = cls;
            } else if (!g_cachedWorldSettings) {
                g_cachedWorldSettings = obj;
                g_worldSettingsCls = cls;
            }
        });
    }
}

static void PollR3SlowMoToggle() {
    if (!g_modState.r3SlowMoToggle) {
        g_prevR3Down = false;
        return;
    }
    bool r3Down = false;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE xs{};
        if (XInputProxy::GetStateDirect(i, &xs) == ERROR_SUCCESS) {
            if (xs.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) {
                r3Down = true;
                break;
            }
        }
    }
    if (r3Down && !g_prevR3Down) {
        g_modState.slowMoEnabled = !g_modState.slowMoEnabled;
    }
    g_prevR3Down = r3Down;
}

static void UpdateSlowMoAndCombat(float deltaSec) {
    PollR3SlowMoToggle();

    // 1) World Slow-Mo + Player Speed During Slow-Mo (AActor::CustomTimeDilation)
    static bool wasSlowMo = false;
    if ((g_modState.slowMoEnabled || wasSlowMo) && g_status.gWorldAddr) {
        uintptr_t uworld = 0;
        if (SafeReadPtr(g_status.gWorldAddr, &uworld) && FastValidPtr(uworld)) {
            if (uworld != g_cachedWorld || !g_cachedWorldSettings || !g_timeDilationOff) {
                g_slowMoCheckTimer -= deltaSec;
                if (g_slowMoCheckTimer <= 0.0f) {
                    g_slowMoCheckTimer = 0.5f;
                    FindWorldSettingsNow(uworld);
                }
            }
            if (g_cachedWorldSettings && g_timeDilationOff) {
                if (g_modState.slowMoEnabled) {
                    SafeWriteF32(g_cachedWorldSettings + g_timeDilationOff, g_modState.slowMoScale);
                    if (g_playerPawn && g_customTimeDilOff) {
                        SafeWriteF32(g_playerPawn + g_customTimeDilOff, g_modState.slowMoPlayerScale);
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

    // 2) Independent Combo, Dodge/Flash-Step, and Movement speeds
    bool anySpeedMod = (std::fabs(g_modState.comboSpeedScale - 1.0f) > 0.01f ||
                        std::fabs(g_modState.dodgeSpeedScale - 1.0f) > 0.01f ||
                        std::fabs(g_modState.moveSpeedScale  - 1.0f) > 0.01f);
    static bool wasSpeedMod = false;
    if (!anySpeedMod && !wasSpeedMod) return;
    wasSpeedMod = anySpeedMod;

    g_combatRefreshTimer -= deltaSec;
    if (g_combatRefreshTimer <= 0.0f) {
        g_combatRefreshTimer = 3.0f;
        RefreshCombatCache();
    }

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

void Initialize() {
    SafeScanInternal();
}

const UE4ScanStatus& GetStatus() {
    return g_status;
}

void DumpScoutLog(const std::string& logPath) {
    if (!g_status.gNamesAddr) ScanDataSectionForGNames();
    ResolveUE4ReflectionOffsets();
    if (g_status.gWorldAddr) {
        uintptr_t uworld = 0;
        if (SafeReadPtr(g_status.gWorldAddr, &uworld) && FastValidPtr(uworld)) {
            FindWorldSettingsNow(uworld);
        }
    }
    DetectActivePlayerPawn();
    RefreshAuraCache();
    RefreshCombatCache();

    std::ofstream out(logPath);
    if (!out) return;
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v8.2) ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase      : 0x" << g_status.moduleBase << "\n";
    out << "GWorld          : 0x" << g_status.gWorldAddr << "\n";
    out << "GUObjectArr     : 0x" << g_status.gObjectsAddr << "\n";
    out << "GNames          : 0x" << g_status.gNamesAddr << "\n";
    out << "WorldSettings   : 0x" << g_cachedWorldSettings << " (" << g_worldSettingsCls << ") TimeDilOff=0x" << g_timeDilationOff << "\n";
    out << "PlayerPawn      : 0x" << g_playerPawn << " CustomTimeDilOff=0x" << g_customTimeDilOff << " CtrlOff=0x" << g_pawnControllerOff << "\n";
    out << "MontageRateOff  : 0x" << g_montageRateOff << " MaxWalkOff=0x" << g_maxWalkSpeedOff << " MaxFlyOff=0x" << g_maxFlySpeedOff << "\n";
    out << std::dec;
    out << "DetectedChar    : " << g_modState.detectedCharName << "\n";
    out << "CachedAuras     : " << g_cachedAuras.size() << "\n";
    out << "CachedMontages  : " << g_cachedMontages.size() << "\n";

    bool isMega = (logPath.find("MEGA") != std::string::npos);
    if (g_status.gNamesAddr && g_gobjectsPtr) {
        if (!isMega) {
            int matLogged = 0;
            out << "\n--- Quick Sample ---\n";
            ForEachUObject([&](uintptr_t obj) {
                if (matLogged >= 12) return;
                if (GetUObjectClassName(obj) == "MaterialInstanceConstant") {
                    std::string nm = GetUObjectName(obj);
                    if (nm.find("c001") != std::string::npos || nm.find("aura") != std::string::npos) {
                        out << "  [MI] " << nm << "\n";
                        ++matLogged;
                    }
                }
            });
        } else {
            std::vector<std::string> secComponents, secProps, secAuras, secOutfits, secMontages, secFuncs;
            ForEachUObject([&](uintptr_t obj) {
                std::string cls = GetUObjectClassName(obj);
                std::string nm  = GetUObjectName(obj);
                std::string lo  = ToLowerStr(nm);

                // 1) All components attached to PlayerPawn
                if (g_playerPawn && GetUObjectOuter(obj) == g_playerPawn && secComponents.size() < 80) {
                    secComponents.push_back("[" + cls + "] " + nm);
                }

                // 2) Relevant Float/Int/Bool/Object properties for Surge, Ki, Dodge, Damage, Stun, Mesh
                if ((cls == "FloatProperty" || cls == "BoolProperty" || cls == "ObjectProperty") && secProps.size() < 250) {
                    uintptr_t outer = GetUObjectOuter(obj);
                    std::string onm = FastValidPtr(outer) ? GetUObjectName(outer) : "";
                    std::string olo = ToLowerStr(onm);
                    bool hitProp = (lo.find("tension") != std::string::npos || lo.find("surge") != std::string::npos ||
                                    lo.find("spark") != std::string::npos || lo.find("ki") == 0 ||
                                    lo.find("kigauge") != std::string::npos || lo.find("spgauge") != std::string::npos ||
                                    lo.find("justavoid") != std::string::npos || lo.find("justguard") != std::string::npos ||
                                    lo.find("dodge") != std::string::npos || lo.find("step") != std::string::npos ||
                                    lo.find("guard") != std::string::npos || lo.find("stun") != std::string::npos ||
                                    lo.find("damage") != std::string::npos || lo.find("ratescale") != std::string::npos ||
                                    (nm == "Mesh" && olo == "character"));
                    if (hitProp && (olo.find("at") == 0 || olo.find("btl") != std::string::npos ||
                                    olo.find("battle") != std::string::npos || olo.find("char") != std::string::npos ||
                                    olo.find("status") != std::string::npos || olo.find("param") != std::string::npos ||
                                    olo.find("skill") != std::string::npos || olo.find("damage") != std::string::npos)) {
                        int32_t off44 = 0;
                        SafeReadI32(obj + 0x44, &off44);
                        char buf[256];
                        std::snprintf(buf, sizeof(buf), "[%s] %s::%s (+0x%X)", cls.c_str(), onm.c_str(), nm.c_str(), off44);
                        secProps.push_back(buf);
                    }
                }

                // 3) All loaded Aura / Fire / Surge / KiBlast ParticleSystems & Aura Materials
                if ((cls == "ParticleSystem" || cls == "MaterialInstanceConstant") && secAuras.size() < 200) {
                    if (lo.find("aura") != std::string::npos || lo.find("ps_aca_") != std::string::npos ||
                        lo.find("phese01") != std::string::npos || lo.find("phase01") != std::string::npos ||
                        lo.find("kidan") != std::string::npos || lo.find("energy") != std::string::npos) {
                        secAuras.push_back("[" + cls + "] " + nm);
                    }
                }

                // 4) Character Outfit MaterialInstanceConstants + their exact VectorParameter FNames!
                if (cls == "MaterialInstanceConstant" && secOutfits.size() < 120) {
                    if (lo.find("c001") != std::string::npos || lo.find("c002") != std::string::npos ||
                        lo.find("c003") != std::string::npos || lo.find("c011") != std::string::npos ||
                        lo.find("cpl001") != std::string::npos || lo.find("cpl011") != std::string::npos) {
                        std::string line = nm + "  params=[";
                        uintptr_t arrData = 0; int32_t arrNum = 0; int32_t nameIds[16]{};
                        if (SafeReadMatVecParamsPOD(obj, &arrData, &arrNum, nameIds)) {
                            for (int i = 0; i < arrNum && i < 8; ++i) {
                                if (i > 0) line += ", ";
                                line += ReadFName(nameIds[i]);
                            }
                        }
                        line += "]";
                        secOutfits.push_back(line);
                    }
                }

                // 5) Loaded AnimMontages (Combos, Steps, Dodges, Skills, Ki Blasts)
                if (cls == "AnimMontage" && secMontages.size() < 200) {
                    if (lo.find("btl_") != std::string::npos || lo.find("c001") != std::string::npos ||
                        lo.find("step") != std::string::npos || lo.find("dodge") != std::string::npos ||
                        lo.find("skill") != std::string::npos || lo.find("crg") != std::string::npos) {
                        secMontages.push_back(nm);
                    }
                }

                // 6) Key UFunctions (SpawnEmitterAttached, Activate, Deactivate, Surge/Skill triggers)
                if (cls == "Function" && secFuncs.size() < 120) {
                    if (nm == "SpawnEmitterAttached" || nm == "SpawnEmitterAtLocation" ||
                        lo.find("surge") != std::string::npos || lo.find("tension") != std::string::npos ||
                        lo.find("kidan") != std::string::npos || lo.find("startcharge") != std::string::npos) {
                        uintptr_t outer = GetUObjectOuter(obj);
                        std::string onm = FastValidPtr(outer) ? GetUObjectName(outer) : "";
                        secFuncs.push_back(onm + "::" + nm);
                    }
                }
            });

            out << "\n=== [1] ACTIVE BATTLE FIGHTERS (" << g_activeBattleChars.size() << ") ===\n";
            for (const auto& s : g_activeBattleChars) out << "  " << s << "\n";
            out << "\n=== [2] PLAYER PAWN COMPONENTS (" << secComponents.size() << ") ===\n";
            for (const auto& s : secComponents) out << "  " << s << "\n";
            out << "\n=== [3] COMBAT / SURGE / KI / DODGE / DAMAGE PROPERTIES (" << secProps.size() << ") ===\n";
            for (const auto& s : secProps) out << "  " << s << "\n";
            out << "\n=== [4] LOADED AURA / FIRE / SURGE / KI-BLAST ASSETS (" << secAuras.size() << ") ===\n";
            for (const auto& s : secAuras) out << "  " << s << "\n";
            out << "\n=== [5] OUTFIT MATERIALS & COLOR PARAMS (" << secOutfits.size() << ") ===\n";
            for (const auto& s : secOutfits) out << "  " << s << "\n";
            out << "\n=== [6] BATTLE ANIM MONTAGES (" << secMontages.size() << ") ===\n";
            for (const auto& s : secMontages) out << "  " << s << "\n";
            out << "\n=== [7] KEY UFUNCTIONS (" << secFuncs.size() << ") ===\n";
            for (const auto& s : secFuncs) out << "  " << s << "\n";
        }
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
                g_status.statusMsg = "v8.2 Ready (" + std::to_string(found) + "/3 globals verified)!";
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
            // Custom Whole Shift (all together)
            float ph = totalSec * p.rainbowSpd * 0.45f;
            ModState::EvalCustomGradient(p, ph, p.coreRgb);
            ModState::EvalCustomGradient(p, ph, p.outerRgb);
            ModState::EvalCustomGradient(p, ph, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph, p.flameOuterRgb);
        } else if (mode == 3) {
            // Custom Inner -> Outer Wave (core leads, outer trails behind)
            float ph = totalSec * p.rainbowSpd * 0.50f;
            ModState::EvalCustomGradient(p, ph, p.coreRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.outerRgb);
            ModState::EvalCustomGradient(p, ph, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.flameOuterRgb);
        } else if (mode == 4) {
            // Custom Outer -> Inner Wave (outer leads, core trails inward)
            float ph = totalSec * p.rainbowSpd * 0.50f;
            ModState::EvalCustomGradient(p, ph - 0.25f, p.coreRgb);
            ModState::EvalCustomGradient(p, ph, p.outerRgb);
            ModState::EvalCustomGradient(p, ph - 0.25f, p.flameCoreRgb);
            ModState::EvalCustomGradient(p, ph, p.flameOuterRgb);
        } else if (mode == 5) {
            // Custom Pulse / Breathe Shift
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

    UpdateSlowMoAndCombat(deltaSec);

    bool anyAssigned = false;
    for (const auto& s : g_modState.slots) {
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            anyAssigned = true;
            break;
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
