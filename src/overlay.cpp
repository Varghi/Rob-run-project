#include "overlay.h"
#include "cheat.h"
#include "log.h"
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <MinHook.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static PresentFn g_original_present = nullptr;
static ResizeBuffersFn g_original_resize = nullptr;
static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static HWND g_window = nullptr;
static WNDPROC g_original_wndproc = nullptr;
static bool g_imgui_ready = false;

static LRESULT CALLBACK HookedWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (g_imgui_ready && g_menu_open) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam)) return 1;
    }
    return CallWindowProcW(g_original_wndproc, hwnd, message, wparam, lparam);
}

static HRESULT __stdcall HookPresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
    CheatHotkeys();

    if (!g_imgui_ready) {
        ID3D11Device* device = nullptr;
        if (SUCCEEDED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) && device) {
            g_device = device;
            g_device->GetImmediateContext(&g_context);

            DXGI_SWAP_CHAIN_DESC desc{};
            swap->GetDesc(&desc);
            g_window = desc.OutputWindow;

            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            ImGui::StyleColorsDark();

            ImGui_ImplWin32_Init(g_window);
            ImGui_ImplDX11_Init(g_device, g_context);

            g_original_wndproc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HookedWndProc)));
            g_imgui_ready = true;
            Log("overlay ready");
        }
    }

    const bool active = g_menu_open || g_config.esp || g_config.aimbot;
    if (g_imgui_ready && active) {
        CheatInstallGameHook();
        if (!g_rtv) {
            ID3D11Texture2D* backbuffer = nullptr;
            if (SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer))) && backbuffer) {
                g_device->CreateRenderTargetView(backbuffer, nullptr, &g_rtv);
                backbuffer->Release();
            }
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::GetIO().MouseDrawCursor = g_menu_open;
        ImGui::NewFrame();
        CheatDraw();
        ImGui::Render();

        if (g_rtv && g_context) {
            ID3D11RenderTargetView* old_rtv = nullptr;
            g_context->OMGetRenderTargets(1, &old_rtv, nullptr);
            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (old_rtv) {
                g_context->OMSetRenderTargets(1, &old_rtv, nullptr);
                old_rtv->Release();
            } else {
                g_context->OMSetRenderTargets(0, nullptr, nullptr);
            }
        }
    }

    if (!g_original_present) return S_OK;
    return g_original_present(swap, sync, flags);
}

static HRESULT __stdcall HookResizeBuffers(IDXGISwapChain* swap, UINT buffer_count, UINT width,
                                           UINT height, DXGI_FORMAT format, UINT flags) {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    if (!g_original_resize) return E_FAIL;
    return g_original_resize(swap, buffer_count, width, height, format, flags);
}

static bool InstallD3DHooks() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"robrun_cheat_dummy";
    RegisterClassExW(&wc);

    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                                  0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 1;
    desc.BufferDesc.Width = 1;
    desc.BufferDesc.Height = 1;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swap = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level{};

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &desc, &swap,
                                               &device, &level, &context);
    if (FAILED(hr) || !swap) {
        Log("D3D11CreateDeviceAndSwapChain failed: 0x%08X", static_cast<unsigned int>(hr));
        if (device) device->Release();
        if (context) context->Release();
        DestroyWindow(window);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    void** vtable = *reinterpret_cast<void***>(swap);
    MH_STATUS present_status = MH_CreateHook(vtable[8], reinterpret_cast<void*>(&HookPresent),
                                             reinterpret_cast<void**>(&g_original_present));
    MH_STATUS resize_status = MH_CreateHook(vtable[13], reinterpret_cast<void*>(&HookResizeBuffers),
                                            reinterpret_cast<void**>(&g_original_resize));
    MH_EnableHook(vtable[8]);
    MH_EnableHook(vtable[13]);
    Log("d3d hooks: present=%d resize=%d", static_cast<int>(present_status), static_cast<int>(resize_status));

    swap->Release();
    device->Release();
    context->Release();
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return true;
}

void InitOverlay() {
    InstallD3DHooks();
}
