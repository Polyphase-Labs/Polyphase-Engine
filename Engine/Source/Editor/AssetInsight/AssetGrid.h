#pragma once

#if EDITOR

// The asset browser's current folder as a grid of thumbnails. It follows the same
// "current folder" the asset browser uses, so navigating in one moves the other.
class AssetGrid
{
public:
    void DrawContent();

    bool mVisible = false;

private:
    char mFilter[64] = {};
    float mCellSize = 96.0f;
};

AssetGrid* GetAssetGrid();

#endif
