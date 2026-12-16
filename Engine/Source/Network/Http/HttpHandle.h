#pragma once

#include <atomic>
#include <memory>
#include <stdint.h>

#include "PolyphaseAPI.h"

// Byte counts of a request in flight, written by the worker thread and read by
// whoever holds the handle. 32 bit because PowerPC consoles have no 64 bit atomics.
struct HttpProgress
{
    std::atomic<uint32_t> mReceived{ 0 };
    std::atomic<uint32_t> mTotal{ 0 };   // 0 until the server says, or if it never does
};

class POLYPHASE_API HttpHandle
{
public:
    HttpHandle() = default;
    HttpHandle(uint64_t id, std::shared_ptr<std::atomic<bool>> cancelFlag,
               std::shared_ptr<HttpProgress> progress = nullptr)
        : mId(id), mCancelFlag(std::move(cancelFlag)), mProgress(std::move(progress)) {}

    uint64_t GetId() const { return mId; }
    bool     IsValid() const { return mCancelFlag != nullptr; }

    // Marks the request for cancellation. The worker thread checks the flag
    // during its loop and aborts cleanly. Idempotent and safe to call from any
    // thread; safe to call after the request has already completed.
    void Cancel();
    bool IsCancelled() const;

    // Body bytes received so far, and the total the server announced (0 if unknown).
    uint32_t GetReceivedBytes() const;
    uint32_t GetTotalBytes() const;

private:
    uint64_t mId = 0;
    std::shared_ptr<std::atomic<bool>> mCancelFlag;
    std::shared_ptr<HttpProgress> mProgress;
};
