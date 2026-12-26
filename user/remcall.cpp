#include "remcall.h"

#include <chrono>
#include <cstring>

#include "gadget.h"
#include "pe.h"

namespace {

constexpr size_t kOrigCtxOff = 0x000;
constexpr size_t kNewCtxOff = 0x500;
constexpr size_t kPeekCtxOff = 0xA00;
constexpr size_t kStackOff = 0x1000;
constexpr size_t kStackReserve = 0x100;

static_assert(sizeof(CONTEXT) <= 0x500, "CONTEXT exceeds reserved slot");
static_assert(RemoteCall::kScratchSize > kStackOff + kStackReserve,
              "scratch too small");

} /* namespace */

RemoteCall::~RemoteCall()
{
    Shutdown();
}

bool RemoteCall::Init(Kvc& kvc, uint32_t pid, uint32_t tid)
{
    if (ready_) return true;
    if (pid == 0 || tid == 0) return false;

    uint64_t loop = 0;
    rb::ModuleInfo ntdll{};
    if (rb::FindModule(kvc, pid, L"ntdll.dll", ntdll)) {
        rb::FindLoopGadget(kvc, pid, ntdll, loop);
    }
    if (loop == 0) {
        rb::ModuleInfo k32{};
        if (rb::FindModule(kvc, pid, L"kernel32.dll", k32)) {
            rb::FindLoopGadget(kvc, pid, k32, loop);
        }
    }
    if (loop == 0) return false;

    uint64_t scratch = 0;
    if (!kvc.Alloc(pid, kScratchSize, &scratch)) return false;

    kvc_ = &kvc;
    pid_ = pid;
    tid_ = tid;
    scratch_ = scratch;
    loop_ = loop;
    ready_ = true;
    return true;
}

void RemoteCall::Shutdown()
{
    if (ready_ && kvc_ != nullptr && scratch_ != 0) {
        kvc_->Free(pid_, scratch_);
    }
    kvc_ = nullptr;
    pid_ = 0;
    tid_ = 0;
    scratch_ = 0;
    loop_ = 0;
    ready_ = false;
}

bool RemoteCall::PeekContext(CONTEXT& out)
{
    if (!ready_ || kvc_ == nullptr) return false;

    if (!kvc_->HijackPeek(pid_, tid_, scratch_ + kPeekCtxOff)) return false;
    return kvc_->Read(pid_, scratch_ + kPeekCtxOff, &out, sizeof(out));
}

bool RemoteCall::RestoreOriginal()
{
    if (!ready_ || kvc_ == nullptr) return false;
    return kvc_->HijackApply(pid_, tid_, scratch_ + kOrigCtxOff);
}

bool RemoteCall::Call(uint64_t fn,
                      uint64_t a1, uint64_t a2,
                      uint64_t a3, uint64_t a4,
                      uint64_t* ret, uint32_t timeout_ms)
{
    if (!ready_ || kvc_ == nullptr || fn == 0) return false;

    /* Snapshot the intercepted thread's real context into target scratch. */
    if (!kvc_->HijackPeek(pid_, tid_, scratch_ + kOrigCtxOff)) return false;

    CONTEXT orig{};
    if (!kvc_->Read(pid_, scratch_ + kOrigCtxOff, &orig, sizeof(orig))) {
        return false;
    }

    /* Fake stack: 16-byte aligned top, then shift by 8 so RSP % 16 == 8 at
       function entry. [RSP] = loop gadget, [RSP+8..+0x28) = shadow space. */
    uint64_t top = scratch_ + kScratchSize;
    uint64_t rsp0 = ((top - kStackReserve) & ~static_cast<uint64_t>(0xF)) - 8;

    if (rsp0 < scratch_ + kStackOff + 0x40) return false;
    if (rsp0 + 0x48 > top) return false;

    uint64_t return_to = loop_;
    if (!kvc_->Write(pid_, rsp0, &return_to, sizeof(return_to))) return false;

    uint8_t zeros[0x40];
    std::memset(zeros, 0, sizeof(zeros));
    if (!kvc_->Write(pid_, rsp0 + 8, zeros, sizeof(zeros))) return false;

    CONTEXT nc = orig;
    nc.ContextFlags = CONTEXT_FULL;
    nc.Rip = fn;
    nc.Rsp = rsp0;
    nc.Rcx = a1;
    nc.Rdx = a2;
    nc.R8 = a3;
    nc.R9 = a4;
    nc.Rax = 0;

    if (!kvc_->Write(pid_, scratch_ + kNewCtxOff, &nc, sizeof(nc))) {
        return false;
    }

    if (!kvc_->HijackApply(pid_, tid_, scratch_ + kNewCtxOff)) {
        return false;
    }

    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeout_ms);

    for (;;) {
        CONTEXT cur{};
        if (!PeekContext(cur)) {
            RestoreOriginal();
            return false;
        }

        if (cur.Rip == loop_) {
            if (ret != nullptr) *ret = cur.Rax;
            return RestoreOriginal();
        }

        if (std::chrono::steady_clock::now() >= deadline) break;
        Sleep(0);
    }

    RestoreOriginal();
    return false;
}
