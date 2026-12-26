#pragma once

#include <windows.h>
#include <cstdint>
#include <cstddef>

class Kvc {
public:
    Kvc() = default;
    ~Kvc();

    Kvc(const Kvc&) = delete;
    Kvc& operator=(const Kvc&) = delete;

    bool Open();
    void Close();
    bool IsOpen() const { return h_ != INVALID_HANDLE_VALUE; }

    bool Ping();
    bool Arm();

    bool Read(uint32_t pid, uint64_t addr, void* buf, size_t size);
    bool Write(uint32_t pid, uint64_t addr, const void* buf, size_t size);
    bool Peb(uint32_t pid, uint64_t* peb);
    bool Alloc(uint32_t pid, size_t size, uint64_t* base);
    bool Free(uint32_t pid, uint64_t base);

    bool HijackPeek(uint32_t pid, uint32_t tid, uint64_t ctx_addr);
    bool HijackApply(uint32_t pid, uint32_t tid, uint64_t ctx_addr);

private:
    bool Ioctl(DWORD code, void* in, DWORD in_len,
               void* out, DWORD out_len, DWORD* bytes);
    bool Hijack(uint32_t pid, uint32_t tid, uint32_t mode, uint64_t ctx_addr);

    HANDLE h_ = INVALID_HANDLE_VALUE;
};
