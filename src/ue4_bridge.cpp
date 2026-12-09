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
static bool      g_gnamesIsInline     = false; // false = *gNamesAddr -> TNameEntryArray*; true = gNamesAddr IS TNameEntryArray
static int       g_fnameStrOffset     = 0x10;
static int       g_fobjectClassOffset = 0x10;
static int       g_fobjectNameOffset  = 0x18;
static int       g_fobjectOuterOffset = 0x20;
static uintptr_t g_cachedWorldSettings = 0;
static size_t    g_timeDilationOff     = 0;
static int       g_montagesPatched     = 0;

// Verified v2.1.2 RVAs directly from KakarotModMenu_scout.log!
static constexpr uintptr_t KAKAROT_V212_GWORLD_RVA   = 0x566CEB8;
static constexpr uintptr_t KAKAROT_V212_GOBJECTS_RVA = 0x55759F0;

static bool IsReadablePtr(uintptr_t addr, size_t len = 8) {
    if (addr < 0x10000 || addr > 0x7FFFFFFFFFFF) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    DWORD p = mbi.Protect & 0xFF;
    bool ok = (p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
               p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY);
    if (!ok) return false;
    return (addr + len) <= (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
}

// === POD-only SEH helpers (zero MSVC C2712) ===
static bool SafeReadPtr(uintptr_t addr, uintptr_t* outVal) {
    __try { *outVal = *reinterpret_cast<const uintptr_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadI32(uintptr_t addr, int32_t* outVal) {
    __try { *outVal = *reinterpret_cast<const int32_t*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadF32(uintptr_t addr, float* outVal) {
    __try { *outVal = *reinterpret_cast<const float*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeWriteF32(uintptr_t addr, float val) {
    __try { *reinterpret_cast<float*>(addr) = val; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool SafeReadAscii(uintptr_t addr, char* outBuf, int maxLen) {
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
    int patched = 0;
    __try {
        for (size_t off = 0x38; off <= 0xE8; off += 8) {
            uintptr_t arrData = *reinterpret_cast<const uintptr_t*>(modObj + off);
            int32_t   arrNum  = *reinterpret_cast<const int32_t*>(modObj + off + 8);
            int32_t   arrMax  = *reinterpret_cast<const int32_t*>(modObj + off + 12);
            if (arrNum >= 3 && arrNum <= 64 && arrMax >= arrNum && arrMax <= 128 &&
                (arrNum % 3 == 0 || arrNum == 4 || arrNum == 6)) {
                if (!IsReadablePtr(arrData, static_cast<size_t>(arrNum) * sizeof(float))) continue;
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
    if (chunk0 < 0x10000000 || !IsReadablePtr(chunk0, 0x20)) return false;
    uintptr_t e0 = 0, e1 = 0;
    if (!SafeReadPtr(chunk0, &e0) || !SafeReadPtr(chunk0 + 8, &e1)) return false;
    if (e0 < 0x10000000 || e1 < 0x10000000 || !IsReadablePtr(e0, 0x28) || !IsReadablePtr(e1, 0x28)) return false;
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
        if (!SafeReadPtr(g_status.gNamesAddr, &arrayAddr) || !IsReadablePtr(arrayAddr, 0x40)) return "";
    }
    int chunkIdx = nameIdx / 16384;
    int withinIdx = nameIdx % 16384;
    if (chunkIdx < 0 || chunkIdx >= 128) return "";
    uintptr_t chunkPtr = 0;
    if (!SafeReadPtr(arrayAddr + static_cast<size_t>(chunkIdx) * 8, &chunkPtr)) return "";
    if (!IsReadablePtr(chunkPtr + static_cast<size_t>(withinIdx) * 8, 8)) return "";
    uintptr_t entryPtr = 0;
    if (!SafeReadPtr(chunkPtr + static_cast<size_t>(withinIdx) * 8, &entryPtr)) return "";
    if (!IsReadablePtr(entryPtr + g_fnameStrOffset, 32)) return "";
    char buf[128]{};
    if (!SafeReadAscii(entryPtr + g_fnameStrOffset, buf, sizeof(buf))) return "";
    return std::string(buf);
}

static std::string GetUObjectName(uintptr_t obj) {
    if (!IsReadablePtr(obj, 0x28)) return "";
    int32_t idx = 0;
    if (!SafeReadI32(obj + g_fobjectNameOffset, &idx)) return "";
    return ReadFName(idx);
}

static std::string GetUObjectClassName(uintptr_t obj) {
    if (!IsReadablePtr(obj, 0x28)) return "";
    uintptr_t cls = 0;
    if (!SafeReadPtr(obj + g_fobjectClassOffset, &cls) || !cls) return "";
    return GetUObjectName(cls);
}

static uintptr_t GetUObjectOuter(uintptr_t obj) {
    if (!IsReadablePtr(obj, 0x28)) return 0;
    uintptr_t outer = 0;
    if (!SafeReadPtr(obj + g_fobjectOuterOffset, &outer)) return 0;
    return outer;
}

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
            if (!SafeReadPtr(addr, &ptr) || ptr < 0x10000000) continue;

            // Case 1: Inline TNameEntryArray (addr holds Chunks[0] directly)
            int so = 0;
            if (TestChunk0ForGNames(ptr, &so)) {
                g_status.gNamesAddr = addr;
                g_gnamesIsInline = true;
                g_fnameStrOffset = so;
                return;
            }
            // Case 2: Pointer to TNameEntryArray (*addr -> Chunks[0])
            if (IsReadablePtr(ptr, 0x10)) {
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
}

static void SafeScanInternal() {
    HMODULE hMod = GetModuleHandleA(nullptr);
    if (!hMod) return;
    MODULEINFO mi{};
    if (!GetModuleInformation(GetCurrentProcess(), hMod, &mi, sizeof(mi))) return;

    g_status.moduleBase = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    g_status.moduleSize = static_cast<size_t>(mi.SizeOfImage);

    // 1) Lock verified v2.1.2 GWorld & GUObjectArray RVAs
    if (KAKAROT_V212_GWORLD_RVA < g_status.moduleSize) {
        g_status.gWorldAddr = g_status.moduleBase + KAKAROT_V212_GWORLD_RVA;
    }
    if (KAKAROT_V212_GOBJECTS_RVA < g_status.moduleSize) {
        g_status.gObjectsAddr = g_status.moduleBase + KAKAROT_V212_GOBJECTS_RVA;
        g_gobjectsPtr = g_status.gObjectsAddr;
        g_gobjectsNum = g_status.gObjectsAddr + 0x14;
    }

    // 2) Direct .data section scan for GNames (handles both pointer & inline TNameEntryArray)
    ScanDataSectionForGNames();

    g_status.scanned = true;
    int found = (g_status.gWorldAddr ? 1 : 0) + (g_status.gObjectsAddr ? 1 : 0) + (g_status.gNamesAddr ? 1 : 0);
    g_status.statusMsg = "v5 Ready (" + std::to_string(found) + "/3 globals verified)!";
    BootLog::Write(g_status.statusMsg);
}

template <typename Fn>
static void ForEachUObject(Fn&& cb) {
    if (!g_gobjectsPtr || !g_status.gNamesAddr) return;
    uintptr_t chunks = 0;
    int32_t numEl = 0;
    if (!SafeReadPtr(g_gobjectsPtr, &chunks) || !SafeReadI32(g_gobjectsNum, &numEl)) return;
    if (!IsReadablePtr(chunks, 8) || numEl <= 0 || numEl > 2500000) return;
    const int32_t perChunk = 65536;
    for (int32_t i = 0; i < numEl; ++i) {
        int32_t cIdx = i / perChunk;
        int32_t inIdx = i % perChunk;
        uintptr_t chunk = 0;
        if (!SafeReadPtr(chunks + static_cast<size_t>(cIdx) * 8, &chunk) || !chunk) continue;
        uintptr_t obj = 0;
        if (!SafeReadPtr(chunk + static_cast<size_t>(inIdx) * 24, &obj)) continue;
        if (obj && IsReadablePtr(obj, 0x30)) {
            cb(obj);
        }
    }
}

static std::string GetOwnerParticleSystemName(uintptr_t obj) {
    uintptr_t cur = GetUObjectOuter(obj);
    for (int depth = 0; depth < 6 && cur; ++depth) {
        std::string cls = GetUObjectClassName(cur);
        if (cls == "ParticleSystem") {
            return GetUObjectName(cur);
        }
        cur = GetUObjectOuter(cur);
    }
    return "";
}

// Works with OR without GNames!
static void UpdateSlowMo() {
    if (!g_status.gWorldAddr) return;
    uintptr_t uworld = 0;
    if (!SafeReadPtr(g_status.gWorldAddr, &uworld) || !IsReadablePtr(uworld, 0x40)) return;
    uintptr_t level = 0;
    if (!SafeReadPtr(uworld + 0x30, &level) || !IsReadablePtr(level, 0x2C0)) return;

    uintptr_t ws = 0;
    size_t foundDilOff = 0;

    for (size_t off = 0x200; off <= 0x2B0; off += 8) {
        uintptr_t cand = 0;
        if (!SafeReadPtr(level + off, &cand) || !IsReadablePtr(cand, 0x460)) continue;

        bool nameMatch = false;
        if (g_status.gNamesAddr) {
            nameMatch = (GetUObjectClassName(cand) == "WorldSettings");
        }
        if (nameMatch || !g_status.gNamesAddr) {
            // Look for TimeDilation / MatineeTimeDilation / DemoPlayTimeDilation (three consecutive 1.0f floats)
            for (size_t doff = 0x380; doff <= 0x440; doff += 4) {
                float f0 = 0, f1 = 0, f2 = 0;
                if (SafeReadF32(cand + doff, &f0) && SafeReadF32(cand + doff + 4, &f1) && SafeReadF32(cand + doff + 8, &f2)) {
                    if (f0 > 0.05f && f0 <= 2.0f && std::fabs(f1 - 1.0f) < 0.001f && std::fabs(f2 - 1.0f) < 0.001f) {
                        ws = cand;
                        foundDilOff = doff;
                        break;
                    }
                }
            }
            if (ws) break;
        }
    }

    if (ws && foundDilOff) {
        g_cachedWorldSettings = ws;
        g_timeDilationOff = foundDilOff;
        static bool wasSlowMo = false;
        if (g_modState.slowMoEnabled) {
            SafeWriteF32(ws + g_timeDilationOff, g_modState.slowMoScale);
            wasSlowMo = true;
        } else if (wasSlowMo) {
            SafeWriteF32(ws + g_timeDilationOff, 1.0f);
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
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v5) ===\n";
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
        int psCount = 0;
        int amCount = 0;
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            if (cls == "ParticleSystem") {
                std::string name = GetUObjectName(obj);
                if (name.find("ACA") != std::string::npos || name.find("aura") != std::string::npos ||
                    name.find("Aura") != std::string::npos || name.find("charge") != std::string::npos ||
                    name.find("Heat") != std::string::npos) {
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

static float g_applyCooldown = 0.0f;

void TickRuntime(float deltaSec, float totalSec) {
    bool anyRainbowActive = false;
    for (auto& p : g_modState.presets) {
        if (p.isRainbow) {
            float h1 = totalSec * p.rainbowSpd;
            float h2 = h1 + 0.14f;
            ModState::HsvToRgb(h1, 0.55f, 1.0f, p.coreRgb);
            ModState::HsvToRgb(h2, 0.95f, 1.0f, p.outerRgb);
        }
    }

    // Live HUD-style Slow-Mo (F2) — works immediately!
    UpdateSlowMo();

    bool anyAssigned = false;
    for (const auto& s : g_modState.slots) {
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            anyAssigned = true;
            if (g_modState.presets[s.assignedPreset].isRainbow) anyRainbowActive = true;
        }
    }

    if (!g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    g_applyCooldown -= deltaSec;
    if (g_applyCooldown > 0.0f) return;
    g_applyCooldown = anyRainbowActive ? 0.066f : 0.75f;

    int hits = 0;
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (anyAssigned && (cls == "ParticleModuleColor" || cls == "ParticleModuleColorOverLife" || cls == "ParticleModuleColorScaleOverLife")) {
            std::string psName = GetOwnerParticleSystemName(obj);
            if (psName.empty()) return;
            for (const auto& slot : g_modState.slots) {
                if (slot.assignedPreset < 0 || slot.assignedPreset >= static_cast<int>(g_modState.presets.size())) continue;
                if (psName.find(slot.ueAssetPrefix) != std::string::npos) {
                    const auto& pr = g_modState.presets[slot.assignedPreset];
                    hits += SafePatchColorModulePOD(obj, pr.coreRgb, pr.outerRgb, pr.intensity);
                    break;
                }
            }
        }
    });
    g_status.lastAuraHits = hits;
}

} // namespace UE4Bridge
