#include "ue4_bridge.h"
#include "presets.h"
#include <windows.h>
#include <psapi.h>
#include <fstream>
#include <iomanip>
#include <vector>

static UE4ScanStatus g_status;

static uintptr_t FindPattern(uintptr_t base, size_t size, const uint8_t* pat, const char* mask) {
    size_t len = strlen(mask);
    if (size < len) return 0;
    const uint8_t* data = reinterpret_cast<const uint8_t*>(base);
    for (size_t i = 0; i <= size - len; ++i) {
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

static uintptr_t ResolveRipRelative(uintptr_t instrAddr, int dispOffset, int instrLen) {
    if (!instrAddr) return 0;
    int32_t rel = *reinterpret_cast<int32_t*>(instrAddr + dispOffset);
    return instrAddr + instrLen + rel;
}

static void SafeScanInternal() {
    HMODULE hMod = GetModuleHandleA(nullptr);
    if (!hMod) return;
    MODULEINFO mi{};
    if (!GetModuleInformation(GetCurrentProcess(), hMod, &mi, sizeof(mi))) return;

    g_status.moduleBase = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
    g_status.moduleSize = static_cast<size_t>(mi.SizeOfImage);

    // Common UE4.21 Shipping x64 signatures (RIP-relative mov/lea)
    // 1) GWorld: 48 8B 1D ?? ?? ?? ?? 48 85 DB 74 ?? 41 B0 01
    {
        const uint8_t pat[] = { 0x48, 0x8B, 0x1D, 0, 0, 0, 0, 0x48, 0x85, 0xDB, 0x74, 0, 0x41, 0xB0, 0x01 };
        uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, pat, "xxx????xxxx?xxx");
        if (hit) g_status.gWorldAddr = ResolveRipRelative(hit, 3, 7);
    }
    // Fallback GWorld: 48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8B 80
    if (!g_status.gWorldAddr) {
        const uint8_t pat[] = { 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x85, 0xC0, 0x74, 0, 0x48, 0x8B, 0x80 };
        uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, pat, "xxx????xxxx?xxx");
        if (hit) g_status.gWorldAddr = ResolveRipRelative(hit, 3, 7);
    }

    // 2) GUObjectArray: 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E8
    {
        const uint8_t pat[] = { 0x48, 0x8D, 0x0D, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x48, 0x8D, 0x0D };
        uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, pat, "xxx????x????xxx");
        if (hit) g_status.gObjectsAddr = ResolveRipRelative(hit, 3, 7);
    }

    // 3) GNames: 48 8B 05 ?? ?? ?? ?? 48 85 C0 75 ?? B9 ?? ?? ?? ?? 48 89 5C 24
    {
        const uint8_t pat[] = { 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x85, 0xC0, 0x75, 0, 0xB9 };
        uintptr_t hit = FindPattern(g_status.moduleBase, g_status.moduleSize, pat, "xxx????xxxx?x");
        if (hit) g_status.gNamesAddr = ResolveRipRelative(hit, 3, 7);
    }

    g_status.scanned = true;
    int found = (g_status.gWorldAddr ? 1 : 0) + (g_status.gObjectsAddr ? 1 : 0) + (g_status.gNamesAddr ? 1 : 0);
    g_status.statusMsg = "Scan complete (" + std::to_string(found) + "/3 globals matched). Click 'Dump Scout Log' if any need v2.10 tuning.";
}

namespace UE4Bridge {

void Initialize() {
    __try {
        SafeScanInternal();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_status.statusMsg = "Scanner caught exception (safe fallback active).";
    }
}

const UE4ScanStatus& GetStatus() {
    return g_status;
}

void DumpScoutLog(const std::string& logPath) {
    std::ofstream out(logPath);
    if (!out) return;
    out << "=== Kakarot Mod Menu UE4.21 Scout Log ===\n";
    out << std::hex << std::uppercase;
    out << "ModuleBase  : 0x" << g_status.moduleBase << "\n";
    out << "ModuleSize  : 0x" << g_status.moduleSize << "\n";
    out << "GWorld      : 0x" << g_status.gWorldAddr
        << " (RVA: 0x" << (g_status.gWorldAddr ? (g_status.gWorldAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GUObjectArr : 0x" << g_status.gObjectsAddr
        << " (RVA: 0x" << (g_status.gObjectsAddr ? (g_status.gObjectsAddr - g_status.moduleBase) : 0) << ")\n";
    out << "GNames      : 0x" << g_status.gNamesAddr
        << " (RVA: 0x" << (g_status.gNamesAddr ? (g_status.gNamesAddr - g_status.moduleBase) : 0) << ")\n";
    out << std::dec;
    out << "SlowMo      : " << (g_modState.slowMoEnabled ? "ON" : "OFF") << " (" << g_modState.slowMoScale << "x)\n";
    out << "ComboSpeed  : " << g_modState.comboSpeedScale << "x\n";
    out << "Presets     : " << g_modState.presets.size() << "\n";
    for (const auto& s : g_modState.slots) {
        out << "  Slot [" << s.label << "] (" << s.ueAssetPrefix << ") -> ";
        if (s.assignedPreset >= 0 && s.assignedPreset < static_cast<int>(g_modState.presets.size())) {
            out << g_modState.presets[s.assignedPreset].name << "\n";
        } else {
            out << "~mods Default\n";
        }
    }
    out.flush();
    g_status.statusMsg = "Wrote " + logPath + " next to AT-Win64-Shipping.exe!";
}

static void ApplyTimeDilationSafe(float targetDilation) {
    if (!g_status.gWorldAddr) return;
    __try {
        uintptr_t uworld = *reinterpret_cast<uintptr_t*>(g_status.gWorldAddr);
        if (!uworld) return;
        // UE4.21 UWorld::PersistentLevel is typically at +0x30; ULevel::WorldSettings at +0x248 or +0x250.
        // Kept read-only safe until Scout Log confirms exact v2.10 AWorldSettings::TimeDilation offset.
        (void)targetDilation;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void TickRuntime(float /*deltaSec*/, float totalSec) {
    // Update Rainbow preset live RGB every frame so both the preview & runtime stay in sync
    for (auto& p : g_modState.presets) {
        if (p.isRainbow) {
            float h1 = totalSec * p.rainbowSpd;
            float h2 = h1 + 0.14f;
            ModState::HsvToRgb(h1, 0.55f, 1.0f, p.coreRgb);
            ModState::HsvToRgb(h2, 0.95f, 1.0f, p.outerRgb);
        }
    }

    if (g_modState.slowMoEnabled) {
        ApplyTimeDilationSafe(g_modState.slowMoScale);
    }
}

} // namespace UE4Bridge
