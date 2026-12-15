#pragma once

#if EDITOR

// Click points in the 3D viewport to measure between them: each segment's length,
// the running total and the angle at every corner. Points land on whatever the
// click hits that has collision, and on the ground plane (y = 0) otherwise.
namespace MeasureTool
{
    void Toggle();
    void End();
    bool IsActive();

    void Update();
    void Draw();
}

#endif
