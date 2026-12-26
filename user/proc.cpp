#include "proc.h"

#include <windows.h>
#include <tlhelp32.h>

namespace rb {
namespace {

bool contains_nocase(const wchar_t* hay, const wchar_t* needle)
{
    if (hay == nullptr || needle == nullptr || needle[0] == 0) return false;

    for (const wchar_t* p = hay; *p != 0; ++p) {
        const wchar_t* a = p;
        const wchar_t* b = needle;
        while (*a != 0 && *b != 0) {
            wchar_t ca = *a;
            wchar_t cb = *b;
            if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca + 32);
            if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb + 32);
            if (ca != cb) break;
            ++a;
            ++b;
        }
        if (*b == 0) return true;
    }
    return false;
}

bool image_matches(DWORD pid, const wchar_t* needle)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) return false;

    wchar_t path[1024];
    DWORD len = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    bool match = false;

    if (QueryFullProcessImageNameW(h, 0, path, &len) &&
        len < static_cast<DWORD>(sizeof(path) / sizeof(path[0]))) {
        path[len] = 0;
        match = contains_nocase(path, needle);
    }

    CloseHandle(h);
    return match;
}

} /* namespace */

uint32_t FindProcessId(const wchar_t* needle)
{
    if (needle == nullptr || needle[0] == 0) return 0;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);

    uint32_t found = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0) continue;

            bool match = image_matches(pe.th32ProcessID, needle);
            if (!match) match = contains_nocase(pe.szExeFile, needle);

            if (match) {
                found = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return found;
}

uint32_t FindMainThreadId(uint32_t pid)
{
    if (pid == 0) return 0;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    THREADENTRY32 te{};
    te.dwSize = sizeof(te);

    uint32_t best = 0;
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            if (te.th32ThreadID == 0) continue;
            if (best == 0 || te.th32ThreadID < best) best = te.th32ThreadID;
        } while (Thread32Next(snap, &te));
    }

    CloseHandle(snap);
    return best;
}

} /* namespace rb */
