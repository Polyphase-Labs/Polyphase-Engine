#pragma once

#include <chrono>

class Clock
{
public:

    Clock();

    ~Clock();

    void Start();

    void Stop();

    void Update();

    float DeltaTime() const;

    float GetTime() const;

    // Every Update advances by exactly this much, whatever the wall clock did,
    // until it is set back to zero. For rendering frames to a video: each
    // frame is then one frame of the result however long it took to draw.
    // GetTime keeps counting from where it was, so it never runs backwards.
    void SetFixedDelta(float seconds);
    float GetFixedDelta() const { return mFixedDeltaSeconds; }

private:

    uint64_t mPreviousTimeUs = 0;
    uint64_t mCurrentTimeUs = 0;
    uint64_t mStartTimeUs = 0;

    float mTimeSeconds = 0.0f;
    float mDeltaTimeSeconds = 0.0f;
    float mFixedDeltaSeconds = 0.0f;
    float mTimeOffsetSeconds = 0.0f;
    bool mActive = false;
};