#include <windows.h>
#include "presets.h"
#include "ue4_bridge.h"
#include "dx11_hook.h"

ModState g_modState;

static DWORD WINAPI InitThread(LPVOID) {
    Sleep(2500); // Wait for AT-Win64-Shipping.exe DX11 swapchain & UE4 init
    g_modState.InitDefaults();
    g_modState.LoadCustomPresets("KakarotModMenu_presets.txt");
    UE4Bridge::Initialize();
    DX11Hook::Install();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        HANDLE th = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        DX11Hook::Shutdown();
    }
    return TRUE;
}
