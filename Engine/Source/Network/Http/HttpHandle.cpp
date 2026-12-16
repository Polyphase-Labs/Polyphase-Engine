#include "Network/Http/HttpHandle.h"

void HttpHandle::Cancel()
{
    if (mCancelFlag != nullptr)
    {
        mCancelFlag->store(true, std::memory_order_release);
    }
}

bool HttpHandle::IsCancelled() const
{
    return mCancelFlag != nullptr && mCancelFlag->load(std::memory_order_acquire);
}

uint32_t HttpHandle::GetReceivedBytes() const
{
    return mProgress != nullptr ? mProgress->mReceived.load(std::memory_order_relaxed) : 0;
}

uint32_t HttpHandle::GetTotalBytes() const
{
    return mProgress != nullptr ? mProgress->mTotal.load(std::memory_order_relaxed) : 0;
}
