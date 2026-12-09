#include "xinput_proxy.h"
#include <windows.h>
#include <xinput.h>

static HMODULE g_realXInput = nullptr;

static void EnsureXInputLoaded() {
    if (g_realXInput) return;
    char sysPath[MAX_PATH]{};
    GetSystemDirectoryA(sysPath, MAX_PATH);
    lstrcatA(sysPath, "\\xinput1_3.dll");
    g_realXInput = LoadLibraryA(sysPath);
    if (!g_realXInput) {
        GetSystemDirectoryA(sysPath, MAX_PATH);
        lstrcatA(sysPath, "\\xinput1_4.dll");
        g_realXInput = LoadLibraryA(sysPath);
    }
}

template <typename Fn>
static Fn ResolveName(const char* name) {
    EnsureXInputLoaded();
    return g_realXInput ? reinterpret_cast<Fn>(GetProcAddress(g_realXInput, name)) : nullptr;
}

template <typename Fn>
static Fn ResolveOrd(WORD ord) {
    EnsureXInputLoaded();
    return g_realXInput ? reinterpret_cast<Fn>(GetProcAddress(g_realXInput, MAKEINTRESOURCEA(ord))) : nullptr;
}

namespace XInputProxy {

DWORD GetStateDirect(DWORD userIndex, XINPUT_STATE* pState) {
    using Fn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    auto fn = ResolveName<Fn>("XInputGetState");
    return fn ? fn(userIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

} // namespace XInputProxy

extern "C" {

BOOL WINAPI Proxy_XInputDllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }

DWORD WINAPI Proxy_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    auto fn = ResolveName<decltype(&Proxy_XInputGetState)>("XInputGetState");
    return fn ? fn(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    auto fn = ResolveName<decltype(&Proxy_XInputSetState)>("XInputSetState");
    return fn ? fn(dwUserIndex, pVibration) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCaps) {
    auto fn = ResolveName<decltype(&Proxy_XInputGetCapabilities)>("XInputGetCapabilities");
    return fn ? fn(dwUserIndex, dwFlags, pCaps) : ERROR_DEVICE_NOT_CONNECTED;
}

void WINAPI Proxy_XInputEnable(BOOL enable) {
    auto fn = ResolveName<decltype(&Proxy_XInputEnable)>("XInputEnable");
    if (fn) fn(enable);
}

DWORD WINAPI Proxy_XInputGetDSoundAudioDeviceGuids(DWORD dwUserIndex, GUID* pRender, GUID* pCapture) {
    auto fn = ResolveName<decltype(&Proxy_XInputGetDSoundAudioDeviceGuids)>("XInputGetDSoundAudioDeviceGuids");
    return fn ? fn(dwUserIndex, pRender, pCapture) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType, XINPUT_BATTERY_INFORMATION* pBat) {
    auto fn = ResolveName<decltype(&Proxy_XInputGetBatteryInformation)>("XInputGetBatteryInformation");
    return fn ? fn(dwUserIndex, devType, pBat) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetKeystroke(DWORD dwUserIndex, DWORD dwReserved, PXINPUT_KEYSTROKE pKey) {
    auto fn = ResolveName<decltype(&Proxy_XInputGetKeystroke)>("XInputGetKeystroke");
    return fn ? fn(dwUserIndex, dwReserved, pKey) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetStateEx(DWORD dwUserIndex, void* pState) {
    auto fn = ResolveOrd<decltype(&Proxy_XInputGetStateEx)>(100);
    if (!fn) fn = reinterpret_cast<decltype(&Proxy_XInputGetStateEx)>(ResolveName<DWORD(WINAPI*)(DWORD, XINPUT_STATE*)>("XInputGetState"));
    return fn ? fn(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputWaitForGuideButton(DWORD dwUserIndex, DWORD dwFlag, LPVOID pVoid) {
    auto fn = ResolveOrd<decltype(&Proxy_XInputWaitForGuideButton)>(101);
    return fn ? fn(dwUserIndex, dwFlag, pVoid) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputCancelGuideButtonWait(DWORD dwUserIndex) {
    auto fn = ResolveOrd<decltype(&Proxy_XInputCancelGuideButtonWait)>(102);
    return fn ? fn(dwUserIndex) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputPowerOffController(DWORD dwUserIndex) {
    auto fn = ResolveOrd<decltype(&Proxy_XInputPowerOffController)>(103);
    return fn ? fn(dwUserIndex) : ERROR_DEVICE_NOT_CONNECTED;
}

} // extern "C"
