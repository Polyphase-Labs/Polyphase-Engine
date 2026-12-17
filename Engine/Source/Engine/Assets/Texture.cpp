#include "Assets/Texture.h"
#include "Renderer.h"
#include "Log.h"
#include "AssetManager.h"
#include "Engine.h"

#if !PLATFORM_MAC
#include <malloc.h>
#endif
#include <stdlib.h>

// stb_image is needed at runtime for Texture::LoadFromMemory (HTTP -> Texture).
// stb_image_write / resize stay editor-only since they're only used by import.
#include <stb_image.h>

#if EDITOR
#include "EditorUtils.h"
#include "TextureImportFixup/TextureImportFixupModal.h"
#include <stb_image_write.h>
#include <stb_image_resize2.h>
#endif

using namespace std;

#define RGBA8_SIZE 4

#include "Graphics/Graphics.h"
#include "Graphics/GraphicsTypes.h"

#if API_VULKAN
#include "Graphics/Vulkan/Image.h"
#endif

static const char* sPixelFormatEnumStrings[] =
{
    "LA4",
    "RGB565",
    "RGBA8",
    "CMPR",
    "RGBA5551"
};
static_assert(
    uint32_t(PixelFormat::LA4) == 0 &&
    uint32_t(PixelFormat::RGB565) == 1 &&
    uint32_t(PixelFormat::RGBA8) == 2 &&
    uint32_t(PixelFormat::CMPR) == 3 &&
    uint32_t(PixelFormat::RGBA5551) == 4,
    "Need to update texture asset format string table");

const char* gFilterEnumStrings[] =
{
    "Nearest",
    "Linear"
};
static_assert(uint32_t(FilterType::Count) == 2, "Need to update filter type enum string table");

const char* gWrapEnumStrings[] =
{
    "Clamp",
    "Repeat",
    "Mirror"
};
static_assert(uint32_t(WrapMode::Count) == 3, "Need to update wrap mode enum string table");

FORCE_LINK_DEF(Texture);
DEFINE_ASSET(Texture);

bool Texture::HandlePropChange(Datum* datum, uint32_t index, const void* newValue)
{
    Property* prop = static_cast<Property*>(datum);
    OCT_ASSERT(prop != nullptr);
    Texture* texture = static_cast<Texture*>(prop->mOwner);
    bool success = false;

    if (prop->mName == "Mipmapped")
    {
        texture->mMipmapped = *(bool*)newValue;
        success = true;
    }
    else if (prop->mName == "Filter Type")
    {
        texture->mFilterType = *(FilterType*)newValue;
        success = true;
    }
    else if (prop->mName == "Wrap Mode")
    {
        texture->mWrapMode = *(WrapMode*)newValue;
        success = true;
    }

    if (success)
    {
#if EDITOR
        // Need to recreate the texture resource to show changes.
        texture->RecreateResource();
#endif
    }

    HandleAssetPropChange(datum, index, newValue);

    return success;
}

#if EDITOR
void Texture::RecreateResource()
{
    GFX_DestroyTextureResource(this);
    GFX_CreateTextureResource(this, mPixels);

    // The Texture* is unchanged but the image view and sampler behind it are
    // brand new, so every editor-side cache of a handle derived from them is
    // now dangling. See Texture::GetResourceGeneration().
    mResourceGeneration++;
}
#endif

#if EDITOR
// Downscale for a cook / LQ save. Nearest-filtered textures (pixel art) are
// point-sampled so the hard texel edges survive; the smooth sRGB resample
// would bake a blur into the texels that no sampler setting can undo.
static void ResizeForCook(const Texture* texture,
                          const uint8_t* src, int32_t srcW, int32_t srcH,
                          uint8_t* dst, int32_t dstW, int32_t dstH)
{
    const int32_t srcStride = srcW * RGBA8_SIZE;
    const int32_t dstStride = dstW * RGBA8_SIZE;
    if (texture->GetFilterType() == FilterType::Nearest)
    {
        stbir_resize(src, srcW, srcH, srcStride,
                     dst, dstW, dstH, dstStride,
                     stbir_pixel_layout::STBIR_RGBA, STBIR_TYPE_UINT8_SRGB,
                     STBIR_EDGE_CLAMP, STBIR_FILTER_POINT_SAMPLE);
    }
    else
    {
        stbir_resize_uint8_srgb(src, srcW, srcH, srcStride,
                                dst, dstW, dstH, dstStride,
                                stbir_pixel_layout::STBIR_RGBA);
    }
}
#endif

bool UseCookedTextures(Platform platform)
{
    bool cook = false;

    if (platform == Platform::GameCube ||
        platform == Platform::Wii ||
        platform == Platform::N3DS)
    {
        cook = true;
    }

    return cook;
}

void CookTexture(
    Texture* texture,
    Platform platform,
    const std::vector<uint8_t>& srcPixels,
    std::vector<uint8_t>& outData,
    uint32_t& outWidth,
    uint32_t& outHeight,
    uint32_t& outNumMips)
{
#if EDITOR
    // (1) Save a temporary PNG in the Intermediate directory.
    std::string tempDir = GetEngineState()->mProjectDirectory + "Intermediate";
    const char* tempPng = "Temp.png";
    const char* tempOut = "Temp.tex";

    std::string pngPath = tempDir + "/" + tempPng;
    std::string outPath = tempDir + "/" + tempOut;
    if (!DoesDirExist(tempDir.c_str()))
    {
        CreateDir(tempDir.c_str());
    }

    // Check if texture is fully opaque
    bool opaque = true;
    for (uint32_t i = 0; i < srcPixels.size(); i += 4)
    {
        if (srcPixels[i + 3] != 0xff)
        {
            opaque = false;
            break;
        }
    }

    std::vector<uint8_t> pixels = srcPixels;
    int32_t texWidth = texture->GetWidth();
    int32_t texHeight = texture->GetHeight();
    int32_t maxLod = 0;

    if (platform == Platform::GameCube ||
        platform == Platform::Wii ||
        platform == Platform::N3DS)
    {
        bool forceHq = texture->IsForcedHighQuality();
        int32_t downsampleFactor = texture->GetLowQualityDownsampleFactor();
        int32_t consoleMaxTextureSize = GetEngineConfig()->mLqMaxTextureSize;

        // Hardware max texture dimension for console GPUs.
        const int32_t hardwareMax = 1024;

        if (!forceHq && (consoleMaxTextureSize != 0 || downsampleFactor > 1))
        {
            if (downsampleFactor > 1)
            {
                texWidth = glm::max(texWidth >> (downsampleFactor - 1), (int32_t)1);
                texHeight = glm::max(texHeight >> (downsampleFactor - 1), (int32_t)1);
            }

            if (consoleMaxTextureSize > 0)
            {
                texWidth = glm::min(texWidth, consoleMaxTextureSize);
                texHeight = glm::min(texHeight, consoleMaxTextureSize);
            }
        }

        // Always enforce hardware max, even for HQ textures.
        if (texWidth > hardwareMax || texHeight > hardwareMax)
        {
            float whRatio = float(texWidth) / float(texHeight);

            if (texWidth >= texHeight)
            {
                texWidth = hardwareMax;
                texHeight = glm::max(int32_t(hardwareMax / whRatio + 0.5f), (int32_t)1);
            }
            else
            {
                texHeight = hardwareMax;
                texWidth = glm::max(int32_t(hardwareMax * whRatio + 0.5f), (int32_t)1);
            }
        }

        // Never cook below the console GPU minimum. tex3ds (3DS) rejects textures smaller
        // than 8x8 and such a texture comes through black on-device (Wii/GameCube merely
        // show it as a flat tint). Clamp up so a heavily-downsampled or already-tiny source
        // (e.g. a small gradient with a high Downsample Factor) still renders as a valid
        // low-res texture instead of black. The resize below resamples the source to fit.
        const int32_t hardwareMin = 8;
        if (texWidth < hardwareMin || texHeight < hardwareMin)
        {
            LogWarning("Texture '%s' cooked to %dx%d (below the %dpx console minimum); clamping up. "
                       "Lower its Downsample Factor or enable Force High Quality for full resolution.",
                       texture->GetName().c_str(), texWidth, texHeight, hardwareMin);
            texWidth = glm::max(texWidth, hardwareMin);
            texHeight = glm::max(texHeight, hardwareMin);
        }

        // TODO: Resize to a power-of-two?

        // Resize texture if downsampled for LQ, or non-power-of-two
        if (texWidth != texture->GetWidth() ||
            texHeight != texture->GetHeight())
        {
            pixels.resize(texWidth * texHeight * sizeof(uint32_t));

            ResizeForCook(texture,
                          srcPixels.data(), (int32_t)texture->GetWidth(), (int32_t)texture->GetHeight(),
                          pixels.data(), texWidth, texHeight);
        }
    }

    int32_t consoleEnableMips = GetEngineConfig()->mLqEnableMipMaps;

    const uint32_t comps = 4;
    // The flip flag is global stb state: restore it right after the write,
    // otherwise every later stbi_write_png in the session (3DS SMDH icon,
    // CIA banner, Android launcher icons) comes out upside down.
    stbi_flip_vertically_on_write(platform == Platform::N3DS);
    stbi_write_png(pngPath.c_str(), texWidth, texHeight, comps, pixels.data(), texWidth * 4);
    stbi_flip_vertically_on_write(0);

    // (2) Exec platform-specific texture converter with relevant args, and output to another temp file in Intermediate.
    //
    // gxtexconv re-splits its own arguments on spaces, so a project under a folder with a
    // space in it ("Tilt Strike X") fails even with quoted paths: nothing is written, the
    // read-back below gets 0 bytes, and every texture ships with no pixel data (renders as
    // a transparent 1x1 on GX). Run the converter from inside the temp dir with bare file names.
    // A stale output from the previous texture must not be picked up if this run fails.
    SYS_RemoveFile(outPath.c_str());
#if PLATFORM_WINDOWS
    std::string cookCmd = "cd /d \"" + tempDir + "\" && ";
#else
    std::string cookCmd = "cd \"" + tempDir + "\" && ";
#endif

    switch (platform)
    {
    case Platform::GameCube:
    case Platform::Wii:
    {
        cookCmd += "\"" + GetDevkitproPath() + "/tools/bin/gxtexconv\"";

        cookCmd += " -i ";
        cookCmd += tempPng;
        cookCmd += " -o ";
        cookCmd += tempOut;
        cookCmd += " colfmt=";

        PixelFormat format = texture->GetFormat();

        // Alpha doesn't seem to be working with CMPR textures with gxtexconv, but I think
        // the CMPR does support 1 bit alpha. So I'm not sure what the problem is, but for now we can use a slightly
        // more compressed format for these.
        if (format == PixelFormat::CMPR && platform == Platform::Wii && !opaque)
        {
            format = PixelFormat::RGBA5551;
        }

        switch (format)
        {
        case PixelFormat::LA4: cookCmd += "2"; break;
        case PixelFormat::RGB565: cookCmd += "4"; break;
        case PixelFormat::RGBA5551: cookCmd += "5"; break;
        case PixelFormat::CMPR: cookCmd += "14"; break;
        case PixelFormat::RGBA8: // Fallthrough to default
        default: cookCmd += "6"; break;
        }

        if (texture->IsMipmapped() && consoleEnableMips)
        {
            //int32_t maxLod = int32_t(texture->GetMipLevels()) - 1;
            maxLod = static_cast<int32_t>(floor(log2(std::min(texWidth, texHeight))) + 1) - 3;

            maxLod = glm::max(maxLod, (int32_t)0);
            cookCmd += " mipmap=yes ";
            cookCmd += "minlod=0 ";
            cookCmd += "maxLod=";
            cookCmd += to_string(maxLod);
            cookCmd += " ";
        }
        else
        {
            cookCmd += " mipmap=no ";
        }

        cookCmd += "width=" + std::to_string(texWidth);
        cookCmd += " height=" + std::to_string(texHeight) + " ";

        break;
    }
    case Platform::N3DS:
    {
        cookCmd += "\"" + GetDevkitproPath() + "/tools/bin/tex3ds\"";
        cookCmd += " -o ";
        cookCmd += tempOut;
        cookCmd += " -f ";

        switch (texture->GetFormat())
        {
        case PixelFormat::LA4: cookCmd += "la4"; break;
        case PixelFormat::RGB565: cookCmd += "rgb565"; break;
        case PixelFormat::RGBA5551: cookCmd += "rgba5551"; break;
        case PixelFormat::CMPR: opaque ? (cookCmd += "etc1") : (cookCmd += "etc1a4"); break;
        case PixelFormat::RGBA8: // Fallthrough to default
        default: cookCmd += "rgba8"; break;
        }

        if (texture->IsMipmapped() && consoleEnableMips)
        {
            cookCmd += " -m triangle ";
        }
        else
        {
            cookCmd += " ";
        }

        cookCmd += tempPng;
        
        break;
    }

    default: OCT_ASSERT(0); break;
    }

    SYS_Exec(cookCmd.c_str());

    // (3) Use a stream to read the converted file, and copy all the data into outData
    Stream stream;
    stream.ReadFile(outPath.c_str(), false);
    if (stream.GetSize() == 0)
    {
        LogError("Texture cook failed for '%s': no output from: %s", texture->GetName().c_str(), cookCmd.c_str());
    }
    outData.resize(stream.GetSize());
    memcpy(outData.data(), stream.GetData(), stream.GetSize());

    outWidth = texWidth;
    outHeight = texHeight;
    outNumMips = maxLod + 1;
#endif
}


Texture::Texture() :
    mWidth(0),
    mHeight(0),
    mMipLevels(1),
    mLayers(1),
    mFormat(PixelFormat::RGBA8),
    mFilterType(FilterType::Linear),
    mWrapMode(WrapMode::Repeat),
    mMipmapped(true),
    mRenderTarget(false),
    mSrgb(true),
    mForceHighQuality(false),
    mLowQualityDownsampleFactor(1)
{
    mType = Texture::GetStaticType();
}

Texture::~Texture()
{
    Destroy();
}

TextureResource* Texture::GetResource()
{
    return &mResource;
}

void Texture::LoadStream(Stream& stream, Platform platform)
{
    Asset::LoadStream(stream, platform);

    mWidth = stream.ReadUint32();
    mHeight = stream.ReadUint32();
    mMipLevels = stream.ReadUint32();
    mLayers = stream.ReadUint32();
    mFormat = (PixelFormat)stream.ReadUint32();
    mFilterType = (FilterType)stream.ReadUint32();
    mWrapMode = (WrapMode)stream.ReadUint32();

    mMipmapped = stream.ReadBool();
    mRenderTarget = stream.ReadBool();
    mSrgb = stream.ReadBool();

    if (mVersion >= ASSET_VERSION_TEXTURE_LOW_QUALITY)
    {
        mForceHighQuality = stream.ReadBool();
        mLowQualityDownsampleFactor = stream.ReadUint8();
    }

    if (UseCookedTextures(platform))
    {
        if (mVersion >= ASSET_VERSION_TEXTURE_COOKED_PROPERTIES)
        {
            mWidth = stream.ReadUint32();
            mHeight = stream.ReadUint32();
            mMipLevels = stream.ReadUint32();
            mFilterType = (FilterType)stream.ReadUint32();
            mMipmapped = mMipLevels > 1;
        }

        uint32_t cookedDataSize = stream.ReadUint32();
        mPixels.resize(cookedDataSize);
        stream.ReadBytes(mPixels.data(), cookedDataSize);
    }
    else
    {
        int32_t size = (mWidth * mHeight * RGBA8_SIZE);
        mPixels.resize(size);

        for (int32_t i = 0; i < size; ++i)
        {
            mPixels[i] = stream.ReadUint8();
        }
    }
}

void Texture::SaveStream(Stream& stream, Platform platform)
{
    Asset::SaveStream(stream, platform);

#if EDITOR
    // Compute the effective on-disk dimensions BEFORE writing the header.
    // For platforms that go through CookTexture (GameCube/Wii/N3DS) the
    // cook path handles its own resize and writes a SECOND copy of the
    // dimensions later in the stream, so we keep the header dims at
    // mWidth/mHeight for those. For the raw-RGBA8 path (Windows/Linux/
    // PS2-via-Linux base/any addon-target on a Linux base) the loader
    // reads mWidth/mHeight from the header and uses those to size the
    // pixel buffer — so we have to write the EFFECTIVE dims here, AND
    // resize the pixel data to match. Without this the per-texture
    // DownSample (LowQualityDownsampleFactor) editor setting was silently
    // ignored for any non-GC/Wii/3DS build, including PS2 where a 1024×1024
    // RGBA8 source = 4 MB EE blob and crashes during asset load.
    std::vector<uint8_t> rawOutPixels;
    uint32_t outW = mWidth;
    uint32_t outH = mHeight;
    const bool useCooked = UseCookedTextures(platform);
    // Platform::Count is the sentinel for "save the editor source .oct" — must
    // never downsample in that path, or the asset shrinks on every save/load.
    if (!useCooked && !mForceHighQuality && mLowQualityDownsampleFactor > 1 && platform != Platform::Count)
    {
        outW = glm::max<uint32_t>(mWidth  >> (mLowQualityDownsampleFactor - 1), 1u);
        outH = glm::max<uint32_t>(mHeight >> (mLowQualityDownsampleFactor - 1), 1u);
        rawOutPixels.resize(outW * outH * RGBA8_SIZE);
        ResizeForCook(this,
                      mPixels.data(), (int32_t)mWidth, (int32_t)mHeight,
                      rawOutPixels.data(), (int32_t)outW, (int32_t)outH);
    }

    stream.WriteUint32(outW);     // <- effective width (LQ-resized for raw path)
    stream.WriteUint32(outH);     // <- effective height
    stream.WriteUint32(mMipmapped ? mMipLevels : 1);
    stream.WriteUint32(mLayers);
    stream.WriteUint32(uint32_t(mFormat));
    stream.WriteUint32(uint32_t(mFilterType));
    stream.WriteUint32(uint32_t(mWrapMode));

    stream.WriteBool(mMipmapped);
    stream.WriteBool(mRenderTarget);
    stream.WriteBool(mSrgb);

    stream.WriteBool(mForceHighQuality);
    stream.WriteUint8(mLowQualityDownsampleFactor);

    if (useCooked)
    {
        std::vector<uint8_t> cookedData;
        uint32_t texWidth = mWidth;
        uint32_t texHeight = mHeight;
        uint32_t numMips = mMipLevels;
        CookTexture(this, platform, mPixels, cookedData, texWidth, texHeight, numMips);

        stream.WriteUint32(texWidth);
        stream.WriteUint32(texHeight);
        stream.WriteUint32(numMips);
        // In the future, might support option for forcing filter type;
        stream.WriteUint32(uint32_t(mFilterType));

        uint32_t cookedDataSize = (uint32_t)cookedData.size();
        stream.WriteUint32(cookedDataSize);
        stream.WriteBytes(cookedData.data(), cookedDataSize);
    }
    else
    {
        // Use the LQ-resized pixel buffer if we built one, else original.
        const uint8_t* srcBytes = rawOutPixels.empty() ? mPixels.data()  : rawOutPixels.data();
        const uint32_t srcLen   = rawOutPixels.empty() ? (uint32_t)mPixels.size()
                                                       : (uint32_t)rawOutPixels.size();
        // mPixels can be legitimately empty while a non-POT texture is parked
        // in TextureImportFixupModal awaiting the user's Pad/Resize/Cancel.
        // Pad the on-disk pixel block with zeros so the file is self-consistent
        // (header dims match the byte block) and the assert below stays as a
        // real correctness guard for the post-resolve flow.
        const uint32_t expectedLen = outW * outH * RGBA8_SIZE;
        if (srcLen == 0 && expectedLen > 0)
        {
            for (uint32_t i = 0; i < expectedLen; ++i)
            {
                stream.WriteUint8(0);
            }
        }
        else
        {
            OCT_ASSERT(srcLen == expectedLen);
            for (uint32_t i = 0; i < srcLen; ++i)
            {
                stream.WriteUint8(srcBytes[i]);
            }
        }
    }
#endif
}

void Texture::Create()
{
    Asset::Create();

    GFX_CreateTextureResource(this, mPixels);
    mResourceGeneration++;

#if !EDITOR
    // This pixel data is transferred to the GPU resource in GFX_CreateTextureResource(), so now
    // we can clear the mPixels vector and shrink it so to free memory.
    // Keep copy of pixels when in editor so they can be saved without reading from the texture.
    //
    // Exception: a producer that needs to read the pixels back on the CPU
    // (a webcam snapshot that gets PNG-encoded and uploaded, a procedural
    // texture that gets saved) opts in with SetRetainPixels(true) before
    // Create(). Without it, GetPixels() is empty in a shipped build even
    // though the same code works in the editor -- see SetRetainPixels().
    if (!mRetainPixels)
    {
        mPixels.clear();
        mPixels.shrink_to_fit();
    }
#endif
}

void Texture::Destroy()
{
    Asset::Destroy();

    GFX_DestroyTextureResource(this);
    mResourceGeneration++;
}

bool Texture::Import(const std::string& path, ImportOptions* options)
{
    bool success = Asset::Import(path, options);
    if (!success)
    {
        return false;
    }

#if EDITOR
    int32_t texWidth;
    int32_t texHeight;
    int32_t texChannels;
    PixelFormat format = PixelFormat::RGBA8;

    stbi_uc* pixels = stbi_load(path.c_str(), &texWidth, &texHeight, &texChannels, STBI_rgb_alpha);

    uint32_t imageSize = texWidth * texHeight * 4;

    if (pixels == nullptr)
    {
        LogError("Failed to load texture image");
        success = false;
    }

    bool deferredForFixup = false;
    if (success && (!Maths::IsPowerOfTwo(texWidth) || !Maths::IsPowerOfTwo(texHeight)))
    {
        // Non-power-of-two: defer Create() and hand the decoded pixels to the
        // fixup modal so the user can Pad / Resize / Cancel. The asset is still
        // registered (we return true) so the modal can finalize it in-place.
        mWidth = (uint32_t)texWidth;
        mHeight = (uint32_t)texHeight;
        mFormat = format;
        mRenderTarget = false;
        mMipmapped = true;

        std::vector<uint8_t> decoded(pixels, pixels + imageSize);
        TextureImportFixupModal::Get()->Enqueue(
            this, path, std::move(decoded),
            (uint32_t)texWidth, (uint32_t)texHeight);

        deferredForFixup = true;
    }

    if (success && !deferredForFixup)
    {
        mPixels.resize(imageSize);
        memcpy(mPixels.data(), pixels, imageSize);

        mWidth = texWidth;
        mHeight = texHeight;
        mFormat = format;
        mRenderTarget = false;
        mMipmapped = true;
        mMipLevels = mMipmapped ? static_cast<int32_t>(floor(log2(std::max(mWidth, mHeight))) + 1) : 1;

        if (options != nullptr)
        {
            if (options->HasOption("mipmapped"))
            {
                mMipmapped = options->GetOptionValue("mipmapped");

                if (!mMipmapped)
                {
                    mMipLevels = 1;
                }
            }
        }

        Create();
    }

    stbi_image_free(pixels);
#endif

    return success;
}

void Texture::GatherProperties(std::vector<Property>& outProps)
{
    Asset::GatherProperties(outProps);

    outProps.push_back(Property(DatumType::Bool, "Mipmapped", this, &mMipmapped, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Bool, "sRGB", this, &mSrgb, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Integer, "Format", this, &mFormat, 1, Texture::HandlePropChange, NULL_DATUM, 5, sPixelFormatEnumStrings));
    outProps.push_back(Property(DatumType::Integer, "Filter Type", this, &mFilterType, 1, Texture::HandlePropChange, NULL_DATUM, int32_t(FilterType::Count), gFilterEnumStrings));
    outProps.push_back(Property(DatumType::Integer, "Wrap Mode", this, &mWrapMode, 1, Texture::HandlePropChange, NULL_DATUM, int32_t(WrapMode::Count), gWrapEnumStrings));
    outProps.push_back(Property(DatumType::Bool, "Force High Quality", this, &mForceHighQuality, 1, HandlePropChange));
    outProps.push_back(Property(DatumType::Byte, "LQ Downsample Factor", this, &mLowQualityDownsampleFactor, 1, HandlePropChange));
}

glm::vec4 Texture::GetTypeColor()
{
    return glm::vec4(1.0f, 0.3f, 0.3f, 1.0f);
}

const char* Texture::GetTypeName()
{
    return "Texture";
}

const char* Texture::GetTypeImportExt()
{
    return ".png";
}

bool Texture::LoadFromMemory(const uint8_t* data, size_t size, Texture& out, uint32_t maxSize, bool mipmapped)
{
    if (data == nullptr || size == 0)
    {
        return false;
    }

    int texWidth   = 0;
    int texHeight  = 0;
    int texChannels = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        data, (int)size, &texWidth, &texHeight, &texChannels, STBI_rgb_alpha);

    if (pixels == nullptr || texWidth <= 0 || texHeight <= 0)
    {
        const char* reason = stbi_failure_reason();
        LogWarning("Texture::LoadFromMemory: could not decode %u bytes as an image (%s)",
                   (uint32_t)size, reason != nullptr ? reason : "unknown format");
        if (pixels != nullptr) stbi_image_free(pixels);
        return false;
    }

    // Most images on the web are not power-of-two. Vulkan takes them as they are;
    // the console backends (GX, C3D, GU, GS) need power-of-two, so there the image
    // is scaled down to the nearest one that fits rather than refused.
    int dstWidth = texWidth;
    int dstHeight = texHeight;
    if (maxSize > 0 && (texWidth > (int)maxSize || texHeight > (int)maxSize))
    {
        // Keep the shape: the longer side becomes maxSize.
        const float scale = (float)maxSize / (float)glm::max(texWidth, texHeight);
        dstWidth = glm::max(1, (int)(texWidth * scale + 0.5f));
        dstHeight = glm::max(1, (int)(texHeight * scale + 0.5f));
    }
#if !API_VULKAN
    const int kMaxRuntimeSize = 1024;
    const int fitWidth = dstWidth;
    const int fitHeight = dstHeight;
    dstWidth = 1;
    dstHeight = 1;
    while (dstWidth * 2 <= fitWidth && dstWidth * 2 <= kMaxRuntimeSize) dstWidth *= 2;
    while (dstHeight * 2 <= fitHeight && dstHeight * 2 <= kMaxRuntimeSize) dstHeight *= 2;
#endif

    const uint32_t imageSize = (uint32_t)(dstWidth * dstHeight * 4);
    out.mPixels.resize(imageSize);
    if (dstWidth == texWidth && dstHeight == texHeight)
    {
        memcpy(out.mPixels.data(), pixels, imageSize);
    }
    else
    {
        // Box filter: every destination pixel averages the source block it covers.
        for (int y = 0; y < dstHeight; ++y)
        {
            const int y0 = y * texHeight / dstHeight;
            const int y1 = glm::max(y0 + 1, (y + 1) * texHeight / dstHeight);
            for (int x = 0; x < dstWidth; ++x)
            {
                const int x0 = x * texWidth / dstWidth;
                const int x1 = glm::max(x0 + 1, (x + 1) * texWidth / dstWidth);

                uint32_t sum[4] = { 0, 0, 0, 0 };
                for (int sy = y0; sy < y1; ++sy)
                {
                    const stbi_uc* row = pixels + (size_t(sy) * texWidth + x0) * 4;
                    for (int sx = x0; sx < x1; ++sx, row += 4)
                    {
                        sum[0] += row[0];
                        sum[1] += row[1];
                        sum[2] += row[2];
                        sum[3] += row[3];
                    }
                }

                const uint32_t count = uint32_t((y1 - y0) * (x1 - x0));
                uint8_t* dst = out.mPixels.data() + (size_t(y) * dstWidth + x) * 4;
                dst[0] = uint8_t(sum[0] / count);
                dst[1] = uint8_t(sum[1] / count);
                dst[2] = uint8_t(sum[2] / count);
                dst[3] = uint8_t(sum[3] / count);
            }
        }
    }
    stbi_image_free(pixels);

    texWidth = dstWidth;
    texHeight = dstHeight;

    out.mWidth        = (uint32_t)texWidth;
    out.mHeight       = (uint32_t)texHeight;
    out.mFormat       = PixelFormat::RGBA8;
    out.mRenderTarget = false;
    out.mMipmapped    = mipmapped;
    out.mMipLevels    = mipmapped ? static_cast<int32_t>(floor(log2(std::max(out.mWidth, out.mHeight))) + 1) : 1;

#if API_VULKAN
    out.Create();
#else
    // The console backends create a raw RGBA8 texture blank (opaque black) and take
    // its pixels through UpdatePixels, the path video frames use. Create() also
    // drops mPixels outside the editor, so keep them for that second step.
    const std::vector<uint8_t> upload = out.mPixels;
    out.Create();
    out.UpdatePixels(upload.data(), upload.size());
#endif
    return true;
}

void Texture::Init(uint32_t width, uint32_t height, uint8_t* data)
{
    OCT_ASSERT(width > 0);
    OCT_ASSERT(height > 0);
    OCT_ASSERT(data != nullptr);

    mWidth = width;
    mHeight = height;

    uint32_t imageSize = width * height * 4;
    mPixels.resize(imageSize);
    memcpy(mPixels.data(), data, imageSize);
}

#if EDITOR
void Texture::FinalizeDeferredImport(std::vector<uint8_t>&& pixels, uint32_t width, uint32_t height)
{
    OCT_ASSERT(width > 0);
    OCT_ASSERT(height > 0);
    OCT_ASSERT(pixels.size() == size_t(width) * size_t(height) * RGBA8_SIZE);

    mWidth = width;
    mHeight = height;
    mPixels = std::move(pixels);
    mFormat = PixelFormat::RGBA8;
    mRenderTarget = false;
    mMipLevels = mMipmapped
        ? static_cast<int32_t>(floor(log2(std::max(mWidth, mHeight))) + 1)
        : 1;

    Create();
}
#endif

void Texture::UpdatePixels(const uint8_t* data, size_t byteSize)
{
    OCT_ASSERT(data != nullptr);
    OCT_ASSERT(byteSize == size_t(mWidth) * size_t(mHeight) * RGBA8_SIZE);

#if EDITOR
    const bool keepCpuCopy = true;   // the editor always keeps mPixels (needed to save the asset)
#else
    const bool keepCpuCopy = mRetainPixels;
#endif
    if (keepCpuCopy)
    {
        if (mPixels.size() != byteSize)
        {
            mPixels.resize(byteSize);
        }
        memcpy(mPixels.data(), data, byteSize);
    }

#if API_VULKAN
    if (mResource.mImage != nullptr)
    {
        mResource.mImage->Update(data);
    }
#else
    // Non-Vulkan: backends that support streaming uploads implement
    // GFX_UpdateTextureResourcePixels. C3D (3DS) routes through GX_DisplayTransfer
    // for linear -> tiled DMA. GX (GameCube/Wii) is a no-op for now (streaming
    // RGBA8 textures aren't wired up; videos on Dolphin would need either CPU
    // tiling or a different texture-reupload path). Other backends fall through
    // silently; the texture just keeps its previous frame on screen.
    GFX_UpdateTextureResourcePixels(this, data, mWidth, mHeight);
#endif
}

void Texture::SetMipmapped(bool mipmapped)
{
    mMipmapped = mipmapped;
    mMipLevels = mMipmapped ? static_cast<int32_t>(floor(log2(std::max(mWidth, mHeight))) + 1) : 1;
}

// Nearest filtering disables mipmapping on every backend. Mip levels are
// averaged downscales of the base image, so once a Nearest texture is
// minified (which at console resolutions is nearly always) the sampler reads
// pre-blurred texels and the "pixel" look is gone regardless of the filter
// bits. Pixel art expects the base level at every distance.
bool Texture::IsMipmapped() const
{
    return mMipmapped && mFilterType != FilterType::Nearest;
}

bool Texture::IsRenderTarget() const
{
    return mRenderTarget;
}

bool Texture::IsSrgb() const
{
    return mSrgb;
}

bool Texture::IsForcedHighQuality() const
{
    return mForceHighQuality;
}

uint32_t Texture::GetWidth() const
{
    return mWidth;
}

uint32_t Texture::GetHeight() const
{
    return mHeight;
}

uint32_t Texture::GetMipLevels() const
{
    // See IsMipmapped(): Nearest textures expose a single level.
    return IsMipmapped() ? mMipLevels : 1;
}

uint32_t Texture::GetLayers() const
{
    return mLayers;
}

PixelFormat Texture::GetFormat() const
{
    return mFormat;
}

FilterType Texture::GetFilterType() const
{
    return mFilterType;
}

WrapMode Texture::GetWrapMode() const
{
    return mWrapMode;
}

int32_t Texture::GetLowQualityDownsampleFactor() const
{
    return mLowQualityDownsampleFactor;
}

// These Set***() calls need to be called before Create().
void Texture::SetFormat(PixelFormat format)
{
    mFormat = format;
}

void Texture::SetFilterType(FilterType filterType)
{
    mFilterType = filterType;
}

void Texture::SetWrapMode(WrapMode wrapMode)
{
    mWrapMode = wrapMode;
}

void Texture::SetForceHighQuality(bool forceHq)
{
    mForceHighQuality = forceHq;
}
