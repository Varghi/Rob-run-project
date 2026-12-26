#pragma once

#include <cstdint>
#include <cstddef>

#include "kvc.h"

namespace rb {

struct ModuleInfo {
    uint64_t base = 0;
    uint32_t size = 0;
};

bool FindModule(Kvc& kvc, uint32_t pid, const wchar_t* dll_name, ModuleInfo& out);

bool FindExport(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                const char* name, uint64_t& out_addr);
bool FindExport(Kvc& kvc, uint32_t pid, uint64_t module_base,
                const char* name, uint64_t& out_addr);

bool ReadCString(Kvc& kvc, uint32_t pid, uint64_t addr,
                 char* out, size_t cap);

}
