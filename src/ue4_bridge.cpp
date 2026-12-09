#include "ue4_bridge.h"
#include "presets.h"
#include "boot_log.h"
#include <windows.h>
#include <psapi.h>
#include <fstream>
#include <iomanip>
#include <vector>
#include <cstring>

static UE4ScanStatus g_status;
static uintptr_t g_gobjectsPtr = 0;
static uintptr_t g_gobjectsNum = 0;
static int       g_fobjectClassOffset = 0x10;
static int       g_fobjectNameOffset  = 0x18;
static int       g_fobjectOuterOffset = 0x20;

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

// === POD-only SEH helpers (zero C++ object unwinding -> zero MSVC C2712) ===
static bool SafeReadPtr(uintptr_t addr, uintptr_t* outVal) {
    __try {
        *outVal = *reinterpret_cast<const uintptr_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeReadI32(uintptr_t addr, int32_t* outVal) {
    __try {
        *outVal = *reinterpret_cast<const int32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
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

static uintptr_t FindPattern(uintptr_t base, size_t size, const uint8_t* pat, const char* mask, size_t startOff = 0) {
    size_t len = strlen(mask);
    if (size < len || startOff + len > size) return 0;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(base);
    for (size_t i = startOff; i <= size - len; ++i) {
        bool ok = true;
        for (size_t j = 0; j < len; ++j) {
            if (mask[j] != '?' && data[i + j] != pat[j]) {
                ok = false;
                break;
            }
        }
        if (ok) return base + i;
    }
    return 0;
}

static uintptr_t ResolveRip(uintptr_t instrAddr, int dispOff, int instrLen) {
    if (!instrAddr || !IsReadablePtr(instrAddr + dispOff, 4)) return 0;
    int32_t rel = 0;
    if (!SafeReadI32(instrAddr + dispOff, &rel)) return 0;
    return instrAddr + instrLen + rel;
}

static std::string ReadFName(int32_t nameIdx) {
    if (!g_status.gNamesAddr || nameIdx < 0 || nameIdx > 2000000) return "";
    uintptr_t gnamesPtr = 0;
    if (!SafeReadPtr(g_status.gNamesAddr, &gnamesPtr) || !IsReadablePtr(gnamesPtr, 0x100)) return "";
    int chunkIdx = nameIdx / 16384;
    int withinIdx = nameIdx % 16384;
    if (chunkIdx < 0 || chunkIdx >= 128) return "";
    uintptr_t chunkPtr = 0;
    if (!SafeReadPtr(gnamesPtr + static_cast<size_t>(chunkIdx) * 8, &chunkPtr)) return "";
    if (!IsReadablePtr(chunkPtr + static_cast<size_t>(withinIdx) * 8, 8)) return "";
    uintptr_t entryPtr = 0;
    if (!SafeReadPtr(chunkPtr + static_cast<size_t>(withinIdx) * 8, &entryPtr)) return "";
    if (!IsReadablePtr(entryPtr + 0x10, 32)) return "";
    char buf[128]{};
    if (!SafeReadAscii(entryPtr + 0x10, buf, sizeof(buf))) return "";
    return std::string(buf);
}

static bool VerifyGNamesCandidate(uintptr_t addr) {
    if (!IsReadablePtr(addr, 8)) return false;
    uintptr_t old = g_status.gNamesAddr;
    g_status.gNamesAddr = addr;
    std::string n0 = ReadFName(0);
    std::string n1 = ReadFName(1);
    g_status.gNamesAddr = old;
    return (n0 == "None" && (n1 == "ByteProperty" || n1 == "IntProperty" || n1.size() > 2));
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

static bool VerifyGObjectsCandidate(uintptr_t objectsFieldAddr) {
    if (!IsReadablePtr(objectsFieldAddr, 0x20)) return false;
    uintptr_t chunks = 0, chunk0 = 0, obj0 = 0;
    int32_t maxEl = 0, numEl = 0, numCh = 0;
    if (!SafeReadPtr(objectsFieldAddr, &chunks)) return false;
    if (!SafeReadI32(objectsFieldAddr + 0x10, &maxEl)) return false;
    if (!SafeReadI32(objectsFieldAddr + 0x14, &numEl)) return false;
    if (!SafeReadI32(objectsFieldAddr + 0x1C, &numCh)) return false;
    if (!IsReadablePtr(chunks, 8)) return false;
    if (numEl < 5000 || numEl > 2500000 || maxEl < numEl || numCh < 1 || numCh > 128) return false;
    if (!SafeReadPtr(chunks, &chunk0) || !IsReadablePtr(chunk0, 0x30)) return false;
    if (!SafeReadPtr(chunk0, &obj0) || !IsReadablePtr(obj0, 0x28)) return false;
    return true;
}

static uintptr_t FindStringXref(uintptr_t base, size_t size, const wchar_t* wstr) {
    size_t wlen = wcslen(wstr);
    size_t blen = (wlen + 1) * 2;
    const uint8_t* target = reinterpret_cast<const uint8_t*>(wstr);
    const uint8_t* data = reinterpret_cast<const uint8_t*>(base);
    uintptr_t strAddr = 0;
    for (size_t i = 0; i + blen < size; i += 2) {
        if (memcmp(data + i, target, blen) == 0) {
            strAddr = base + i;
            break;
        }
    }
    if (!strAddr) return 0;
    for (size_t i = 0; i + 7 < size; ++i) {
        if ((data[i] == 0x48 || data[i] == 0x4C) && data[i + 1] == 0x8D && (data[i + 2] & 0xC7) == 0x05) {
            int32_t disp = *reinterpret_cast<const int32_t*>(data + i + 3);
            if (base + i + 7 + disp == strAddr) {
                return base + i;
            }
        }
    }
    return 0;
}

static void SafeScanInternal() {
    HMODULE hMod = GetModuleHandleA(nullptr);
    if (!hMod) return;
    MODULEINFO mi{};
    if (!GetModuleInformation(GetCurrentProcess(), hMod, &mi, sizeof(mi))) return;

    g_status.moduleBase = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    g_status.moduleSize = static_cast<size_t>(mi.SizeOfImage);

    struct Sig { const uint8_t* pat; const char* mask; int disp; int len; };

    // 1) GNames
    const uint8_t gn1[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x85, 0xC0, 0x75, 0x5F };
    const uint8_t gn2[] = { 0x48, 0x89, 0x1D, 0,0,0,0, 0x48, 0x8B, 0x5C, 0x24, 0x20 };
    const uint8_t gn3[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x85, 0xC0, 0x75, 0, 0xB9 };
    const uint8_t gn4[] = { 0x48, 0x8B, 0x0D, 0,0,0,0, 0x48, 0x85, 0xC9, 0x75 };
    const uint8_t gn5[] = { 0x75, 0x09, 0x48, 0x8B, 0x05, 0,0,0,0, 0xEB };
    Sig gnSigs[] = {
        { gn1, "xxx????xxxxx",  3, 7 },
        { gn2, "xxx????xxxxx",  3, 7 },
        { gn3, "xxx????xxxx?x", 3, 7 },
        { gn4, "xxx????xxxx",   3, 7 },
        { gn5, "xxxxx????x",    5, 9 }
    };
    for (const auto& s : gnSigs) {
        size_t off = 0;
        while (!g_status.gNamesAddr) {
            uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, s.pat, s.mask, off);
            if (!hit) break;
            uintptr_t cand = ResolveRip(hit, s.disp, s.len);
            if (VerifyGNamesCandidate(cand)) {
                g_status.gNamesAddr = cand;
                break;
            }
            off = (hit - g_status.moduleBase) + 1;
        }
        if (g_status.gNamesAddr) break;
    }

    // 2) GUObjectArray
    const uint8_t go1[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x8B, 0x0C, 0xC8, 0x48, 0x8D, 0x04, 0xD1 };
    const uint8_t go2[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x8B, 0x0C, 0xC8, 0x48, 0x8D, 0x1C, 0xD1 };
    const uint8_t go3[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x8B, 0x0C, 0xC8 };
    const uint8_t go4[] = { 0x48, 0x8B, 0x0D, 0,0,0,0, 0x48, 0x8B, 0x04, 0xC1 };
    Sig goSigs[] = {
        { go1, "xxx????xxxxxxxx", 3, 7 },
        { go2, "xxx????xxxxxxxx", 3, 7 },
        { go3, "xxx????xxxx",     3, 7 },
        { go4, "xxx????xxxx",     3, 7 }
    };
    for (const auto& s : goSigs) {
        size_t off = 0;
        while (!g_status.gObjectsAddr) {
            uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, s.pat, s.mask, off);
            if (!hit) break;
            uintptr_t cand = ResolveRip(hit, s.disp, s.len);
            if (VerifyGObjectsCandidate(cand)) {
                g_status.gObjectsAddr = cand;
                g_gobjectsPtr = cand;
                g_gobjectsNum = cand + 0x14;
                break;
            }
            off = (hit - g_status.moduleBase) + 1;
        }
        if (g_status.gObjectsAddr) break;
    }

    // 3) GWorld
    const uint8_t gw1[] = { 0x48, 0x8B, 0x1D, 0,0,0,0, 0x48, 0x85, 0xDB, 0x74, 0, 0x41, 0xB0, 0x01 };
    const uint8_t gw2[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x3B, 0xC3, 0x48, 0x0F, 0x44 };
    const uint8_t gw3[] = { 0x48, 0x8B, 0x3D, 0,0,0,0, 0x48, 0x85, 0xFF, 0x0F, 0x84 };
    const uint8_t gw4[] = { 0x48, 0x8B, 0x05, 0,0,0,0, 0x48, 0x85, 0xC0, 0x74, 0, 0x48, 0x8B, 0x80 };
    Sig gwSigs[] = {
        { gw1, "xxx????xxxx?xxx", 3, 7 },
        { gw2, "xxx????xxxxxx",   3, 7 },
        { gw3, "xxx????xxxxx",    3, 7 },
        { gw4, "xxx????xxxx?xxx", 3, 7 }
    };
    for (const auto& s : gwSigs) {
        uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, s.pat, s.mask);
        if (hit) {
            uintptr_t cand = ResolveRip(hit, s.disp, s.len);
            if (IsReadablePtr(cand, 8)) {
                g_status.gWorldAddr = cand;
                break;
            }
        }
    }

    g_status.scanned = true;
    int found = (g_status.gWorldAddr ? 1 : 0) + (g_status.gObjectsAddr ? 1 : 0) + (g_status.gNamesAddr ? 1 : 0);
    g_status.statusMsg = "Scan complete (" + std::to_string(found) + "/3 globals verified).";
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
    out << "=== Kakarot Mod Menu UE4.21 Scout Log (v3) ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase  : 0x" << g_status.moduleBase << "\n";
    out << "ModuleSize  : 0x" << g_status.moduleSize << "\n";
    out << "GWorld      : 0x" << g_status.gWorldAddr
        << " (RVA: 0x" << (g_status.gWorldAddr ? (g_status.gWorldAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GUObjectArr : 0x" << g_status.gObjectsAddr
        << " (RVA: 0x" << (g_status.gObjectsAddr ? (g_status.gObjectsAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GNames      : 0x" << g_status.gNamesAddr
        << " (RVA: 0x" << (g_status.gNamesAddr ? (g_status.gNamesAddr - g_status.moduleBase) : 0) << ")\n";

    if (!g_status.gNamesAddr || !g_status.gObjectsAddr || !g_status.gWorldAddr) {
        out << "\n--- String XREF Fallback Hints ---\n";
        const wchar_t* probes[] = { L"ByteProperty", L"SeamlessTravel FlushLevelStreaming", L"MaxObjectsNotConsideredByGC" };
        for (auto* w : probes) {
            uintptr_t x = FindStringXref(g_status.moduleBase, g_status.moduleSize, w);
            out << "XREF RVA: 0x" << (x ? (x - g_status.moduleBase) : 0);
            if (x && IsReadablePtr(x - 16, 48)) {
                out << " bytes:";
                const uint8_t* b = reinterpret_cast<const uint8_t*>(x - 16);
                for (int i = 0; i < 48; ++i) out << " " << std::setw(2) << std::setfill('0') << (int)b[i];
            }
            out << "\n";
        }
    }

    out << std::dec;
    if (g_status.gNamesAddr) {
        out << "\nGNames[0..3]: " << ReadFName(0) << ", " << ReadFName(1) << ", " << ReadFName(2) << ", " << ReadFName(3) << "\n";
    }

    if (g_status.gObjectsAddr && g_status.gNamesAddr) {
        out << "\n--- Loaded Aura ParticleSystems in Memory ---\n";
        int psCount = 0;
        ForEachUObject([&](uintptr_t obj) {
            std::string cls = GetUObjectClassName(obj);
            if (cls == "ParticleSystem") {
                std::string name = GetUObjectName(obj);
                if (name.find("ACA") != std::string::npos || name.find("aura") != std::string::npos ||
                    name.find("Aura") != std::string::npos || name.find("charge") != std::string::npos) {
                    out << "  [PS] " << name << "\n";
                    ++psCount;
                }
            }
        });
        out << "Total matching aura ParticleSystems: " << psCount << "\n";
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

    bool anyAssigned = false;
    for (const auto& s : g_modState.slots) {
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            anyAssigned = true;
            if (g_modState.presets[s.assignedPreset].isRainbow) anyRainbowActive = true;
        }
    }

    if (!anyAssigned || !g_status.gObjectsAddr || !g_status.gNamesAddr) return;

    g_applyCooldown -= deltaSec;
    if (g_applyCooldown > 0.0f) return;
    g_applyCooldown = anyRainbowActive ? 0.066f : 1.0f;

    int hits = 0;
    ForEachUObject([&](uintptr_t obj) {
        std::string cls = GetUObjectClassName(obj);
        if (cls != "ParticleModuleColor" && cls != "ParticleModuleColorOverLife" && cls != "ParticleModuleColorScaleOverLife") {
            return;
        }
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
    });
    g_status.lastAuraHits = hits;
}

} // namespace UE4Bridge
