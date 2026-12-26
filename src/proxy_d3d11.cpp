#include <windows.h>
#include <cwchar>
#include <strsafe.h>

static HMODULE g_real_d3d11 = nullptr;

static void LoadRealD3D11() {
    if (!g_real_d3d11) {
        g_real_d3d11 = LoadLibraryW(L"C:\\Windows\\System32\\d3d11.dll");
    }
}

using CreateDeviceFn = HRESULT(WINAPI*)(
    void*, unsigned, void*, unsigned, const void*, unsigned, unsigned, void**, void*, void**);
using CreateDeviceAndSwapChainFn = HRESULT(WINAPI*)(
    void*, unsigned, void*, unsigned, const void*, unsigned, unsigned,
    const void*, void**, void**, void*, void**);
using On12CreateDeviceFn = HRESULT(WINAPI*)(
    void*, unsigned, const void*, unsigned, void* const*, unsigned, unsigned,
    void**, void**, void*);

extern "C" __declspec(dllexport) HRESULT WINAPI D3D11CreateDevice(
    void* adapter, unsigned driver_type, void* software, unsigned flags,
    const void* feature_levels, unsigned feature_level_count, unsigned sdk_version,
    void** device, void* feature_level, void** context) {
    LoadRealD3D11();
    auto fn = reinterpret_cast<CreateDeviceFn>(GetProcAddress(g_real_d3d11, "D3D11CreateDevice"));
    if (!fn) return E_FAIL;
    return fn(adapter, driver_type, software, flags, feature_levels, feature_level_count,
              sdk_version, device, feature_level, context);
}

extern "C" __declspec(dllexport) HRESULT WINAPI D3D11CreateDeviceAndSwapChain(
    void* adapter, unsigned driver_type, void* software, unsigned flags,
    const void* feature_levels, unsigned feature_level_count, unsigned sdk_version,
    const void* swap_chain_desc, void** swap_chain, void** device,
    void* feature_level, void** context) {
    LoadRealD3D11();
    auto fn = reinterpret_cast<CreateDeviceAndSwapChainFn>(
        GetProcAddress(g_real_d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!fn) return E_FAIL;
    return fn(adapter, driver_type, software, flags, feature_levels, feature_level_count,
              sdk_version, swap_chain_desc, swap_chain, device, feature_level, context);
}

extern "C" __declspec(dllexport) HRESULT WINAPI D3D11On12CreateDevice(
    void* device, unsigned flags, const void* feature_levels, unsigned feature_level_count,
    void* const* command_queues, unsigned queue_count, unsigned node_mask,
    void** d3d11_device, void** context, void* chosen_feature_level) {
    LoadRealD3D11();
    auto fn = reinterpret_cast<On12CreateDeviceFn>(
        GetProcAddress(g_real_d3d11, "D3D11On12CreateDevice"));
    if (!fn) return E_FAIL;
    return fn(device, flags, feature_levels, feature_level_count, command_queues,
              queue_count, node_mask, d3d11_device, context, chosen_feature_level);
}

static void LoadCheatFromGameDir() {
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    if (!std::wcsstr(exe, L"ROB RUN")) return;
    wchar_t* slash = std::wcsrchr(exe, L'\\');
    if (!slash) return;
    slash[1] = L'\0';
    StringCchCatW(exe, ARRAYSIZE(exe), L"robrun_cheat.dll");
    LoadLibraryW(exe);
}

static DWORD WINAPI LoadThread(LPVOID) {
    LoadCheatFromGameDir();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, LoadThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
