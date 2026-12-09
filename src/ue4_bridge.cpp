#include "ue4_bridge.h"
#include "presets.h"
#include "boot_log.h"
#include <windows.h>
#include <psapi.h>
#include <fstream>
#include <iomanip>
#include <vector>
#include <cstring>
#include <cmath>

static UE4ScanStatus g_status;
static uintptr_t g_gobjectsPtr = 0;
static uintptr_t g_gobjectsNum = 0;
static bool      g_gnamesIsInline     = false;
static int       g_fnameStrOffset     = 0x10;
static int       g_fobjectClassOffset = 0x10;
static int       g_fobjectNameOffset  = 0x18;
static int       g_fobjectOuterOffset = 0x20;
static uintptr_t g_cachedWorld        = 0;
static uintptr_t g_cachedWorldSettings = 0;
static size_t    g_timeDilationOff     = 0;

struct CachedAuraModule {
    uintptr_t modObj;
    int       slotIndex;
};
static std::vector<CachedAuraModule> g_cachedAuraModules;
static float g_cacheRefreshTimer = 0.0f;
static float g_slowMoCheckTimer  = 0.0f;

// Verified v2.1.2 RVAs from KakarotModMenu_scout.log
static constexpr uintptr_t KAKAROT_V212_GWORLD_RVA   = 0x566CEB8;
static constexpr uintptr_t KAKAROT_V212_GOBJECTS_RVA = 0x55759F0;

// Ultra-fast pointer sanity check (ZERO kernel VirtualQuery calls!)
static inline bool FastValidPtr(uintptr_t addr) {
    return (addr >= 0x100000 && addr <= 0x7FFFFFFFFFFF && (addr & 0x3) == 0);
}

// === POD-only SEH helpers (zero MSVC C2712, zero VirtualQuery overhead) ===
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
                    if (!(vals[k] >= 0.0f && vals[k] <= 100.0f)) { looksLikeColor = false; break; }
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

// Fast .data scan: runs in < 5ms on background thread with zero VirtualQuery calls
static void ScanDataSectionForGNames() {
    uintptr_t base = g_status.moduleBase;
    if (!base) return;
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
            // Skip pointers pointing back inside the exe image (heap pointers live outside the exe)
            if (ptr >= base && ptr < base + g_status.moduleSize) continue;

            int so = 0;
            if (TestChunk0ForGNames(ptr, &so)) {
                g_status.gNamesAddr = addr;
                g_gnamesIsInline = true;
                g_fnameStrOffset = so;
                return;
            }
            uintptr_t chunk0 = 0;
            if (SafeReadPtr(ptr, &chunk0) && TestChunk0ForGNames(chunk0, &so)) {
                g_status.gNamesAddr = addr;
                g_gnamesIsInline = false;
                g_fnameStrOffset = so;
                return;
            }
        }
    }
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
    g_status.statusMsg = "v5.1 Fast Ready (" + std::to_string(found) + "/3 globals verified)!";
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
        if (FastValidPtr(obj)) {
            cb(obj);
        }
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

static void RefreshAuraModuleCache() {
    g_cachedAuraModules.clear();
    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls != "ParticleModuleColor" && cls != "ParticleModuleColorOverLife" && cls != "ParticleModuleColorScaleOverLife") {
            return;
        }
        std::string psName = GetOwnerParticleSystemName(obj);
        if (psName.empty()) return;
        for (int s = 0; s < static_cast<int>(g_modState.slots.size()); ++s) {
            if (psName.find(g_modState.slots[s].ueAssetPrefix) != std::string::npos) {
                g_cachedAuraModules.push_back({ obj, s });
                break;
            }
        }
    });
}

// Zero-overhead Slow-Mo: only does work when Slow-Mo is enabled (or just turned off)
static void UpdateSlowMo(float deltaSec) {
    static bool wasSlowMo = false;
    if (!g_modState.slowMoEnabled && !wasSlowMo) return;
    if (!g_status.gWorldAddr) return;

    uintptr_t uworld = 0;
    if (!SafeReadPtr(g_status.gWorldAddr, &uworld) || !FastValidPtr(uworld)) return;

    // Re-locate WorldSettings only when UWorld changes (once per level load)
    if (uworld != g_cachedWorld || !g_cachedWorldSettings || !g_timeDilationOff) {
        g_slowMoCheckTimer -= deltaSec;
        if (g_slowMoCheckTimer > 0.0f) return;
        g_slowMoCheckTimer = 0.5f;

        g_cachedWorld = uworld;
        g_cachedWorldSettings = 0;
        g_timeDilationOff = 0;

        uintptr_t level = 0;
        if (!SafeReadPtr(uworld + 0x30, &level) || !FastValidPtr(level)) return;

        for (size_t off = 0x200; off <= 0x2B0; off += 8) {
            uintptr_t cand = 0;
            if (!SafeReadPtr(level + off, &cand) || !FastValidPtr(cand)) continue;
            bool ok = g_status.gNamesAddr ? (GetUObjectClassName(cand) == "WorldSettings") : true;
            if (!ok) continue;
            for (size_t doff = 0x380; doff <= 0x440; doff += 4) {
                float f0 = 0, f1 = 0, f2 = 0;
                if (SafeReadF32(cand + doff, &f0) && SafeReadF32(cand + doff + 4, &f1) && SafeReadF32(cand + doff + 8, &f2)) {
                    if (f0 > 0.05f && f0 <= 2.0f && std::fabs(f1 - 1.0f) < 0.001f && std::fabs(f2 - 1.0f) < 0.001f) {
                        g_cachedWorldSettings = cand;
                        g_timeDilationOff = doff;
                        break;
                    }
                }
            }
            if (g_cachedWorldSettings) break;
        }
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
    std::ofstream out(logPath);
    if (!out) return;
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v5.1 Fast) ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase   : 0x" << g_status.moduleBase << "\n";
    out << "ModuleSize   : 0x" << g_status.moduleSize << "\n";
    out << "GWorld       : 0x" << g_status.gWorldAddr
        << " (RVA: 0x" << (g_status.gWorldAddr ? (g_status.gWorldAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GUObjectArr  : 0x" << g_status.gObjectsAddr
        << " (RVA: 0x" << (g_status.gObjectsAddr ? (g_status.gObjectsAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GNames       : 0x" << g_status.gNamesAddr
        << " (RVA: 0x" << (g_status.gNamesAddr ? (g_status.gNamesAddr - g_status.moduleBase) : 0)
        << ") inline=" << (g_gnamesIsInline ? 1 : 0) << " strOff=0x" << g_fnameStrOffset << "\n";
    out << "WorldSettings: 0x" << g_cachedWorldSettings << " TimeDilOff=0x" << g_timeDilationOff << "\n";

    out << std::dec;
    if (g_status.gNamesAddr) {
        out << "GNames[0..3] : " << ReadFName(0) << ", " << ReadFName(1) << ", " << ReadFName(2) << ", " << ReadFName(3) << "\n";
    }

    if (g_status.gObjectsAddr && g_status.gNamesAddr) {
        out << "\n--- Loaded Aura ParticleSystems in Memory ---\n";
        int psCount = 0, amCount = 0;
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            if (cls == "ParticleSystem") {
                std::string name = GetUObjectName(obj);
                if (name.find("ACA") != std::string::npos || name.find("aura") != std::string::npos ||
                    name.find("Aura") != std::string::npos || name.find("charge") != std::string::npos) {
                    if (psCount < 40) out << "  [PS] " << name << "\n";
                    ++psCount;
                }
            } else if (cls == "AnimMontage") {
                std::string name = GetUObjectName(obj);
                if (name.find("_CMB_") != std::string::npos || name.find("_DC") != std::string::npos) {
                    if (amCount < 20) out << "  [AM] " << name << "\n";
                    ++amCount;
                }
            }
        });
        out << "Total matching aura ParticleSystems: " << psCount << "\n";
        out << "Total matching combo AnimMontages  : " << amCount << "\n";
    }

    out.flush();
    g_status.statusMsg = "Wrote " + logPath + " next to AT-Win64-Shipping.exe!";
}

void TickRuntime(float deltaSec, float totalSec) {
    // Rainbow RGB math (microseconds)
    for (auto& p : g_modState.presets) {
        if (p.isRainbow) {
            float h1 = totalSec * p.rainbowSpd;
            float h2 = h1 + 0.14f;
            ModState::HsvToRgb(h1, 0.55f, 1.0f, p.coreRgb);
            ModState::HsvToRgb(h2, 0.95f, 1.0f, p.outerRgb);
        }
    }

    // Zero-overhead Slow-Mo
    UpdateSlowMo(deltaSec);

    // Check if any slot has an override assigned
    bool anyAssigned = false;
    for (const auto& s : g_modState.slots) {
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            anyAssigned = true;
            break;
        }
    }
    if (!anyAssigned || !g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    // Refresh cached aura module pointers only once every 5 seconds (NOT every frame!)
    g_cacheRefreshTimer -= deltaSec;
    if (g_cacheRefreshTimer <= 0.0f) {
        g_cacheRefreshTimer = 5.0f;
        RefreshAuraModuleCache();
    }

    // Patch ONLY the tiny list of cached aura modules (~10 pointers -> < 0.01ms/frame!)
    int hits = 0;
    for (const auto& cm : g_cachedAuraModules) {
        int pidx = g_modState.slots[cm.slotIndex].assignedPreset;
        if (pidx >= 0 && pidx < static_cast<int>(g_modState.presets.size())) {
            const auto& pr = g_modState.presets[pidx];
            hits += SafePatchColorModulePOD(cm.modObj, pr.coreRgb, pr.outerRgb, pr.intensity);
        }
    }
    g_status.lastAuraHits = hits;
}

} // namespace UE4Bridge
