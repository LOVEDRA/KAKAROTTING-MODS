#include <windows.h>
#include "presets.h"
#include "ue4_bridge.h"
#include "dx11_hook.h"
#include "boot_log.h"

ModState g_modState;

static DWORD WINAPI InitThread(LPVOID) {
    BootLog::Write("InitThread started inside AT-Win64-Shipping.exe!");
    Sleep(1500);
    g_modState.InitDefaults();
    g_modState.LoadCustomPresets("KakarotModMenu_presets.txt");
    UE4Bridge::Initialize();
    BootLog::Write(UE4Bridge::GetStatus().statusMsg);
    DX11Hook::Install();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        BootLog::Write("xinput1_3.dll proxy attached!");
        HANDLE th = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        DX11Hook::Shutdown();
    }
    return TRUE;
}
