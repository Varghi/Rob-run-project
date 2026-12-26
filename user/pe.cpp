#include "pe.h"

#include <cstring>

namespace rb {
namespace {

/* x64 PEB / PEB_LDR_DATA / LDR_DATA_TABLE_ENTRY offsets. */
constexpr uint64_t kPebLdr = 0x18;
constexpr uint64_t kLdrInMemoryOrder = 0x20;
constexpr uint64_t kEntryLinks = 0x10;      /* InMemoryOrderLinks */
constexpr uint64_t kEntryDllBase = 0x30;
constexpr uint64_t kEntrySizeOfImage = 0x40;
constexpr uint64_t kEntryBaseDllName = 0x58;

constexpr uint32_t kMaxModules = 512;
constexpr size_t kMaxModuleChars = 259;
constexpr size_t kMaxExportName = 255;

struct UnicodeString64 {
    uint16_t length;
    uint16_t maximum_length;
    uint32_t pad;
    uint64_t buffer;
};

static_assert(sizeof(UnicodeString64) == 16, "UNICODE_STRING64 layout");

bool equal_wide_nocase(const wchar_t* a, const wchar_t* b)
{
    while (*a != 0 && *b != 0) {
        wchar_t ca = *a++;
        wchar_t cb = *b++;
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return *a == 0 && *b == 0;
}

} /* namespace */

bool ReadCString(Kvc& kvc, uint32_t pid, uint64_t addr, char* out, size_t cap)
{
    if (out == nullptr || cap == 0 || addr == 0) return false;

    for (size_t i = 0; i < cap; ++i) {
        char c = 0;
        if (!kvc.Read(pid, addr + static_cast<uint64_t>(i), &c, 1)) {
            return false;
        }
        out[i] = c;
        if (c == 0) return true;
    }
    return false;
}

bool FindModule(Kvc& kvc, uint32_t pid, const wchar_t* dll_name, ModuleInfo& out)
{
    out = {};

    if (dll_name == nullptr || dll_name[0] == 0) return false;

    uint64_t peb = 0;
    if (!kvc.Peb(pid, &peb)) return false;

    uint64_t ldr = 0;
    if (!kvc.Read(pid, peb + kPebLdr, &ldr, sizeof(ldr)) || ldr == 0) {
        return false;
    }

    uint64_t head = ldr + kLdrInMemoryOrder;
    uint64_t link = 0;
    if (!kvc.Read(pid, head, &link, sizeof(link)) || link == 0) {
        return false;
    }

    for (uint32_t i = 0; i < kMaxModules && link != head; ++i) {
        uint64_t entry = link - kEntryLinks;

        uint64_t base = 0;
        uint32_t size = 0;
        UnicodeString64 name{};

        if (!kvc.Read(pid, entry + kEntryDllBase, &base, sizeof(base))) break;
        if (!kvc.Read(pid, entry + kEntrySizeOfImage, &size, sizeof(size))) break;
        if (!kvc.Read(pid, entry + kEntryBaseDllName, &name, sizeof(name))) break;

        if (base != 0 && name.buffer != 0 && name.length >= 2 &&
            name.length <= kMaxModuleChars * sizeof(wchar_t)) {
            wchar_t wbuf[kMaxModuleChars + 1];
            size_t chars = static_cast<size_t>(name.length / 2);
            if (chars > kMaxModuleChars) chars = kMaxModuleChars;

            if (kvc.Read(pid, name.buffer, wbuf, chars * sizeof(wchar_t))) {
                wbuf[chars] = 0;
                if (equal_wide_nocase(wbuf, dll_name)) {
                    out.base = base;
                    out.size = size;
                    return true;
                }
            }
        }

        uint64_t next = 0;
        if (!kvc.Read(pid, link, &next, sizeof(next)) || next == 0) break;
        link = next;
    }

    return false;
}

bool FindExport(Kvc& kvc, uint32_t pid, uint64_t module_base,
                const char* name, uint64_t& out_addr)
{
    out_addr = 0;

    if (module_base == 0 || name == nullptr || name[0] == 0) return false;

    uint32_t e_lfanew = 0;
    if (!kvc.Read(pid, module_base + 0x3C, &e_lfanew, sizeof(e_lfanew))) {
        return false;
    }
    if (e_lfanew < 0x40 || e_lfanew > 0x100000) return false;

    uint64_t nt = module_base + e_lfanew;
    uint32_t signature = 0;
    if (!kvc.Read(pid, nt, &signature, sizeof(signature)) ||
        signature != 0x00004550u) {
        return false;
    }

    /* OptionalHeader starts at nt + 0x18 for both PE32 and PE32+. */
    uint16_t magic = 0;
    if (!kvc.Read(pid, nt + 0x18, &magic, sizeof(magic)) || magic != 0x020Bu) {
        return false;
    }

    uint32_t num_dirs = 0;
    if (!kvc.Read(pid, nt + 0x18 + 0x6C, &num_dirs, sizeof(num_dirs)) ||
        num_dirs < 1) {
        return false;
    }

    uint32_t exp_rva = 0;
    uint32_t exp_size = 0;
    if (!kvc.Read(pid, nt + 0x18 + 0x70, &exp_rva, sizeof(exp_rva))) return false;
    if (!kvc.Read(pid, nt + 0x18 + 0x74, &exp_size, sizeof(exp_size))) return false;
    if (exp_rva == 0 || exp_size < 40) return false;

    uint64_t exp = module_base + static_cast<uint64_t>(exp_rva);

    uint32_t num_funcs = 0;
    uint32_t num_names = 0;
    uint32_t funcs_rva = 0;
    uint32_t names_rva = 0;
    uint32_t ords_rva = 0;

    if (!kvc.Read(pid, exp + 0x14, &num_funcs, sizeof(num_funcs))) return false;
    if (!kvc.Read(pid, exp + 0x18, &num_names, sizeof(num_names))) return false;
    if (!kvc.Read(pid, exp + 0x1C, &funcs_rva, sizeof(funcs_rva))) return false;
    if (!kvc.Read(pid, exp + 0x20, &names_rva, sizeof(names_rva))) return false;
    if (!kvc.Read(pid, exp + 0x24, &ords_rva, sizeof(ords_rva))) return false;

    if (num_funcs == 0 || num_names == 0 ||
        num_funcs > 65536 || num_names > 65536 ||
        funcs_rva == 0 || names_rva == 0 || ords_rva == 0) {
        return false;
    }

    char probe[kMaxExportName + 1];
    uint32_t lo = 0;
    uint32_t hi = num_names;

    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;

        uint32_t name_rva = 0;
        if (!kvc.Read(pid, module_base + names_rva +
                           static_cast<uint64_t>(mid) * 4,
                      &name_rva, sizeof(name_rva)) || name_rva == 0) {
            return false;
        }

        if (!ReadCString(kvc, pid, module_base + name_rva,
                         probe, sizeof(probe))) {
            return false;
        }

        int cmp = std::strcmp(probe, name);
        if (cmp == 0) {
            uint16_t ordinal = 0;
            if (!kvc.Read(pid, module_base + ords_rva +
                               static_cast<uint64_t>(mid) * 2,
                          &ordinal, sizeof(ordinal))) {
                return false;
            }
            if (ordinal >= num_funcs) return false;

            uint32_t func_rva = 0;
            if (!kvc.Read(pid, module_base + funcs_rva +
                               static_cast<uint64_t>(ordinal) * 4,
                          &func_rva, sizeof(func_rva)) || func_rva == 0) {
                return false;
            }

            out_addr = module_base + static_cast<uint64_t>(func_rva);
            return true;
        }

        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }

    return false;
}

bool FindExport(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                const char* name, uint64_t& out_addr)
{
    return FindExport(kvc, pid, mod.base, name, out_addr);
}

} /* namespace rb */
