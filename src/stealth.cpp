#include "stealth.h"
#include <windows.h>
#include <winternl.h>
#include <intrin.h>
#include <cstring>

struct LdrEntry {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
};

struct PebLdrData {
    ULONG Length;
    BOOLEAN Initialized;
    PVOID SsHandle;
    LIST_ENTRY InLoadOrderModuleList;
    LIST_ENTRY InMemoryOrderModuleList;
    LIST_ENTRY InInitializationOrderModuleList;
};

static void Unlink(LIST_ENTRY* link) {
    link->Flink->Blink = link->Blink;
    link->Blink->Flink = link->Flink;
    link->Flink = link;
    link->Blink = link;
}

void HideModule(HMODULE module) {
    if (!module) return;

    auto* peb = reinterpret_cast<PEB*>(__readgsqword(0x60));
    if (peb && peb->Ldr) {
        auto* ldr = reinterpret_cast<PebLdrData*>(peb->Ldr);
        auto* head = &ldr->InLoadOrderModuleList;
        for (auto* cur = head->Flink; cur != head; cur = cur->Flink) {
            auto* entry = reinterpret_cast<LdrEntry*>(cur);
            if (entry->DllBase == module) {
                Unlink(&entry->InLoadOrderLinks);
                Unlink(&entry->InMemoryOrderLinks);
                Unlink(&entry->InInitializationOrderLinks);
                break;
            }
        }
    }

    auto* base = reinterpret_cast<BYTE*>(module);
    DWORD old = 0;
    if (VirtualProtect(base, 0x1000, PAGE_READWRITE, &old)) {
        std::memset(base, 0, 0x1000);
        VirtualProtect(base, 0x1000, old, &old);
    }
}
