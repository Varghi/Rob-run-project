#include "gadget.h"

#include <cstring>
#include <vector>

namespace rb {
namespace {

constexpr uint32_t kMaxSections = 96;
constexpr size_t kScanChunk = 0x10000;
constexpr uint32_t kScnMemExecute = 0x20000000u;
constexpr uint32_t kMaxSectionSpan = 0x1000000u;

uint32_t rd32(const uint8_t* p)
{
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

} /* namespace */

bool ScanExecutableForBytes(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                            const uint8_t* pattern, size_t pattern_len,
                            uint64_t& out_addr)
{
    out_addr = 0;

    if (mod.base == 0 || mod.size < 0x1000 ||
        pattern == nullptr || pattern_len == 0 || pattern_len > 0x1000) {
        return false;
    }

    uint32_t e_lfanew = 0;
    if (!kvc.Read(pid, mod.base + 0x3C, &e_lfanew, sizeof(e_lfanew))) {
        return false;
    }
    if (e_lfanew < 0x40 || e_lfanew > mod.size - 0x18) return false;

    uint64_t nt = mod.base + e_lfanew;
    uint32_t signature = 0;
    if (!kvc.Read(pid, nt, &signature, sizeof(signature)) ||
        signature != 0x00004550u) {
        return false;
    }

    uint16_t num_sections = 0;
    uint16_t opt_size = 0;
    if (!kvc.Read(pid, nt + 0x06, &num_sections, sizeof(num_sections))) return false;
    if (!kvc.Read(pid, nt + 0x14, &opt_size, sizeof(opt_size))) return false;
    if (num_sections == 0 || num_sections > kMaxSections) return false;

    uint64_t section_table = nt + 0x18 + static_cast<uint64_t>(opt_size);

    for (uint32_t i = 0; i < num_sections; ++i) {
        uint8_t sh[40];
        if (!kvc.Read(pid, section_table + static_cast<uint64_t>(i) * 40,
                      sh, sizeof(sh))) {
            return false;
        }

        uint32_t vsize = rd32(sh + 8);
        uint32_t va = rd32(sh + 12);
        uint32_t raw_size = rd32(sh + 16);
        uint32_t chars = rd32(sh + 36);

        if ((chars & kScnMemExecute) == 0) continue;

        uint32_t span = vsize != 0 ? vsize : raw_size;
        if (span == 0 || va >= mod.size) continue;
        if (span > mod.size - va) span = mod.size - va;
        if (span > kMaxSectionSpan) span = kMaxSectionSpan;
        if (span < pattern_len) continue;

        uint64_t sec_start = mod.base + static_cast<uint64_t>(va);
        size_t off = 0;
        std::vector<uint8_t> buf;

        while (off + pattern_len <= span) {
            size_t want = static_cast<size_t>(span - off);
            if (want > kScanChunk) want = kScanChunk;

            buf.resize(want);
            if (!kvc.Read(pid, sec_start + static_cast<uint64_t>(off),
                          buf.data(), want)) {
                break;
            }

            for (size_t j = 0; j + pattern_len <= want; ++j) {
                if (std::memcmp(buf.data() + j, pattern, pattern_len) == 0) {
                    out_addr = sec_start + static_cast<uint64_t>(off) +
                               static_cast<uint64_t>(j);
                    return true;
                }
            }

            if (off + want >= span) break;
            off += want - (pattern_len - 1);
        }
    }

    return false;
}

bool FindLoopGadget(Kvc& kvc, uint32_t pid, const ModuleInfo& mod,
                    uint64_t& out_addr)
{
    static const uint8_t kShortLoop[2] = {0xEB, 0xFE};
    if (ScanExecutableForBytes(kvc, pid, mod, kShortLoop, sizeof(kShortLoop),
                               out_addr)) {
        return true;
    }

    static const uint8_t kNearLoop[5] = {0xE9, 0xFB, 0xFF, 0xFF, 0xFF};
    return ScanExecutableForBytes(kvc, pid, mod, kNearLoop, sizeof(kNearLoop),
                                  out_addr);
}

} /* namespace rb */
