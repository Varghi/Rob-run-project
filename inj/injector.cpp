#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#include "../common/rb_ipc.h"

namespace {

constexpr uint32_t kDefaultBuild = 27650318;
constexpr size_t kMaxPayloadBytes = 128ull * 1024 * 1024;
constexpr uint32_t kMaxImageBytes = 256u * 1024u * 1024u;
constexpr size_t kStubLoopOffset = 30;

void Log(const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(stdout, fmt, ap);
    va_end(ap);
    fwprintf(stdout, L"\n");
    fflush(stdout);
}

bool ReadWholeFile(const wchar_t* path, std::vector<uint8_t>& data) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        Log(L"open payload failed: %lu", GetLastError());
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 ||
        static_cast<uint64_t>(size.QuadPart) > kMaxPayloadBytes) {
        Log(L"invalid payload size");
        CloseHandle(h);
        return false;
    }

    data.resize(static_cast<size_t>(size.QuadPart));
    size_t off = 0;
    while (off < data.size()) {
        DWORD got = 0;
        DWORD want = static_cast<DWORD>(
            std::min<size_t>(0x100000, data.size() - off));
        if (!ReadFile(h, data.data() + off, want, &got, nullptr) || got == 0) {
            Log(L"read payload failed: %lu", GetLastError());
            CloseHandle(h);
            return false;
        }
        off += got;
    }

    CloseHandle(h);
    return true;
}

bool ReadRemoteBuf(HANDLE process, uintptr_t address, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address),
                             out, size, &got) != FALSE && got == size;
}

template <typename T>
bool ReadRemote(HANDLE process, uintptr_t address, T& out) {
    return ReadRemoteBuf(process, address, &out, sizeof(T));
}

bool ReadRemoteString(HANDLE process, uintptr_t address, std::string& out,
                      size_t maxLen = 512) {
    out.clear();
    for (size_t i = 0; i < maxLen; ++i) {
        char c = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address + i),
                               &c, 1, &got) || got != 1) {
            return false;
        }
        if (c == '\0') {
            return !out.empty();
        }
        out.push_back(c);
    }
    return false;
}

template <typename T>
bool ReadLocal(const std::vector<uint8_t>& image, uint32_t rva, T& out) {
    if (static_cast<uint64_t>(rva) + sizeof(T) > image.size()) {
        return false;
    }
    std::memcpy(&out, image.data() + rva, sizeof(T));
    return true;
}

template <typename T>
bool WriteLocal(std::vector<uint8_t>& image, uint32_t rva, const T& value) {
    if (static_cast<uint64_t>(rva) + sizeof(T) > image.size()) {
        return false;
    }
    std::memcpy(image.data() + rva, &value, sizeof(T));
    return true;
}

bool ReadLocalString(const std::vector<uint8_t>& image, uint32_t rva,
                     std::string& out, size_t maxLen = 512) {
    out.clear();
    if (rva >= image.size()) {
        return false;
    }
    for (size_t i = 0; i < maxLen; ++i) {
        if (static_cast<uint64_t>(rva) + i >= image.size()) {
            return false;
        }
        char c = static_cast<char>(image[rva + i]);
        if (c == '\0') {
            return !out.empty();
        }
        out.push_back(c);
    }
    return false;
}

uintptr_t FindRemoteModule(DWORD pid, const char* moduleName) {
    if (moduleName == nullptr || moduleName[0] == '\0') {
        return 0;
    }

    wchar_t wideName[260]{};
    const int wideLen = MultiByteToWideChar(
        CP_UTF8, 0, moduleName, -1, wideName,
        static_cast<int>(sizeof(wideName) / sizeof(wideName[0])));
    if (wideLen <= 0) {
        return 0;
    }

    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; ++attempt) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                        pid);
        if (snap != INVALID_HANDLE_VALUE) {
            break;
        }
        Sleep(5);
    }
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }

    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    BOOL ok = Module32FirstW(snap, &me);
    while (ok) {
        if (_wcsicmp(me.szModule, wideName) == 0) {
            uintptr_t base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
            CloseHandle(snap);
            return base;
        }
        ok = Module32NextW(snap, &me);
    }

    CloseHandle(snap);
    return 0;
}

bool EndsWithDll(const std::string& name) {
    return name.size() >= 4 &&
           _stricmp(name.c_str() + name.size() - 4, ".dll") == 0;
}

bool ResolveRemoteExportInternal(HANDLE process, DWORD pid,
                                 uintptr_t moduleBase, const char* name,
                                 uint16_t ordinal, uintptr_t* out, int depth);

bool ResolveRemoteExport(HANDLE process, DWORD pid, uintptr_t moduleBase,
                         const char* name, uint16_t ordinal, uintptr_t* out) {
    return ResolveRemoteExportInternal(process, pid, moduleBase, name, ordinal,
                                       out, 0);
}

bool ResolveRemoteExportInternal(HANDLE process, DWORD pid,
                                 uintptr_t moduleBase, const char* name,
                                 uint16_t ordinal, uintptr_t* out, int depth) {
    if (depth > 8 || moduleBase == 0 || out == nullptr) {
        return false;
    }

    IMAGE_DOS_HEADER dos{};
    if (!ReadRemote(process, moduleBase, dos) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0) {
        return false;
    }

    IMAGE_NT_HEADERS64 nt{};
    if (!ReadRemote(process, moduleBase + static_cast<uintptr_t>(dos.e_lfanew),
                    nt) ||
        nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }

    const IMAGE_DATA_DIRECTORY& dir =
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        return false;
    }

    IMAGE_EXPORT_DIRECTORY exp{};
    if (!ReadRemote(process, moduleBase + dir.VirtualAddress, exp)) {
        return false;
    }
    if (exp.NumberOfFunctions == 0 || exp.NumberOfNames == 0 ||
        exp.NumberOfFunctions > 100000 || exp.NumberOfNames > 100000) {
        return false;
    }

    std::vector<uint32_t> functions(exp.NumberOfFunctions);
    std::vector<uint32_t> names(exp.NumberOfNames);
    std::vector<uint16_t> nameOrds(exp.NumberOfNames);
    if (!ReadRemoteBuf(process, moduleBase + exp.AddressOfFunctions,
                       functions.data(),
                       functions.size() * sizeof(uint32_t)) ||
        !ReadRemoteBuf(process, moduleBase + exp.AddressOfNames,
                       names.data(), names.size() * sizeof(uint32_t)) ||
        !ReadRemoteBuf(process, moduleBase + exp.AddressOfNameOrdinals,
                       nameOrds.data(),
                       nameOrds.size() * sizeof(uint16_t))) {
        return false;
    }

    uint32_t funcRva = 0;
    if (ordinal != 0) {
        const uint32_t index =
            static_cast<uint32_t>(ordinal) - static_cast<uint32_t>(exp.Base);
        if (index >= exp.NumberOfFunctions) {
            return false;
        }
        funcRva = functions[index];
    } else {
        if (name == nullptr || *name == '\0') {
            return false;
        }
        bool found = false;
        for (uint32_t i = 0; i < exp.NumberOfNames; ++i) {
            std::string current;
            if (!ReadRemoteString(process, moduleBase + names[i], current)) {
                continue;
            }
            if (current == name) {
                const uint32_t index =
                    static_cast<uint32_t>(nameOrds[i]);
                if (index >= exp.NumberOfFunctions) {
                    return false;
                }
                funcRva = functions[index];
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }

    if (funcRva == 0) {
        return false;
    }

    const uint64_t dirStart = dir.VirtualAddress;
    const uint64_t dirEnd = dirStart + dir.Size;
    if (funcRva >= dirStart && funcRva < dirEnd) {
        std::string forwarder;
        if (!ReadRemoteString(process, moduleBase + funcRva, forwarder)) {
            return false;
        }
        const size_t dot = forwarder.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= forwarder.size()) {
            return false;
        }

        std::string dll = forwarder.substr(0, dot);
        const std::string symbol = forwarder.substr(dot + 1);
        if (!EndsWithDll(dll)) {
            dll += ".dll";
        }

        uintptr_t fwdModule = FindRemoteModule(pid, dll.c_str());
        if (fwdModule == 0 && dll.size() >= 11 &&
            _strnicmp(dll.c_str(), "api-ms-win-", 11) == 0) {
            fwdModule = FindRemoteModule(pid, "kernelbase.dll");
        }
        if (fwdModule == 0) {
            return false;
        }

        if (!symbol.empty() && symbol[0] == '#') {
            const long parsed = std::strtol(symbol.c_str() + 1, nullptr, 10);
            if (parsed <= 0 || parsed > 65535) {
                return false;
            }
            return ResolveRemoteExportInternal(
                process, pid, fwdModule, nullptr,
                static_cast<uint16_t>(parsed), out, depth + 1);
        }
        return ResolveRemoteExportInternal(process, pid, fwdModule,
                                           symbol.c_str(), 0, out, depth + 1);
    }

    *out = moduleBase + static_cast<uintptr_t>(funcRva);
    return true;
}

struct PeInfo {
    uint32_t imageSize = 0;
    uint32_t headersSize = 0;
    uint32_t entryRva = 0;
    uint64_t imageBase = 0;
    IMAGE_DATA_DIRECTORY reloc{};
    IMAGE_DATA_DIRECTORY import{};
    IMAGE_DATA_DIRECTORY tls{};
    std::vector<IMAGE_SECTION_HEADER> sections;
};

bool ParsePe(const std::vector<uint8_t>& file, PeInfo& pe) {
    if (file.size() < sizeof(IMAGE_DOS_HEADER)) {
        return false;
    }

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) {
        return false;
    }

    const uint64_t ntOff = static_cast<uint64_t>(dos->e_lfanew);
    if (ntOff + sizeof(IMAGE_NT_HEADERS64) > file.size()) {
        return false;
    }

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        file.data() + static_cast<size_t>(ntOff));
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }
    if (nt->FileHeader.NumberOfSections == 0 ||
        nt->FileHeader.NumberOfSections > 1024) {
        return false;
    }

    const IMAGE_OPTIONAL_HEADER64& opt = nt->OptionalHeader;
    if (opt.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_TLS ||
        opt.SizeOfImage == 0 || opt.SizeOfImage > kMaxImageBytes ||
        opt.SizeOfHeaders == 0 || opt.SizeOfHeaders > opt.SizeOfImage ||
        opt.AddressOfEntryPoint == 0 ||
        opt.AddressOfEntryPoint >= opt.SizeOfImage) {
        return false;
    }

    const uint64_t secOff = ntOff + 4 + sizeof(IMAGE_FILE_HEADER) +
                            nt->FileHeader.SizeOfOptionalHeader;
    const uint64_t secBytes = static_cast<uint64_t>(nt->FileHeader.NumberOfSections) *
                              sizeof(IMAGE_SECTION_HEADER);
    if (secOff + secBytes > file.size()) {
        return false;
    }

    pe.imageSize = opt.SizeOfImage;
    pe.headersSize = opt.SizeOfHeaders;
    pe.entryRva = opt.AddressOfEntryPoint;
    pe.imageBase = opt.ImageBase;
    pe.reloc = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    pe.import = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    pe.tls = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];

    const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(
        file.data() + static_cast<size_t>(secOff));
    pe.sections.assign(sections, sections + nt->FileHeader.NumberOfSections);
    return true;
}

bool ApplyRelocations(std::vector<uint8_t>& local, const PeInfo& pe,
                      uintptr_t remoteBase) {
    const uint64_t delta =
        static_cast<uint64_t>(static_cast<int64_t>(remoteBase) -
                              static_cast<int64_t>(pe.imageBase));
    if (delta == 0) {
        return true;
    }
    if (pe.reloc.Size == 0) {
        return false;
    }

    const uint64_t end = static_cast<uint64_t>(pe.reloc.VirtualAddress) +
                         pe.reloc.Size;
    if (end > local.size()) {
        return false;
    }

    uint64_t off = pe.reloc.VirtualAddress;
    while (off + sizeof(IMAGE_BASE_RELOCATION) <= end) {
        IMAGE_BASE_RELOCATION block{};
        std::memcpy(&block, local.data() + off, sizeof(block));
        if (block.SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION) ||
            off + block.SizeOfBlock > end) {
            return false;
        }

        const uint32_t count =
            (block.SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
        const auto* entries = reinterpret_cast<const uint16_t*>(
            local.data() + off + sizeof(IMAGE_BASE_RELOCATION));
        for (uint32_t i = 0; i < count; ++i) {
            const uint16_t entry = entries[i];
            const uint32_t type = entry >> 12;
            const uint32_t rva =
                block.VirtualAddress + static_cast<uint32_t>(entry & 0x0FFF);
            if (type == IMAGE_REL_BASED_ABSOLUTE) {
                continue;
            }
            if (type == IMAGE_REL_BASED_DIR64) {
                uint64_t value = 0;
                if (!ReadLocal(local, rva, value)) {
                    return false;
                }
                value += delta;
                if (!WriteLocal(local, rva, value)) {
                    return false;
                }
            } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                uint32_t value = 0;
                if (!ReadLocal(local, rva, value)) {
                    return false;
                }
                value += static_cast<uint32_t>(delta);
                if (!WriteLocal(local, rva, value)) {
                    return false;
                }
            } else {
                return false;
            }
        }
        off += block.SizeOfBlock;
    }
    return true;
}

bool ApplyImports(std::vector<uint8_t>& local, const PeInfo& pe,
                  HANDLE process, DWORD pid) {
    if (pe.import.Size == 0) {
        return true;
    }

    const uint64_t end = static_cast<uint64_t>(pe.import.VirtualAddress) +
                         pe.import.Size;
    if (end > local.size()) {
        return false;
    }

    uint64_t off = pe.import.VirtualAddress;
    while (off + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= end) {
        IMAGE_IMPORT_DESCRIPTOR desc{};
        std::memcpy(&desc, local.data() + off, sizeof(desc));
        if (desc.Name == 0 && desc.FirstThunk == 0) {
            break;
        }
        if (desc.Name == 0 || desc.FirstThunk == 0) {
            return false;
        }

        std::string dll;
        if (!ReadLocalString(local, desc.Name, dll, 256)) {
            return false;
        }

        const uintptr_t moduleBase = FindRemoteModule(pid, dll.c_str());
        if (moduleBase == 0) {
            Log(L"import module not loaded in target: %hs", dll.c_str());
            return false;
        }

        const uint32_t originalFirstThunk =
            desc.OriginalFirstThunk != 0 ? desc.OriginalFirstThunk
                                         : desc.FirstThunk;
        const uint32_t firstThunk = desc.FirstThunk;

        for (uint32_t i = 0; i < 65536; ++i) {
            uint64_t thunk = 0;
            const uint64_t thunkRva =
                static_cast<uint64_t>(originalFirstThunk) + i * 8ull;
            if (thunkRva + 8 > local.size()) {
                return false;
            }
            std::memcpy(&thunk, local.data() + thunkRva, 8);
            if (thunk == 0) {
                break;
            }

            uintptr_t resolved = 0;
            if ((thunk & IMAGE_ORDINAL_FLAG64) != 0) {
                const uint16_t ordinal = static_cast<uint16_t>(thunk & 0xFFFF);
                if (!ResolveRemoteExport(process, pid, moduleBase, nullptr,
                                         ordinal, &resolved)) {
                    Log(L"import resolve failed: %hs ordinal %u", dll.c_str(),
                        ordinal);
                    return false;
                }
            } else {
                const uint32_t nameRva =
                    static_cast<uint32_t>(thunk & 0x7FFFFFFF) + 2;
                std::string functionName;
                if (!ReadLocalString(local, nameRva, functionName, 512)) {
                    return false;
                }
                if (!ResolveRemoteExport(process, pid, moduleBase,
                                         functionName.c_str(), 0, &resolved)) {
                    Log(L"import resolve failed: %hs!%hs", dll.c_str(),
                        functionName.c_str());
                    return false;
                }
            }

            const uint64_t iatRva =
                static_cast<uint64_t>(firstThunk) + i * 8ull;
            if (iatRva + 8 > local.size()) {
                return false;
            }
            std::memcpy(local.data() + iatRva, &resolved, 8);
        }

        off += sizeof(IMAGE_IMPORT_DESCRIPTOR);
    }
    return true;
}

bool BuildImage(const std::vector<uint8_t>& file, const PeInfo& pe,
                HANDLE process, DWORD pid, uintptr_t remoteBase,
                std::vector<uint8_t>& local) {
    local.assign(pe.imageSize, 0);
    const size_t headerCopy =
        std::min<size_t>(pe.headersSize, file.size());
    std::memcpy(local.data(), file.data(), headerCopy);

    for (const IMAGE_SECTION_HEADER& section : pe.sections) {
        if (section.SizeOfRawData == 0) {
            continue;
        }
        const uint64_t rawEnd =
            static_cast<uint64_t>(section.PointerToRawData) +
            section.SizeOfRawData;
        const uint64_t virtualEnd =
            static_cast<uint64_t>(section.VirtualAddress) +
            section.SizeOfRawData;
        if (rawEnd > file.size() || virtualEnd > pe.imageSize) {
            return false;
        }
        std::memcpy(local.data() + section.VirtualAddress,
                    file.data() + section.PointerToRawData,
                    section.SizeOfRawData);
    }

    if (!ApplyRelocations(local, pe, remoteBase)) {
        Log(L"relocation failed");
        return false;
    }
    if (!ApplyImports(local, pe, process, pid)) {
        Log(L"import resolution failed");
        return false;
    }
    return true;
}

bool ProtectImage(HANDLE process, uintptr_t remoteBase, const PeInfo& pe) {
    DWORD oldProtect = 0;
    if (pe.headersSize != 0 &&
        !VirtualProtectEx(process,
                          reinterpret_cast<LPVOID>(remoteBase),
                          pe.headersSize, PAGE_READONLY, &oldProtect)) {
        return false;
    }

    for (const IMAGE_SECTION_HEADER& section : pe.sections) {
        const SIZE_T size = section.Misc.VirtualSize != 0
                                ? section.Misc.VirtualSize
                                : section.SizeOfRawData;
        if (size == 0) {
            continue;
        }
        if (static_cast<uint64_t>(section.VirtualAddress) + size >
            pe.imageSize) {
            return false;
        }

        DWORD protect = PAGE_NOACCESS;
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0) {
            protect = (section.Characteristics & IMAGE_SCN_MEM_WRITE) != 0
                          ? PAGE_EXECUTE_READWRITE
                          : PAGE_EXECUTE_READ;
        } else if ((section.Characteristics & IMAGE_SCN_MEM_WRITE) != 0) {
            protect = PAGE_READWRITE;
        } else if ((section.Characteristics & IMAGE_SCN_MEM_READ) != 0) {
            protect = PAGE_READONLY;
        }

        if (!VirtualProtectEx(
                process,
                reinterpret_cast<LPVOID>(remoteBase + section.VirtualAddress),
                size, protect, &oldProtect)) {
            return false;
        }
    }
    return true;
}

struct WindowSearch {
    DWORD pid;
    DWORD tid;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<WindowSearch*>(lParam);
    DWORD windowPid = 0;
    const DWORD tid = GetWindowThreadProcessId(hwnd, &windowPid);
    if (windowPid == search->pid && tid != 0 && IsWindowVisible(hwnd) &&
        GetWindow(hwnd, GW_OWNER) == nullptr) {
        search->tid = tid;
        return FALSE;
    }
    return TRUE;
}

DWORD FindTargetThread(DWORD pid) {
    WindowSearch search{pid, 0};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&search));
    if (search.tid != 0) {
        return search.tid;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }

    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    DWORD tid = 0;
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID == pid && te.th32ThreadID != 0) {
                tid = te.th32ThreadID;
                break;
            }
        } while (Thread32Next(snap, &te));
    }

    CloseHandle(snap);
    return tid;
}

struct EntryResult {
    bool started = false;
    bool ok = false;
    bool restoredAtLoop = false;
    uint32_t status = 0;
};

EntryResult ExecuteEntry(HANDLE process, HANDLE thread, DWORD pid,
                         uint32_t buildId, uintptr_t entry) {
    EntryResult result{};

    void* params = VirtualAllocEx(process, nullptr, sizeof(rb::PayloadParams),
                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    void* stub = VirtualAllocEx(process, nullptr, 0x1000,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    void* stack = VirtualAllocEx(process, nullptr, 0x8000,
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (params == nullptr || stub == nullptr || stack == nullptr) {
        Log(L"remote entry allocation failed: %lu", GetLastError());
        if (params != nullptr) VirtualFreeEx(process, params, 0, MEM_RELEASE);
        if (stub != nullptr) VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        if (stack != nullptr) VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    rb::PayloadParams initial{};
    initial.pid = pid;
    initial.build_id = buildId;
    initial.status = 0;
    SIZE_T written = 0;
    if (!WriteProcessMemory(process, params, &initial, sizeof(initial),
                            &written) ||
        written != sizeof(initial)) {
        Log(L"write payload params failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    uint8_t shellcode[35]{};
    size_t o = 0;
    const uint64_t paramsAddr = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(params));
    const uint64_t entryAddr = static_cast<uint64_t>(entry);
    shellcode[o++] = 0x48;
    shellcode[o++] = 0xB9;
    std::memcpy(shellcode + o, &paramsAddr, 8);
    o += 8;
    shellcode[o++] = 0x48;
    shellcode[o++] = 0xB8;
    std::memcpy(shellcode + o, &entryAddr, 8);
    o += 8;
    shellcode[o++] = 0x48;
    shellcode[o++] = 0x83;
    shellcode[o++] = 0xEC;
    shellcode[o++] = 0x20;
    shellcode[o++] = 0xFF;
    shellcode[o++] = 0xD0;
    shellcode[o++] = 0x48;
    shellcode[o++] = 0x83;
    shellcode[o++] = 0xC4;
    shellcode[o++] = 0x20;
    shellcode[o++] = 0xE9;
    const uint32_t rel = 0xFFFFFFFBu;
    std::memcpy(shellcode + o, &rel, 4);
    o += 4;
    if (o != sizeof(shellcode)) {
        Log(L"internal stub size mismatch");
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    if (!WriteProcessMemory(process, stub, shellcode, sizeof(shellcode),
                            &written) ||
        written != sizeof(shellcode)) {
        Log(L"write entry stub failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, stub, 0x1000, PAGE_EXECUTE_READ,
                          &oldProtect)) {
        Log(L"protect entry stub failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
        Log(L"SuspendThread failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    CONTEXT original{};
    original.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(thread, &original)) {
        Log(L"GetThreadContext failed: %lu", GetLastError());
        ResumeThread(thread);
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    CONTEXT hijacked = original;
    const uintptr_t stackTop =
        reinterpret_cast<uintptr_t>(stack) + 0x8000;
    hijacked.Rsp = (stackTop - 0x40) & ~static_cast<uintptr_t>(0xF);
    hijacked.Rip = reinterpret_cast<DWORD64>(stub);
    hijacked.Rcx = static_cast<DWORD64>(reinterpret_cast<uintptr_t>(params));

    if (!SetThreadContext(thread, &hijacked)) {
        Log(L"SetThreadContext failed: %lu", GetLastError());
        ResumeThread(thread);
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
        return result;
    }

    result.started = true;
    if (ResumeThread(thread) == static_cast<DWORD>(-1)) {
        Log(L"ResumeThread failed: %lu", GetLastError());
        return result;
    }

    const ULONGLONG start = GetTickCount64();
    const uintptr_t loopAddress =
        reinterpret_cast<uintptr_t>(stub) + kStubLoopOffset;
    uint32_t status = 0;
    bool caughtLoop = false;

    for (;;) {
        rb::PayloadParams current{};
        SIZE_T got = 0;
        if (ReadProcessMemory(process, params, &current, sizeof(current),
                              &got) &&
            got == sizeof(current)) {
            status = current.status;
        }

        const DWORD previousSuspend = SuspendThread(thread);
        if (previousSuspend == static_cast<DWORD>(-1)) {
            Log(L"SuspendThread during wait failed: %lu", GetLastError());
            break;
        }

        CONTEXT currentContext{};
        currentContext.ContextFlags = CONTEXT_FULL;
        const bool contextOk =
            GetThreadContext(thread, &currentContext) != FALSE;
        if (contextOk &&
            currentContext.Rip == static_cast<DWORD64>(loopAddress)) {
            result.restoredAtLoop =
                SetThreadContext(thread, &original) != FALSE;
            ResumeThread(thread);
            caughtLoop = true;
            break;
        }
        ResumeThread(thread);

        if (GetTickCount64() - start >= 15000) {
            break;
        }
        Sleep(5);
    }

    result.status = status;
    if (!caughtLoop) {
        Log(L"entry wait timed out before stub loop; restoring original context");
        if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
            SetThreadContext(thread, &original);
            ResumeThread(thread);
        }
        result.restoredAtLoop = false;
        return result;
    }

    result.ok = result.restoredAtLoop && status == 1;
    if (result.restoredAtLoop) {
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        VirtualFreeEx(process, stub, 0, MEM_RELEASE);
        VirtualFreeEx(process, stack, 0, MEM_RELEASE);
    } else {
        Log(L"could not restore original thread context at stub loop");
    }
    return result;
}

EntryResult ExecuteEntryRemote(HANDLE process, DWORD pid,
                               uint32_t buildId, uintptr_t entry) {
    EntryResult result{};

    void* params = VirtualAllocEx(process, nullptr, sizeof(rb::PayloadParams),
                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (params == nullptr) {
        Log(L"remote params allocation failed: %lu", GetLastError());
        return result;
    }

    rb::PayloadParams initial{};
    initial.pid = pid;
    initial.build_id = buildId;
    initial.status = 0;
    SIZE_T written = 0;
    if (!WriteProcessMemory(process, params, &initial, sizeof(initial),
                            &written) ||
        written != sizeof(initial)) {
        Log(L"write remote payload params failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        return result;
    }

    HANDLE thread = CreateRemoteThread(
        process, nullptr, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(entry), params, 0, nullptr);
    if (thread == nullptr) {
        Log(L"CreateRemoteThread failed: %lu", GetLastError());
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
        return result;
    }

    result.started = true;
    const DWORD wait = WaitForSingleObject(thread, 20000);
    if (wait == WAIT_OBJECT_0) {
        DWORD exit_code = 0;
        GetExitCodeThread(thread, &exit_code);
        rb::PayloadParams current{};
        SIZE_T got = 0;
        if (ReadProcessMemory(process, params, &current, sizeof(current),
                              &got) &&
            got == sizeof(current)) {
            result.status = current.status;
        }
        if (result.status == 0) {
            Log(L"payload thread exited early: exit=0x%08lX", exit_code);
        }
        VirtualFreeEx(process, params, 0, MEM_RELEASE);
    } else {
        Log(L"payload init wait failed: %lu", wait);
    }

    CloseHandle(thread);
    result.ok = result.status == 1;
    return result;
}

bool InjectManualMap(HANDLE process, DWORD pid,
                     const std::vector<uint8_t>& file, uint32_t buildId,
                     bool remoteThread) {
    PeInfo pe{};
    if (!ParsePe(file, pe)) {
        Log(L"invalid x64 payload PE");
        return false;
    }
    if (pe.tls.Size != 0) {
        Log(L"payload has a TLS directory; build it CRT/TLS-free (/NODEFAULTLIB /ENTRY:RBEntry)");
        return false;
    }

    DWORD tid = 0;
    HANDLE thread = nullptr;
    if (!remoteThread) {
        tid = FindTargetThread(pid);
        if (tid == 0) {
            Log(L"no target thread found for pid %lu", pid);
            return false;
        }

        thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                            FALSE, tid);
        if (thread == nullptr) {
            Log(L"OpenThread(%lu) failed: %lu", tid, GetLastError());
            return false;
        }
    }

    void* remote = VirtualAllocEx(
        process, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(pe.imageBase)),
        pe.imageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (remote == nullptr) {
        remote = VirtualAllocEx(process, nullptr, pe.imageSize,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (remote == nullptr) {
        Log(L"VirtualAllocEx image failed: %lu", GetLastError());
        CloseHandle(thread);
        return false;
    }

    const uintptr_t remoteBase = reinterpret_cast<uintptr_t>(remote);
    std::vector<uint8_t> local;
    if (!BuildImage(file, pe, process, pid, remoteBase, local)) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(thread);
        return false;
    }

    if (pe.headersSize != 0) {
        std::memset(local.data(), 0,
                    std::min<size_t>(pe.headersSize, local.size()));
    }

    SIZE_T written = 0;
    if (!WriteProcessMemory(process, remote, local.data(), local.size(),
                            &written) ||
        written != local.size()) {
        Log(L"WriteProcessMemory image failed: %lu", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(thread);
        return false;
    }

    if (!ProtectImage(process, remoteBase, pe)) {
        Log(L"image protection failed: %lu", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(thread);
        return false;
    }

    const uintptr_t entry = remoteBase + pe.entryRva;
    FlushInstructionCache(process, reinterpret_cast<LPCVOID>(entry), 1);
    Log(L"[*] mapped image base=0x%llX entry=0x%llX %ls=%lu",
        static_cast<unsigned long long>(remoteBase),
        static_cast<unsigned long long>(entry),
        remoteThread ? L"remote" : L"thread", tid);

    const EntryResult result = remoteThread
        ? ExecuteEntryRemote(process, pid, buildId, entry)
        : ExecuteEntry(process, thread, pid, buildId, entry);
    if (thread != nullptr) {
        CloseHandle(thread);
    }

    if (!result.started) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        Log(L"entry was not started");
        return false;
    }
    if (!result.ok) {
        Log(L"payload did not signal ready (status=0x%08X)", result.status);
        return false;
    }

    Log(L"[+] payload ready (status=%u)", result.status);
    return true;
}

std::wstring NormalizeName(const wchar_t* name) {
    std::wstring out;
    for (const wchar_t* p = name; *p != L'\0'; ++p) {
        if (iswalnum(*p)) {
            out.push_back(static_cast<wchar_t>(towlower(*p)));
        }
    }
    return out;
}

DWORD FindProcessByName(const wchar_t* want) {
    const std::wstring normalizedWant = NormalizeName(want);
    if (normalizedWant.empty()) {
        return 0;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0) {
                continue;
            }
            const std::wstring normalizedExe = NormalizeName(pe.szExeFile);
            if (normalizedExe.find(normalizedWant) != std::wstring::npos) {
                pid = pe.th32ProcessID;
                Log(L"[*] matched process %ls (pid=%lu)", pe.szExeFile, pid);
                break;
            }
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return pid;
}

bool IsAllDigits(const wchar_t* s) {
    if (s == nullptr || *s == L'\0') {
        return false;
    }
    for (const wchar_t* p = s; *p != L'\0'; ++p) {
        if (!iswdigit(*p)) {
            return false;
        }
    }
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const bool launchMode = argc >= 2 && wcscmp(argv[1], L"--launch") == 0;
    if ((!launchMode && argc < 3) || (launchMode && argc < 4)) {
        Log(L"usage: injector.exe <pid|process-name> <payload.dll> [build_id]");
        Log(L"       injector.exe --launch <game.exe> <payload.dll> [build_id]");
        return 2;
    }

    const int payloadArg = launchMode ? 3 : 2;
    const int buildArg = launchMode ? 4 : 3;
    uint32_t buildId = kDefaultBuild;
    if (argc > buildArg) {
        wchar_t* end = nullptr;
        const unsigned long parsed = wcstoul(argv[buildArg], &end, 10);
        if (end != nullptr && *end == L'\0' && parsed <= 0xFFFFFFFFUL) {
            buildId = static_cast<uint32_t>(parsed);
        }
    }

    std::vector<uint8_t> payload;
    if (!ReadWholeFile(argv[payloadArg], payload)) {
        return 1;
    }

    DWORD pid = 0;
    HANDLE process = nullptr;
    PROCESS_INFORMATION launched{};
    if (launchMode) {
        const std::wstring exe = argv[2];
        std::wstring cmd = L"\"" + exe + L"\"";
        std::wstring workDir = exe;
        const size_t slash = workDir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            workDir.resize(slash);
        } else {
            workDir.clear();
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                            0, nullptr,
                            workDir.empty() ? nullptr : workDir.c_str(), &si,
                            &launched)) {
            Log(L"CreateProcess failed: %lu", GetLastError());
            return 1;
        }
        pid = launched.dwProcessId;
        process = launched.hProcess;
        if (launched.hThread != nullptr) {
            CloseHandle(launched.hThread);
        }
        Log(L"[*] launched pid=%lu build=%u", pid, buildId);
    } else {
        if (IsAllDigits(argv[1])) {
            pid = static_cast<DWORD>(wcstoul(argv[1], nullptr, 10));
        } else {
            pid = FindProcessByName(argv[1]);
        }
        if (pid == 0) {
            Log(L"target process not found");
            return 2;
        }

        process = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE |
                                  PROCESS_VM_OPERATION |
                                  PROCESS_QUERY_INFORMATION,
                              FALSE, pid);
        if (process == nullptr) {
            process = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE |
                                      PROCESS_VM_OPERATION |
                                      PROCESS_QUERY_LIMITED_INFORMATION,
                                  FALSE, pid);
        }
        if (process == nullptr) {
            process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        }
        if (process == nullptr) {
            Log(L"OpenProcess(%lu) failed: %lu", pid, GetLastError());
            return 1;
        }
        Log(L"[*] target pid=%lu build=%u", pid, buildId);
    }

    const bool ok =
        InjectManualMap(process, pid, payload, buildId, launchMode);
    CloseHandle(process);
    Log(ok ? L"[+] manual map complete" : L"[-] manual map failed");
    return ok ? 0 : 1;
}
