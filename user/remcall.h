#pragma once

#include <cstdint>
#include <cstddef>

#include <windows.h>

#include "kvc.h"

/* Calls an x64 function in the target process by hijacking one thread's
   context. The thread returns into a self-loop gadget; the client polls the
   saved context until RIP reaches that gadget, reads RAX, then restores the
   original context. Supports up to four integer/pointer arguments. */
class RemoteCall {
public:
    static constexpr size_t kScratchSize = 0x40000;

    RemoteCall() = default;
    ~RemoteCall();

    RemoteCall(const RemoteCall&) = delete;
    RemoteCall& operator=(const RemoteCall&) = delete;

    bool Init(Kvc& kvc, uint32_t pid, uint32_t tid);
    void Shutdown();

    bool Call(uint64_t fn,
              uint64_t a1 = 0, uint64_t a2 = 0,
              uint64_t a3 = 0, uint64_t a4 = 0,
              uint64_t* ret = nullptr,
              uint32_t timeout_ms = 2000);

    bool IsReady() const { return ready_; }
    uint64_t ScratchBase() const { return scratch_; }
    uint64_t LoopGadget() const { return loop_; }

private:
    bool PeekContext(CONTEXT& out);
    bool RestoreOriginal();

    Kvc* kvc_ = nullptr;
    uint32_t pid_ = 0;
    uint32_t tid_ = 0;
    uint64_t scratch_ = 0;
    uint64_t loop_ = 0;
    bool ready_ = false;
};
