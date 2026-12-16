#pragma once

#if EDITOR

#include "imgui.h"

struct AssetStub;

// Small pictures of assets for the asset browser and the Asset Grid panel.
//
// A texture is shown as itself. A static mesh, and a material on a sphere, are
// rendered once into a small image in a private preview world. Everything else has
// no thumbnail and the caller draws the type icon instead.
//
// Work is spread out: at most one asset is loaded or rendered per frame, so opening a
// large folder fills in over a second or two instead of stalling. Thumbnails are kept
// for the session; the least recently shown are dropped past a limit.
namespace AssetThumbnails
{
    // The picture, or 0 while it is being made or when the type has none.
    ImTextureID Get(AssetStub* stub);

    bool IsSupported(AssetStub* stub);

    // Called once per frame from the renderer, where offscreen passes are allowed.
    void Render();

    // Forgets every thumbnail so they are made again.
    void Clear();
}

#endif
