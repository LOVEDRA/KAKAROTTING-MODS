#pragma once
#include <cstdint>
#include <string>

struct UE4ScanStatus {
    uintptr_t moduleBase     = 0;
    size_t    moduleSize     = 0;
    uintptr_t gObjectsAddr   = 0;
    uintptr_t gNamesAddr     = 0;
    uintptr_t gWorldAddr     = 0;
    int       lastAuraHits   = 0;
    bool      scanned        = false;
    std::string statusMsg    = "Ready to scan AT-Win64-Shipping.exe";
};

namespace UE4Bridge {
    void Initialize();
    const UE4ScanStatus& GetStatus();
    void DumpScoutLog(const std::string& logPath);
    void TickRuntime(float deltaSec, float totalSec);
}
