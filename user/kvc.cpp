#include "kvc.h"
#include "../common/rb_abi.h"

#include <cstring>
#include <vector>

namespace {
constexpr size_t kChunk = 0x100000; /* 1 MiB; driver allows up to RB_MAX_XFER */
constexpr wchar_t kDevicePath[] = L"\\\\?\\GLOBALROOT\\Device\\Rbk0";
}

Kvc::~Kvc()
{
    Close();
}

bool Kvc::Open()
{
    if (h_ != INVALID_HANDLE_VALUE) return true;

    h_ = CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h_ != INVALID_HANDLE_VALUE;
}

void Kvc::Close()
{
    if (h_ != INVALID_HANDLE_VALUE) {
        CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
}

bool Kvc::Ioctl(DWORD code, void* in, DWORD in_len,
                void* out, DWORD out_len, DWORD* bytes)
{
    if (h_ == INVALID_HANDLE_VALUE) return false;

    DWORD local = 0;
    if (bytes == nullptr) bytes = &local;

    return DeviceIoControl(h_, code, in, in_len, out, out_len, bytes, nullptr) != FALSE;
}

bool Kvc::Ping()
{
    uint64_t magic = 0;
    DWORD got = 0;
    if (!Ioctl(RB_IOCTL_PING, nullptr, 0, &magic, sizeof(magic), &got)) return false;
    return got == sizeof(magic) && magic == RB_MAGIC;
}

bool Kvc::Arm()
{
    DWORD got = 0;
    return Ioctl(RB_IOCTL_ARM, nullptr, 0, nullptr, 0, &got);
}

bool Kvc::Read(uint32_t pid, uint64_t addr, void* buf, size_t size)
{
    if (size == 0) return true;
    if (buf == nullptr || addr == 0) return false;

    uint8_t* dst = static_cast<uint8_t*>(buf);
    size_t off = 0;

    while (off < size) {
        size_t chunk = size - off;
        if (chunk > kChunk) chunk = kChunk;

        RB_RW req{};
        req.pid = pid;
        req.addr = addr + static_cast<uint64_t>(off);
        req.size = static_cast<rb_u32>(chunk);

        DWORD got = 0;
        if (!Ioctl(RB_IOCTL_READ, &req, sizeof(req),
                   dst + off, static_cast<DWORD>(chunk), &got)) {
            return false;
        }
        if (got != chunk) return false;

        off += chunk;
    }
    return true;
}

bool Kvc::Write(uint32_t pid, uint64_t addr, const void* buf, size_t size)
{
    if (size == 0) return true;
    if (buf == nullptr || addr == 0) return false;

    const uint8_t* src = static_cast<const uint8_t*>(buf);
    size_t off = 0;

    while (off < size) {
        size_t chunk = size - off;
        if (chunk > kChunk) chunk = kChunk;

        RB_RW req{};
        req.pid = pid;
        req.addr = addr + static_cast<uint64_t>(off);
        req.size = static_cast<rb_u32>(chunk);

        std::vector<uint8_t> packet(sizeof(RB_RW) + chunk);
        std::memcpy(packet.data(), &req, sizeof(req));
        std::memcpy(packet.data() + sizeof(RB_RW), src + off, chunk);

        DWORD got = 0;
        if (!Ioctl(RB_IOCTL_WRITE, packet.data(),
                   static_cast<DWORD>(packet.size()), nullptr, 0, &got)) {
            return false;
        }

        off += chunk;
    }
    return true;
}

bool Kvc::Peb(uint32_t pid, uint64_t* peb)
{
    if (peb == nullptr) return false;

    uint32_t in = pid;
    uint64_t out = 0;
    DWORD got = 0;

    if (!Ioctl(RB_IOCTL_PEB, &in, sizeof(in), &out, sizeof(out), &got)) {
        return false;
    }
    if (got != sizeof(out)) return false;

    *peb = out;
    return out != 0;
}

bool Kvc::Alloc(uint32_t pid, size_t size, uint64_t* base)
{
    if (base == nullptr || size == 0 || size > RB_MAX_ALLOC) return false;

    RB_ALLOC_REQ req{};
    req.pid = pid;
    req.size = static_cast<rb_u64>(size);

    RB_ALLOC_REQ out{};
    DWORD got = 0;

    if (!Ioctl(RB_IOCTL_ALLOC, &req, sizeof(req), &out, sizeof(out), &got)) {
        return false;
    }
    if (got != sizeof(out) || out.base == 0) return false;

    *base = out.base;
    return true;
}

bool Kvc::Free(uint32_t pid, uint64_t base)
{
    if (base == 0) return false;

    RB_ALLOC_REQ req{};
    req.pid = pid;
    req.base = base;

    DWORD got = 0;
    return Ioctl(RB_IOCTL_FREE, &req, sizeof(req), nullptr, 0, &got);
}

bool Kvc::Hijack(uint32_t pid, uint32_t tid, uint32_t mode, uint64_t ctx_addr)
{
    if (ctx_addr == 0) return false;

    RB_HIJACK_REQ req{};
    req.pid = pid;
    req.tid = tid;
    req.mode = mode;
    req.ctx_addr = ctx_addr;

    DWORD got = 0;
    return Ioctl(RB_IOCTL_HIJACK, &req, sizeof(req), nullptr, 0, &got);
}

bool Kvc::HijackPeek(uint32_t pid, uint32_t tid, uint64_t ctx_addr)
{
    return Hijack(pid, tid, 1, ctx_addr);
}

bool Kvc::HijackApply(uint32_t pid, uint32_t tid, uint64_t ctx_addr)
{
    return Hijack(pid, tid, 0, ctx_addr);
}
