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
static std::string g_worldSettingsCls  = "";
static bool      g_prevR3Down          = false;

enum class TargetKind : int {
    ColorModule  = 0,
    MaterialInst = 1,
    SizeModule   = 2
};

struct CachedAuraTarget {
    uintptr_t  obj;
    int        slotIndex;
    TargetKind kind;
    bool       isFlameLayer;
    uintptr_t  matVecArrData;
    int        matVecIndices[8];
    int        matVecCount;
    uintptr_t  sizeArrData;
    int        sizeCount;
    float      origSizeVals[24];
    float      lastAppliedScale;
};

static std::vector<CachedAuraTarget> g_cachedAuras;
static std::vector<std::string>      g_activeBattleChars;
static std::vector<uintptr_t>        g_surgePSCs;
static float g_cacheRefreshTimer = 0.0f;
static float g_charDetectTimer   = 0.0f;
static float g_slowMoCheckTimer  = 0.0f;
static float g_gnamesRetryTimer  = 0.0f;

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

static bool SafeWriteU8BitPOD(uintptr_t addr, uint8_t setMask, uint8_t clearMask) {
    if (addr < 0x100000 || addr > 0x7FFFFFFFFFFF) return false;
    __try {
        uint8_t* p = reinterpret_cast<uint8_t*>(addr);
        *p = (*p & ~clearMask) | setMask;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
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

// Strict character-sized emitter capture ONLY (rejects >220.0f background/camera-wide glare emitters!)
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
    g_status.statusMsg = "v7 Ready (" + std::to_string(found) + "/3 globals verified)!";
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
    if (raw.find("cpl038") != std::string::npos || raw.find("cpl037") != std::string::npos) return "Majin Buu (" + raw + ")";
    return raw;
}

static void DetectActiveCharacter() {
    if (!g_status.gWorldAddr || !g_status.gNamesAddr) return;
    uintptr_t uworld = 0;
    if (!SafeReadPtr(g_status.gWorldAddr, &uworld) || !FastValidPtr(uworld)) return;

    uintptr_t gi = 0;
    for (size_t off = 0x140; off <= 0x1C0; off += 8) {
        uintptr_t cand = 0;
        if (SafeReadPtr(uworld + off, &cand) && FastValidPtr(cand)) {
            std::string cls = GetUObjectClassName(cand);
            if (cls.find("GameInstance") != std::string::npos) { gi = cand; break; }
        }
    }
    if (!gi) return;

    uintptr_t lpArr = 0, lp0 = 0;
    if (!SafeReadPtr(gi + 0x38, &lpArr) || !FastValidPtr(lpArr)) return;
    if (!SafeReadPtr(lpArr, &lp0) || !FastValidPtr(lp0)) return;

    uintptr_t pc = 0;
    if (!SafeReadPtr(lp0 + 0x30, &pc) || !FastValidPtr(pc)) return;

    for (size_t off = 0x260; off <= 0x320; off += 8) {
        uintptr_t pawn = 0;
        if (SafeReadPtr(pc + off, &pawn) && FastValidPtr(pawn)) {
            std::string pcls = GetUObjectClassName(pawn);
            if (pcls.find("AT_Character_") != std::string::npos || pcls.find("cpl0") != std::string::npos) {
                if (g_modState.detectedCharCode != pcls) {
                    g_modState.detectedCharCode = pcls;
                    g_modState.detectedCharName = FriendlyCharName(pcls);
                    g_modState.cacheDirty = true;
                }
                return;
            }
        }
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
    // If this is an enemy-capable character (e.g., Tutorial Enemy Piccolo, Raditz, Cell, 17, 18) currently in battle,
    // also match the enemy charge aura asset so their enemy version gets their saved color!
    if (sl.isEnemySlot && !sl.charCode.empty() && IsCharInCurrentBattle(sl.charCode)) {
        if (name.find("charge_sign_enemy") != std::string::npos || name.find("phese01_aura") != std::string::npos) {
            return true;
        }
    }
    return false;
}

static int FindSlotForAuraName(const std::string& name) {
    // 1) Currently selected slot in the menu always takes priority when assigned
    if (g_modState.selectedSlot >= 0 && g_modState.selectedSlot < static_cast<int>(g_modState.slots.size())) {
        const auto& sel = g_modState.slots[g_modState.selectedSlot];
        if (sel.assignedPreset >= 0 && SlotMatchesAsset(sel, name)) {
            return g_modState.selectedSlot;
        }
    }
    // 2) Active battle characters (Heroes + Villains/Enemy Piccolo) with saved presets
    for (int s = 0; s < static_cast<int>(g_modState.slots.size()); ++s) {
        const auto& sl = g_modState.slots[s];
        if (!sl.charCode.empty() && sl.assignedPreset >= 0 && IsCharInCurrentBattle(sl.charCode) &&
            SlotMatchesAsset(sl, name)) {
            return s;
        }
    }
    // 3) Any other assigned Character / Form / Surge slot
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
    g_surgePSCs.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    // Pass 1: Collect live fighters in the current battle (includes Player + Enemy Piccolo, Raditz, Cell, 17, 18, etc.)
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls.find("AT_Character_") != std::string::npos || cls.find("cpl0") != std::string::npos) {
            std::string nm = GetUObjectName(obj);
            if (nm.find("Default__") == std::string::npos) {
                g_activeBattleChars.push_back(cls);
            }
        }
    });

    // Pass 2: Cache matching aura ColorModules, safe SizeModules, MaterialInstanceConstants, and Surge PSCs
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
                t.lastAppliedScale = 1.0f;
                g_cachedAuras.push_back(t);
            }
        } else if (cls == "ParticleModuleSize" || cls == "ParticleModuleSizeScale") {
            std::string psName = GetOwnerParticleSystemName(obj);
            if (psName.empty() || IsScreenGlareAsset(psName)) return;
            int s = FindSlotForAuraName(psName);
            if (s >= 0) {
                CachedAuraTarget t{};
                t.obj = obj;
                t.slotIndex = s;
                t.kind = TargetKind::SizeModule;
                t.isFlameLayer = IsFireAssetName(psName);
                t.lastAppliedScale = 1.0f;
                if (SafeCaptureSizeModulePOD(obj, &t.sizeArrData, &t.sizeCount, t.origSizeVals)) {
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
                    t.lastAppliedScale = 1.0f;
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
        } else if (cls == "ParticleSystemComponent") {
            // Track live Surge / HeatUp aura components for Always-On Surge mode
            std::string nm = ToLowerStr(GetUObjectName(obj));
            if (nm.find("sp_aura") != std::string::npos || nm.find("heat") != std::string::npos || nm.find("surge") != std::string::npos) {
                g_surgePSCs.push_back(obj);
            }
        }
    });
}

static size_t FindTimeDilationOffsetFromReflection() {
    size_t foundOff = 0;
    ForEachUObject([&](uintptr_t obj) {
        if (foundOff) return;
        if (GetUObjectName(obj) != "TimeDilation") return;
        if (GetUObjectClassName(obj) != "FloatProperty") return;
        uintptr_t outer = GetUObjectOuter(obj);
        if (!FastValidPtr(outer)) return;
        if (GetUObjectName(outer).find("WorldSettings") == std::string::npos) return;
        int32_t off44 = 0;
        if (SafeReadI32(obj + 0x44, &off44) && off44 >= 0x200 && off44 <= 0x800) {
            foundOff = static_cast<size_t>(off44);
        }
    });
    return foundOff;
}

static void FindWorldSettingsNow(uintptr_t uworld) {
    g_cachedWorld = uworld;
    g_cachedWorldSettings = 0;
    g_worldSettingsCls.clear();

    if (!g_timeDilationOff && g_status.gNamesAddr && g_gobjectsPtr) {
        g_timeDilationOff = FindTimeDilationOffsetFromReflection();
    }

    uintptr_t level = 0;
    if (SafeReadPtr(uworld + 0x30, &level) && FastValidPtr(level)) {
        for (size_t off = 0x1A0; off <= 0x360; off += 8) {
            uintptr_t cand = 0;
            if (!SafeReadPtr(level + off, &cand) || !FastValidPtr(cand)) continue;
            std::string cls = GetUObjectClassName(cand);
            if (cls.find("WorldSettings") == std::string::npos) continue;
            g_cachedWorldSettings = cand;
            g_worldSettingsCls = cls;
            if (!g_timeDilationOff) {
                for (size_t doff = 0x280; doff <= 0x600; doff += 4) {
                    float f0 = 0, f1 = 0, f2 = 0;
                    if (SafeReadF32(cand + doff, &f0) && SafeReadF32(cand + doff + 4, &f1) && SafeReadF32(cand + doff + 8, &f2)) {
                        if (f0 > 0.05f && f0 <= 2.0f && std::fabs(f1 - 1.0f) < 0.001f && std::fabs(f2 - 1.0f) < 0.001f) {
                            g_timeDilationOff = doff;
                            break;
                        }
                    }
                }
            }
            return;
        }
    }

    if (g_status.gNamesAddr && g_gobjectsPtr) {
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            if (cls.find("WorldSettings") == std::string::npos) return;
            std::string nm = GetUObjectName(obj);
            if (nm.find("Default__") != std::string::npos) return;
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

static void UpdateSlowMo(float deltaSec) {
    PollR3SlowMoToggle();

    static bool wasSlowMo = false;
    if (!g_modState.slowMoEnabled && !wasSlowMo) return;
    if (!g_status.gWorldAddr) return;

    uintptr_t uworld = 0;
    if (!SafeReadPtr(g_status.gWorldAddr, &uworld) || !FastValidPtr(uworld)) return;

    if (uworld != g_cachedWorld || !g_cachedWorldSettings || !g_timeDilationOff) {
        g_slowMoCheckTimer -= deltaSec;
        if (g_slowMoCheckTimer > 0.0f) return;
        g_slowMoCheckTimer = 0.5f;
        FindWorldSettingsNow(uworld);
    }

    if (g_cachedWorldSettings && g_timeDilationOff) {
        if (g_modState.slowMoEnabled) {
            SafeWriteF32(g_cachedWorldSettings + g_timeDilationOff, g_modState.slowMoScale);
            wasSlowMo = true;
        } else if (wasSlowMo) {
            SafeWriteF32(g_cachedWorldSettings + g_timeDilationOff, 1.0f);
            wasSlowMo = false;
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
    if (g_status.gWorldAddr) {
        uintptr_t uworld = 0;
        if (SafeReadPtr(g_status.gWorldAddr, &uworld) && FastValidPtr(uworld)) {
            FindWorldSettingsNow(uworld);
        }
    }
    DetectActiveCharacter();
    RefreshAuraCache();

    std::ofstream out(logPath);
    if (!out) return;
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v7) ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase   : 0x" << g_status.moduleBase << "\n";
    out << "GWorld       : 0x" << g_status.gWorldAddr << " (RVA: 0x" << (g_status.gWorldAddr ? g_status.gWorldAddr - g_status.moduleBase : 0) << ")\n";
    out << "GUObjectArr  : 0x" << g_status.gObjectsAddr << " (RVA: 0x" << (g_status.gObjectsAddr ? g_status.gObjectsAddr - g_status.moduleBase : 0) << ")\n";
    out << "GNames       : 0x" << g_status.gNamesAddr << " (RVA: 0x" << (g_status.gNamesAddr ? g_status.gNamesAddr - g_status.moduleBase : 0) << ")"
        << " inline=" << (g_gnamesIsInline ? 1 : 0) << " strOff=0x" << g_fnameStrOffset << "\n";
    out << "WorldSettings: 0x" << g_cachedWorldSettings << " (" << g_worldSettingsCls << ") TimeDilOff=0x" << g_timeDilationOff << "\n";
    out << std::dec;
    out << "DetectedChar : " << g_modState.detectedCharName << "\n";
    out << "CachedAuras  : " << g_cachedAuras.size() << "\n";
    out << "BattleChars  : " << g_activeBattleChars.size() << "\n";
    for (size_t i = 0; i < g_activeBattleChars.size() && i < 16; ++i) {
        out << "  - " << g_activeBattleChars[i] << "\n";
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
                g_status.statusMsg = "v7 Ready (" + std::to_string(found) + "/3 globals verified)!";
                BootLog::Write("Late GNames lock succeeded! " + g_status.statusMsg);
                g_modState.cacheDirty = true;
            }
        }
    }

    for (auto& p : g_modState.presets) {
        if (p.isRainbow) {
            float h1 = totalSec * p.rainbowSpd;
            float h2 = h1 + 0.14f;
            ModState::HsvToRgb(h1, 0.55f, 1.0f, p.coreRgb);
            ModState::HsvToRgb(h2, 0.95f, 1.0f, p.outerRgb);
            ModState::HsvToRgb(h1 + 0.05f, 0.60f, 1.0f, p.flameCoreRgb);
            ModState::HsvToRgb(h2 + 0.05f, 0.98f, 1.0f, p.flameOuterRgb);
        }
    }

    UpdateSlowMo(deltaSec);

    g_charDetectTimer -= deltaSec;
    if (g_charDetectTimer <= 0.0f) {
        g_charDetectTimer = 1.0f;
        DetectActiveCharacter();
    }

    if (g_modState.alwaysOnSurge && !g_surgePSCs.empty()) {
        // Keep Surge / HeatUp PSC visibility bit enabled while active
        for (uintptr_t psc : g_surgePSCs) {
            SafeWriteU8BitPOD(psc + 0x154, 0x01, 0x00); // USceneComponent::bVisible
        }
    }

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
            if (std::fabs(pr.auraScale - cm.lastAppliedScale) > 0.005f || std::fabs(pr.auraScale - 1.0f) > 0.01f) {
                hits += SafeApplySizeModulePOD(cm.sizeArrData, cm.sizeCount, cm.origSizeVals, pr.auraScale);
                cm.lastAppliedScale = pr.auraScale;
            }
        }
    }
    g_status.lastAuraHits = hits;
}

} // namespace UE4Bridge
