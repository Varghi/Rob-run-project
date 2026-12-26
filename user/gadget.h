#pragma once

#include <cstdint>
#include <cstddef>

#include "kvc.h"
#include "pe.h"

namespace rb {

/* Scans executable PE sections of mod for a raw byte pattern. */
bool ScanExecutableForBytes(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                            const uint8_t* pattern, size_t pattern_len,
                            uint64_t& out_addr);

/* Finds an executable single-instruction self-loop (EB FE or E9 FB FF FF FF). */
bool FindLoopGadget(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                    uint64_t& out_addr);

}
