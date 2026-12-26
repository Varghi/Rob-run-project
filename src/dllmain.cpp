#include <windows.h>
#include <cwchar>
#include <MinHook.h>
#include "overlay.h"
#include "cheat.h"
#include "stealth.h"
#include "log.h"

static DWORD WINAPI InitThread(LPVOID param) {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    LogInit();
    Log("init thread exe=%ls", exe);
    if (!GetModuleHandleW(L"GameAssembly.dll") && !std::wcsstr(exe, L"ROB RUN")) return 0;
    HideModule(reinterpret_cast<HMODULE>(param));
    Log("module hidden");
    Sleep(200);
    MH_STATUS mh = MH_Initialize();
    Log("MH_Initialize=%d", static_cast<int>(mh));
    InitOverlay();
    CheatInit();
    return 0;
}

extern "C" __declspec(dllexport) LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

extern "C" __declspec(dllexport) void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, InitThread, module, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
