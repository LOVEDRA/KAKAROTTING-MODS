#include "dx11_hook.h"
#include "menu_ui.h"
#include "presets.h"
#include "ue4_bridge.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <xinput.h>
#include <chrono>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

using PresentFn       = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static PresentFn       g_origPresent = nullptr;
static ResizeBuffersFn g_origResize  = nullptr;

static ID3D11Device*           g_device  = nullptr;
static ID3D11DeviceContext*    g_context = nullptr;
static ID3D11RenderTargetView* g_rtv     = nullptr;
static HWND                    g_hwnd    = nullptr;
static WNDPROC                 g_origWnd = nullptr;
static bool                    g_imguiReady = false;
static bool                    g_prevCtrlCombo = false;
static auto                    g_startTime = std::chrono::steady_clock::now();
static auto                    g_lastFrame = std::chrono::steady_clock::now();

static void CreateRenderTarget(IDXGISwapChain* sc) {
    ID3D11Texture2D* backBuf = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&backBuf))) && backBuf) {
        g_device->CreateRenderTargetView(backBuf, nullptr, &g_rtv);
        backBuf->Release();
    }
}

static void CleanupRenderTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

static LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN && wParam == VK_INSERT) {
        g_modState.menuOpen = !g_modState.menuOpen;
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_F2) {
        g_modState.slowMoEnabled = !g_modState.slowMoEnabled;
        return 0;
    }
    if (g_modState.menuOpen && g_imguiReady) {
        if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return 1;
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return 1;
    }
    return CallWindowProcA(g_origWnd, hWnd, msg, wParam, lParam);
}

static void PollControllerToggle() {
    XINPUT_STATE xs{};
    if (XInputGetState(0, &xs) == ERROR_SUCCESS) {
        WORD b = xs.Gamepad.wButtons;
        bool combo = ((b & XINPUT_GAMEPAD_LEFT_SHOULDER) &&
                      (b & XINPUT_GAMEPAD_RIGHT_SHOULDER) &&
                      (b & XINPUT_GAMEPAD_BACK));
        if (combo && !g_prevCtrlCombo) {
            g_modState.menuOpen = !g_modState.menuOpen;
        }
        g_prevCtrlCombo = combo;
    }
}

static HRESULT WINAPI HookedPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!g_imguiReady) {
        if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&g_device)))) {
            g_device->GetImmediateContext(&g_context);
            DXGI_SWAP_CHAIN_DESC desc{};
            sc->GetDesc(&desc);
            g_hwnd = desc.OutputWindow;
            CreateRenderTarget(sc);
            g_origWnd = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(HookedWndProc)));

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.IniFilename = nullptr;

            MenuUI::ApplyTheme();
            ImGui_ImplWin32_Init(g_hwnd);
            ImGui_ImplDX11_Init(g_device, g_context);
            g_imguiReady = true;
        }
    }

    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - g_lastFrame).count();
    float total = std::chrono::duration<float>(now - g_startTime).count();
    g_lastFrame = now;

    PollControllerToggle();
    UE4Bridge::TickRuntime(dt, total);

    if (g_imguiReady && g_rtv) {
        ImGui::GetIO().MouseDrawCursor = g_modState.menuOpen;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        MenuUI::Render(total);

        ImGui::Render();
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

    return g_origPresent(sc, sync, flags);
}

static HRESULT WINAPI HookedResizeBuffers(IDXGISwapChain* sc, UINT cnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    CleanupRenderTarget();
    HRESULT hr = g_origResize(sc, cnt, w, h, fmt, flags);
    if (SUCCEEDED(hr) && g_device) {
        CreateRenderTarget(sc);
    }
    return hr;
}

namespace DX11Hook {

bool Install() {
    WNDCLASSEXA wc{ sizeof(wc), CS_CLASSDC, DefWindowProcA, 0, 0, GetModuleHandleA(nullptr), nullptr, nullptr, nullptr, nullptr, "KakarotDummyDX11", nullptr };
    RegisterClassExA(&wc);
    HWND dummyWnd = CreateWindowA(wc.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount       = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow      = dummyWnd;
    sd.SampleDesc.Count  = 1;
    sd.Windowed          = TRUE;
    sd.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* tmpSc  = nullptr;
    ID3D11Device*   tmpDev = nullptr;
    ID3D11DeviceContext* tmpCtx = nullptr;
    D3D_FEATURE_LEVEL fl{};

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &sd, &tmpSc, &tmpDev, &fl, &tmpCtx);

    if (FAILED(hr) || !tmpSc) {
        DestroyWindow(dummyWnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    void** vtable = *reinterpret_cast<void***>(tmpSc);
    void* pPresent = vtable[8];
    void* pResize  = vtable[13];

    tmpSc->Release();
    tmpCtx->Release();
    tmpDev->Release();
    DestroyWindow(dummyWnd);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);

    if (MH_Initialize() != MH_OK) return false;
    if (MH_CreateHook(pPresent, &HookedPresent, reinterpret_cast<void**>(&g_origPresent)) != MH_OK) return false;
    if (MH_CreateHook(pResize,  &HookedResizeBuffers, reinterpret_cast<void**>(&g_origResize)) != MH_OK) return false;
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) return false;
    return true;
}

void Shutdown() {
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    if (g_hwnd && g_origWnd) {
        SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origWnd));
    }
    CleanupRenderTarget();
}

} // namespace DX11Hook
