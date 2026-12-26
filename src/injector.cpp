#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cwchar>
#include <vector>
#include <algorithm>

static bool ReadRemote(HANDLE process, uintptr_t address, void* buffer, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), buffer, size, &read) && read == size;
}

static bool WriteRemote(HANDLE process, uintptr_t address, const void* buffer, size_t size) {
    SIZE_T written = 0;
    return WriteProcessMemory(process, reinterpret_cast<LPVOID>(address), buffer, size, &written) && written == size;
}

static bool ReadRemoteString(HANDLE process, uintptr_t address, char* out, size_t max_len) {
    for (size_t i = 0; i < max_len; ++i) {
        char c = 0;
        if (!ReadRemote(process, address + i, &c, 1)) return false;
        out[i] = c;
        if (c == '\0') return true;
    }
    out[max_len - 1] = '\0';
    return true;
}

static uintptr_t FindRemoteModule(DWORD pid, const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    uintptr_t result = 0;
    if (Module32FirstW(snap, &entry)) {
        do {
            char module_name[MAX_PATH]{};
            WideCharToMultiByte(CP_UTF8, 0, entry.szModule, -1, module_name, sizeof(module_name), nullptr, nullptr);
            if (_stricmp(module_name, name) == 0) {
                result = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
                break;
            }
        } while (Module32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return result;
}

static uintptr_t ResolveRemoteExport(HANDLE process, uintptr_t module_base, const char* name, WORD ordinal, bool by_ordinal);

static uintptr_t LoadRemoteLibrary(HANDLE process, DWORD pid, const char* dll_name) {
    size_t len = std::strlen(dll_name) + 1;
    void* remote = VirtualAllocEx(process, nullptr, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) return 0;
    if (!WriteRemote(process, reinterpret_cast<uintptr_t>(remote), dll_name, len)) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return 0;
    }
    uintptr_t kernel32_base = FindRemoteModule(pid, "kernel32.dll");
    uintptr_t load_library_addr = kernel32_base
        ? ResolveRemoteExport(process, kernel32_base, "LoadLibraryA", 0, false)
        : 0;
    if (!load_library_addr) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return 0;
    }
    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(load_library_addr),
                                       remote, 0, nullptr);
    if (!thread) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return 0;
    }
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    return FindRemoteModule(pid, dll_name);
}

static uintptr_t ResolveRemoteExport(HANDLE process, uintptr_t module_base, const char* name, WORD ordinal, bool by_ordinal) {
    IMAGE_DOS_HEADER dos{};
    if (!ReadRemote(process, module_base, &dos, sizeof(dos))) return 0;
    if (dos.e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS64 nt{};
    if (!ReadRemote(process, module_base + dos.e_lfanew, &nt, sizeof(nt))) return 0;
    if (nt.Signature != IMAGE_NT_SIGNATURE) return 0;
    const auto& dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;
    IMAGE_EXPORT_DIRECTORY exp{};
    if (!ReadRemote(process, module_base + dir.VirtualAddress, &exp, sizeof(exp))) return 0;

    if (by_ordinal) {
        if (ordinal < exp.Base) return 0;
        DWORD index = ordinal - exp.Base;
        if (index >= exp.NumberOfFunctions) return 0;
        DWORD func_rva = 0;
        if (!ReadRemote(process, module_base + exp.AddressOfFunctions + index * sizeof(DWORD), &func_rva, sizeof(func_rva))) return 0;
        return func_rva ? module_base + func_rva : 0;
    }

    DWORD low = 0;
    DWORD high = exp.NumberOfNames;
    while (low < high) {
        DWORD mid = low + (high - low) / 2;
        DWORD name_rva = 0;
        if (!ReadRemote(process, module_base + exp.AddressOfNames + mid * sizeof(DWORD), &name_rva, sizeof(name_rva))) return 0;
        char buf[256]{};
        if (!ReadRemoteString(process, module_base + name_rva, buf, sizeof(buf))) return 0;
        int cmp = std::strcmp(name, buf);
        if (cmp == 0) {
            WORD ord_index = 0;
            if (!ReadRemote(process, module_base + exp.AddressOfNameOrdinals + mid * sizeof(WORD), &ord_index, sizeof(ord_index))) return 0;
            DWORD func_rva = 0;
            if (!ReadRemote(process, module_base + exp.AddressOfFunctions + ord_index * sizeof(DWORD), &func_rva, sizeof(func_rva))) return 0;
            return func_rva ? module_base + func_rva : 0;
        }
        if (cmp < 0) high = mid;
        else low = mid + 1;
    }
    return 0;
}

static void Append64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
}

struct RemoteLdrEntry {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
};

struct ProcessBasicInfo {
    NTSTATUS ExitStatus;
    PVOID PebBaseAddress;
    ULONG_PTR AffinityMask;
    LONG BasePriority;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR InheritedFromUniqueProcessId;
};

typedef NTSTATUS(NTAPI* NtQueryInformationProcessFn)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static uintptr_t GetRemotePeb(HANDLE process) {
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll) return 0;
    auto query = reinterpret_cast<NtQueryInformationProcessFn>(
        GetProcAddress(ntdll, "NtQueryInformationProcess"));
    if (!query) return 0;
    ProcessBasicInfo pbi{};
    ULONG ret = 0;
    if (query(process, 0, &pbi, sizeof(pbi), &ret) < 0) return 0;
    return reinterpret_cast<uintptr_t>(pbi.PebBaseAddress);
}

static bool InsertLoaderEntry(HANDLE process, uintptr_t remote_base, size_t image_size,
                              uintptr_t entry_point, const char* dll_path) {
    uintptr_t peb_addr = GetRemotePeb(process);
    if (!peb_addr) return false;
    uintptr_t ldr = 0;
    if (!ReadRemote(process, peb_addr + 0x18, &ldr, sizeof(ldr)) || !ldr) return false;

    LIST_ENTRY load_head{}, mem_head{}, init_head{};
    if (!ReadRemote(process, ldr + 0x10, &load_head, sizeof(load_head))) return false;
    if (!ReadRemote(process, ldr + 0x20, &mem_head, sizeof(mem_head))) return false;
    if (!ReadRemote(process, ldr + 0x30, &init_head, sizeof(init_head))) return false;

    wchar_t full_path[MAX_PATH]{};
    MultiByteToWideChar(CP_UTF8, 0, dll_path, -1, full_path, MAX_PATH);
    const wchar_t* base_name = std::wcsrchr(full_path, L'\\');
    base_name = base_name ? base_name + 1 : full_path;
    size_t full_bytes = (std::wcslen(full_path) + 1) * sizeof(wchar_t);
    size_t base_bytes = (std::wcslen(base_name) + 1) * sizeof(wchar_t);
    size_t total = sizeof(RemoteLdrEntry) + full_bytes + base_bytes;

    void* remote = VirtualAllocEx(process, nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) return false;
    uintptr_t entry_addr = reinterpret_cast<uintptr_t>(remote);
    uintptr_t full_addr = entry_addr + sizeof(RemoteLdrEntry);
    uintptr_t base_addr = full_addr + full_bytes;

    RemoteLdrEntry entry{};
    entry.DllBase = reinterpret_cast<PVOID>(remote_base);
    entry.EntryPoint = reinterpret_cast<PVOID>(entry_point);
    entry.SizeOfImage = static_cast<ULONG>(image_size);
    entry.FullDllName.Length = static_cast<USHORT>(std::wcslen(full_path) * sizeof(wchar_t));
    entry.FullDllName.MaximumLength = static_cast<USHORT>(full_bytes);
    entry.FullDllName.Buffer = reinterpret_cast<PWSTR>(full_addr);
    entry.BaseDllName.Length = static_cast<USHORT>(std::wcslen(base_name) * sizeof(wchar_t));
    entry.BaseDllName.MaximumLength = static_cast<USHORT>(base_bytes);
    entry.BaseDllName.Buffer = reinterpret_cast<PWSTR>(base_addr);

    entry.InLoadOrderLinks.Flink = reinterpret_cast<PLIST_ENTRY>(ldr + 0x10);
    entry.InLoadOrderLinks.Blink = load_head.Blink;
    entry.InMemoryOrderLinks.Flink = reinterpret_cast<PLIST_ENTRY>(ldr + 0x20);
    entry.InMemoryOrderLinks.Blink = mem_head.Blink;
    entry.InInitializationOrderLinks.Flink = reinterpret_cast<PLIST_ENTRY>(ldr + 0x30);
    entry.InInitializationOrderLinks.Blink = init_head.Blink;

    if (!WriteRemote(process, entry_addr, &entry, sizeof(entry)) ||
        !WriteRemote(process, full_addr, full_path, full_bytes) ||
        !WriteRemote(process, base_addr, base_name, base_bytes)) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }

    uintptr_t mem_entry = entry_addr + offsetof(RemoteLdrEntry, InMemoryOrderLinks);
    uintptr_t init_entry = entry_addr + offsetof(RemoteLdrEntry, InInitializationOrderLinks);
    uintptr_t load_tail = reinterpret_cast<uintptr_t>(load_head.Blink);
    uintptr_t mem_tail = reinterpret_cast<uintptr_t>(mem_head.Blink);
    uintptr_t init_tail = reinterpret_cast<uintptr_t>(init_head.Blink);

    bool ok = true;
    ok = ok && WriteRemote(process, load_tail + offsetof(LIST_ENTRY, Flink), &entry_addr, sizeof(entry_addr));
    ok = ok && WriteRemote(process, ldr + 0x10 + offsetof(LIST_ENTRY, Blink), &entry_addr, sizeof(entry_addr));
    ok = ok && WriteRemote(process, mem_tail + offsetof(LIST_ENTRY, Flink), &mem_entry, sizeof(mem_entry));
    ok = ok && WriteRemote(process, ldr + 0x20 + offsetof(LIST_ENTRY, Blink), &mem_entry, sizeof(mem_entry));
    ok = ok && WriteRemote(process, init_tail + offsetof(LIST_ENTRY, Flink), &init_entry, sizeof(init_entry));
    ok = ok && WriteRemote(process, ldr + 0x30 + offsetof(LIST_ENTRY, Blink), &init_entry, sizeof(init_entry));
    if (!ok) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    return true;
}

struct WindowSearch {
    DWORD pid;
    HWND hwnd;
    LONG best_area;
};

static BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lparam) {
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd)) return TRUE;
    RECT rect{};
    GetClientRect(hwnd, &rect);
    LONG area = (rect.right - rect.left) * (rect.bottom - rect.top);
    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 256);
    bool title_match = std::wcsstr(title, L"ROB RUN") != nullptr;
    if (title_match || area > search->best_area) {
        search->hwnd = hwnd;
        search->best_area = area;
        if (title_match) return FALSE;
    }
    return TRUE;
}

static bool HookInject(DWORD pid, const char* dll_path) {
    WindowSearch search{pid, nullptr, 0};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&search));
    if (!search.hwnd) {
        std::printf("no visible window for pid %lu\n", pid);
        return false;
    }
    DWORD thread_id = GetWindowThreadProcessId(search.hwnd, nullptr);
    HMODULE dll = LoadLibraryA(dll_path);
    if (!dll) {
        std::printf("LoadLibrary failed: %lu\n", GetLastError());
        return false;
    }
    auto proc = reinterpret_cast<HOOKPROC>(GetProcAddress(dll, "HookProc"));
    if (!proc) {
        std::printf("GetProcAddress HookProc failed: %lu\n", GetLastError());
        return false;
    }
    HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, proc, dll, thread_id);
    if (!hook) {
        std::printf("SetWindowsHookEx failed: %lu\n", GetLastError());
        return false;
    }
    std::printf("hook installed on thread %lu. Keep this window open while using the cheat.\n", thread_id);
    Sleep(1000);
    uintptr_t ga = FindRemoteModule(pid, "GameAssembly.dll");
    uintptr_t mod = FindRemoteModule(pid, "robrun_cheat.dll");
    std::printf("GameAssembly=0x%llX robrun_cheat=0x%llX\n",
                static_cast<unsigned long long>(ga), static_cast<unsigned long long>(mod));
    std::printf("press Enter to unhook and exit.\n");
    std::getchar();
    UnhookWindowsHookEx(hook);
    return true;
}

static bool WinEventInject(DWORD pid, const char* dll_path) {
    HMODULE dll = LoadLibraryA(dll_path);
    if (!dll) {
        std::printf("LoadLibrary failed: %lu\n", GetLastError());
        return false;
    }
    auto proc = reinterpret_cast<WINEVENTPROC>(GetProcAddress(dll, "WinEventProc"));
    if (!proc) {
        std::printf("GetProcAddress WinEventProc failed: %lu\n", GetLastError());
        return false;
    }
    HWINEVENTHOOK hook = SetWinEventHook(EVENT_MIN, EVENT_MAX, dll, proc, pid, 0, WINEVENT_INCONTEXT);
    if (!hook) {
        std::printf("SetWinEventHook failed: %lu\n", GetLastError());
        return false;
    }
    std::printf("winevent hook installed. Keep this window open while using the cheat.\n");
    Sleep(1000);
    std::printf("press Enter to unhook and exit.\n");
    std::getchar();
    UnhookWinEvent(hook);
    return true;
}

static bool LoadLibraryInject(HANDLE process, const char* dll) {
    size_t bytes = std::strlen(dll) + 1;
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        std::printf("VirtualAllocEx failed: %lu\n", GetLastError());
        return false;
    }
    if (!WriteRemote(process, reinterpret_cast<uintptr_t>(remote), dll, bytes)) {
        std::printf("WriteProcessMemory failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryA"));
    if (!load_library) {
        std::printf("GetProcAddress failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, load_library, remote, 0, nullptr);
    if (!thread) {
        std::printf("CreateRemoteThread failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    WaitForSingleObject(thread, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeThread(thread, &exit_code);
    std::printf("LoadLibraryA returned 0x%lX\n", exit_code);
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    return exit_code != 0;
}

static bool ManualMap(HANDLE process, DWORD pid, const char* dll_path) {
    HANDLE file = CreateFileA(dll_path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        std::printf("CreateFile failed: %lu\n", GetLastError());
        return false;
    }
    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(file, &file_size) || file_size.QuadPart <= 0 || file_size.QuadPart > 64 * 1024 * 1024) {
        std::printf("bad dll size\n");
        CloseHandle(file);
        return false;
    }
    std::vector<uint8_t> file_data(static_cast<size_t>(file_size.QuadPart));
    DWORD read = 0;
    if (!ReadFile(file, file_data.data(), static_cast<DWORD>(file_data.size()), &read, nullptr) || read != file_data.size()) {
        std::printf("ReadFile failed: %lu\n", GetLastError());
        CloseHandle(file);
        return false;
    }
    CloseHandle(file);

    if (file_data.size() < sizeof(IMAGE_DOS_HEADER)) {
        std::printf("file too small\n");
        return false;
    }
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(file_data.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > file_data.size()) {
        std::printf("bad dos header\n");
        return false;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(file_data.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        std::printf("not an x64 PE\n");
        return false;
    }
    const auto& opt = nt->OptionalHeader;
    size_t image_size = opt.SizeOfImage;
    if (image_size == 0 || image_size > 128 * 1024 * 1024) {
        std::printf("bad image size\n");
        return false;
    }

    uintptr_t remote_base = reinterpret_cast<uintptr_t>(
        VirtualAllocEx(process, reinterpret_cast<LPVOID>(opt.ImageBase), image_size,
                       MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!remote_base) {
        remote_base = reinterpret_cast<uintptr_t>(
            VirtualAllocEx(process, nullptr, image_size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    }
    if (!remote_base) {
        std::printf("VirtualAllocEx failed: %lu\n", GetLastError());
        return false;
    }

    std::vector<uint8_t> image(image_size, 0);
    size_t headers_size = std::min<size_t>(opt.SizeOfHeaders, file_data.size());
    std::memcpy(image.data(), file_data.data(), headers_size);

    auto* sections = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& sec = sections[i];
        if (sec.SizeOfRawData == 0) continue;
        size_t copy_size = std::min<size_t>(sec.SizeOfRawData, sec.Misc.VirtualSize);
        if (copy_size == 0) copy_size = sec.SizeOfRawData;
        if (sec.VirtualAddress + copy_size > image_size ||
            sec.PointerToRawData + copy_size > file_data.size()) {
            std::printf("section out of range\n");
            VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
            return false;
        }
        std::memcpy(image.data() + sec.VirtualAddress, file_data.data() + sec.PointerToRawData, copy_size);
    }

    uintptr_t delta = remote_base - opt.ImageBase;
    if (delta != 0) {
        const auto& reloc_dir = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        if (reloc_dir.VirtualAddress && reloc_dir.Size) {
            size_t offset = 0;
            while (offset + sizeof(IMAGE_BASE_RELOCATION) <= reloc_dir.Size) {
                auto* block = reinterpret_cast<IMAGE_BASE_RELOCATION*>(image.data() + reloc_dir.VirtualAddress + offset);
                if (block->SizeOfBlock == 0 || offset + block->SizeOfBlock > reloc_dir.Size) break;
                size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
                auto* entries = reinterpret_cast<WORD*>(reinterpret_cast<uint8_t*>(block) + sizeof(IMAGE_BASE_RELOCATION));
                for (size_t i = 0; i < count; ++i) {
                    WORD entry = entries[i];
                    WORD type = entry >> 12;
                    WORD rel_offset = entry & 0x0FFF;
                    if (type == IMAGE_REL_BASED_DIR64) {
                        size_t patch = block->VirtualAddress + rel_offset;
                        if (patch + sizeof(uint64_t) <= image_size) {
                            auto* value = reinterpret_cast<uint64_t*>(image.data() + patch);
                            *value += delta;
                        }
                    }
                }
                offset += block->SizeOfBlock;
            }
        }
    }

    const auto& import_dir = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (import_dir.VirtualAddress && import_dir.Size) {
        auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image.data() + import_dir.VirtualAddress);
        while (desc->Name != 0) {
            const char* dll_name = reinterpret_cast<const char*>(image.data() + desc->Name);
            uintptr_t module_base = FindRemoteModule(pid, dll_name);
            if (!module_base) module_base = LoadRemoteLibrary(process, pid, dll_name);
            if (!module_base) {
                std::printf("failed to load %s in target\n", dll_name);
                VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
                return false;
            }
            auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(
                image.data() + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
            auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(image.data() + desc->FirstThunk);
            while (thunk->u1.AddressOfData != 0) {
                uintptr_t resolved = 0;
                if (IMAGE_SNAP_BY_ORDINAL64(thunk->u1.Ordinal)) {
                    WORD ordinal = static_cast<WORD>(IMAGE_ORDINAL64(thunk->u1.Ordinal));
                    resolved = ResolveRemoteExport(process, module_base, nullptr, ordinal, true);
                } else {
                    auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image.data() + thunk->u1.AddressOfData);
                    resolved = ResolveRemoteExport(process, module_base, reinterpret_cast<const char*>(ibn->Name), 0, false);
                }
                if (!resolved) {
                    std::printf("failed to resolve import from %s\n", dll_name);
                    VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
                    return false;
                }
                iat->u1.Function = resolved;
                ++thunk;
                ++iat;
            }
            ++desc;
        }
    }

    if (!WriteRemote(process, remote_base, image.data(), image_size)) {
        std::printf("WriteProcessMemory image failed: %lu\n", GetLastError());
        VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
        return false;
    }

    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const auto& sec = sections[i];
        DWORD protect = PAGE_READONLY;
        if (sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) {
            protect = (sec.Characteristics & IMAGE_SCN_MEM_WRITE) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
        } else if (sec.Characteristics & IMAGE_SCN_MEM_WRITE) {
            protect = PAGE_READWRITE;
        }
        DWORD old = 0;
        size_t protect_size = sec.Misc.VirtualSize ? sec.Misc.VirtualSize : sec.SizeOfRawData;
        VirtualProtectEx(process, reinterpret_cast<LPVOID>(remote_base + sec.VirtualAddress), protect_size, protect, &old);
    }
    DWORD old = 0;
    VirtualProtectEx(process, reinterpret_cast<LPVOID>(remote_base), opt.SizeOfHeaders, PAGE_READONLY, &old);
    FlushInstructionCache(process, reinterpret_cast<LPCVOID>(remote_base), image_size);

    uintptr_t entry = remote_base + opt.AddressOfEntryPoint;
    if (!InsertLoaderEntry(process, remote_base, image_size, entry, dll_path)) {
        std::printf("InsertLoaderEntry failed: %lu\n", GetLastError());
        VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
        return false;
    }
    std::vector<uint8_t> shellcode;
    shellcode.push_back(0x48); shellcode.push_back(0xB9); Append64(shellcode, remote_base);
    shellcode.push_back(0x48); shellcode.push_back(0xC7); shellcode.push_back(0xC2);
    shellcode.push_back(0x01); shellcode.push_back(0x00); shellcode.push_back(0x00); shellcode.push_back(0x00);
    shellcode.push_back(0x4D); shellcode.push_back(0x31); shellcode.push_back(0xC0);
    shellcode.push_back(0x48); shellcode.push_back(0x83); shellcode.push_back(0xEC); shellcode.push_back(0x08);
    shellcode.push_back(0x48); shellcode.push_back(0xB8); Append64(shellcode, entry);
    shellcode.push_back(0xFF); shellcode.push_back(0xD0);
    shellcode.push_back(0x48); shellcode.push_back(0x83); shellcode.push_back(0xC4); shellcode.push_back(0x08);
    shellcode.push_back(0xC3);

    void* remote_sc = VirtualAllocEx(process, nullptr, shellcode.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!remote_sc) {
        std::printf("VirtualAllocEx shellcode failed: %lu\n", GetLastError());
        VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
        return false;
    }
    if (!WriteRemote(process, reinterpret_cast<uintptr_t>(remote_sc), shellcode.data(), shellcode.size())) {
        std::printf("WriteProcessMemory shellcode failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote_sc, 0, MEM_RELEASE);
        VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
        return false;
    }
    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_sc), nullptr, 0, nullptr);
    if (!thread) {
        std::printf("CreateRemoteThread entry failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remote_sc, 0, MEM_RELEASE);
        VirtualFreeEx(process, reinterpret_cast<LPVOID>(remote_base), 0, MEM_RELEASE);
        return false;
    }
    WaitForSingleObject(thread, 10000);
    DWORD exit_code = 0;
    GetExitCodeThread(thread, &exit_code);
    CloseHandle(thread);
    VirtualFreeEx(process, remote_sc, 0, MEM_RELEASE);
    std::printf("manual map entry returned %lu, base=0x%llX\n", exit_code,
                static_cast<unsigned long long>(remote_base));
    return true;
}

static void EnableDebugPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return;
    LUID luid{};
    if (LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    }
    CloseHandle(token);
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: injector.exe <pid> <dll-path> [--loadlib|--hook|--winevent]\n");
        return 1;
    }

    DWORD pid = static_cast<DWORD>(std::strtoul(argv[1], nullptr, 10));
    const char* dll = argv[2];
    bool loadlib = (argc >= 4 && std::strcmp(argv[3], "--loadlib") == 0);
    bool hook_mode = (argc >= 4 && std::strcmp(argv[3], "--hook") == 0);
    bool winevent_mode = (argc >= 4 && std::strcmp(argv[3], "--winevent") == 0);

    EnableDebugPrivilege();
    HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!process) {
        std::printf("OpenProcess failed: %lu\n", GetLastError());
        return 1;
    }

    bool ok = false;
    if (winevent_mode) {
        ok = WinEventInject(pid, dll);
    } else if (hook_mode) {
        ok = HookInject(pid, dll);
    } else if (loadlib) {
        ok = LoadLibraryInject(process, dll);
    } else {
        ok = ManualMap(process, pid, dll);
    }
    CloseHandle(process);
    return ok ? 0 : 1;
}
