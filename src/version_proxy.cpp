#include <windows.h>

static HMODULE g_realVersion = nullptr;

static void EnsureLoaded() {
    if (g_realVersion) return;
    char sysPath[MAX_PATH]{};
    GetSystemDirectoryA(sysPath, MAX_PATH);
    lstrcatA(sysPath, "\\version.dll");
    g_realVersion = LoadLibraryA(sysPath);
}

template <typename Fn>
static Fn Resolve(const char* name) {
    EnsureLoaded();
    return g_realVersion ? reinterpret_cast<Fn>(GetProcAddress(g_realVersion, name)) : nullptr;
}

extern "C" {

BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR a, DWORD b, DWORD c, LPVOID d) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoA)>("GetFileVersionInfoA");
    return fn ? fn(a, b, c, d) : FALSE;
}
int WINAPI Proxy_GetFileVersionInfoByHandle(int a, LPCWSTR b, int c, int d) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoByHandle)>("GetFileVersionInfoByHandle");
    return fn ? fn(a, b, c, d) : 0;
}
BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD a, LPCSTR b, DWORD c, DWORD d, LPVOID e) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoExA)>("GetFileVersionInfoExA");
    return fn ? fn(a, b, c, d, e) : FALSE;
}
BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD a, LPCWSTR b, DWORD c, DWORD d, LPVOID e) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoExW)>("GetFileVersionInfoExW");
    return fn ? fn(a, b, c, d, e) : FALSE;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR a, LPDWORD b) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoSizeA)>("GetFileVersionInfoSizeA");
    return fn ? fn(a, b) : 0;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD a, LPCSTR b, LPDWORD c) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoSizeExA)>("GetFileVersionInfoSizeExA");
    return fn ? fn(a, b, c) : 0;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD a, LPCWSTR b, LPDWORD c) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoSizeExW)>("GetFileVersionInfoSizeExW");
    return fn ? fn(a, b, c) : 0;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR a, LPDWORD b) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoSizeW)>("GetFileVersionInfoSizeW");
    return fn ? fn(a, b) : 0;
}
BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR a, DWORD b, DWORD c, LPVOID d) {
    auto fn = Resolve<decltype(&Proxy_GetFileVersionInfoW)>("GetFileVersionInfoW");
    return fn ? fn(a, b, c, d) : FALSE;
}
DWORD WINAPI Proxy_VerFindFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPSTR e, PUINT f, LPSTR g, PUINT h) {
    auto fn = Resolve<decltype(&Proxy_VerFindFileA)>("VerFindFileA");
    return fn ? fn(a, b, c, d, e, f, g, h) : 0;
}
DWORD WINAPI Proxy_VerFindFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPWSTR e, PUINT f, LPWSTR g, PUINT h) {
    auto fn = Resolve<decltype(&Proxy_VerFindFileW)>("VerFindFileW");
    return fn ? fn(a, b, c, d, e, f, g, h) : 0;
}
DWORD WINAPI Proxy_VerInstallFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPCSTR e, LPCSTR f, LPSTR g, PUINT h) {
    auto fn = Resolve<decltype(&Proxy_VerInstallFileA)>("VerInstallFileA");
    return fn ? fn(a, b, c, d, e, f, g, h) : 0;
}
DWORD WINAPI Proxy_VerInstallFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPCWSTR e, LPCWSTR f, LPWSTR g, PUINT h) {
    auto fn = Resolve<decltype(&Proxy_VerInstallFileW)>("VerInstallFileW");
    return fn ? fn(a, b, c, d, e, f, g, h) : 0;
}
DWORD WINAPI Proxy_VerLanguageNameA(DWORD a, LPSTR b, DWORD c) {
    auto fn = Resolve<decltype(&Proxy_VerLanguageNameA)>("VerLanguageNameA");
    return fn ? fn(a, b, c) : 0;
}
DWORD WINAPI Proxy_VerLanguageNameW(DWORD a, LPWSTR b, DWORD c) {
    auto fn = Resolve<decltype(&Proxy_VerLanguageNameW)>("VerLanguageNameW");
    return fn ? fn(a, b, c) : 0;
}
BOOL WINAPI Proxy_VerQueryValueA(LPCVOID a, LPCSTR b, LPVOID* c, PUINT d) {
    auto fn = Resolve<decltype(&Proxy_VerQueryValueA)>("VerQueryValueA");
    return fn ? fn(a, b, c, d) : FALSE;
}
BOOL WINAPI Proxy_VerQueryValueW(LPCVOID a, LPCWSTR b, LPVOID* c, PUINT d) {
    auto fn = Resolve<decltype(&Proxy_VerQueryValueW)>("VerQueryValueW");
    return fn ? fn(a, b, c, d) : FALSE;
}

} // extern "C"
