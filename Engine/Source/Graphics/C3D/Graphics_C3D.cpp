#if API_C3D

#include "Graphics/Graphics.h"
#include "Graphics/GraphicsTypes.h"

#include "Engine.h"
#include "Renderer.h"
#include "Log.h"
#include "Maths.h"
#include "Swap.h"
#include "Assets/Material.h"
#include "Assets/SkeletalMesh.h"
#include "Assets/StaticMesh.h"
#include "Assets/Material.h"
#include "Assets/Texture.h"
#include "Nodes/Widgets/Quad.h"
#include "Nodes/Widgets/Text.h"
#include "Assets/Font.h"

#include "Nodes/3D/StaticMesh3d.h"
#include "Nodes/3D/SkeletalMesh3d.h"
#include "Nodes/3D/ShadowMesh3d.h"
#include "Nodes/3D/TextMesh3d.h"
#include "Nodes/3D/Particle3d.h"
#include "Nodes/3D/Voxel3d.h"
#include "Nodes/3D/Terrain3d.h"
#include "Nodes/3D/TileMap2d.h"

#include "Assertion.h"
#include <stdlib.h>
#include <stdio.h>
#include <malloc.h>
#include <vector>

#include <3ds.h>
#include <citro3d.h>
#include <tex3ds.h>

#include "Graphics/C3D/C3dTypes.h"
#include "Graphics/C3D/C3dUtils.h"

#include "System/System.h"

#include "StaticMesh_shbin.h"
#include "SkeletalMesh_shbin.h"
#include "Particle_shbin.h"
#include "Quad_shbin.h"
#include "Text_shbin.h"

#define VRAM_TEXTURES 1

#define RGBA8_SIZE 4

C3dContext gC3dContext;

static const uint8_t* sVertexShaderBinaries[uint32_t(ShaderId::Count)] =
{
    StaticMesh_shbin,
    SkeletalMesh_shbin,
    Particle_shbin,
    Quad_shbin,
    Text_shbin
};
static_assert(uint32_t(ShaderId::Count) == 5, "Need to update shader binary array");

static uint32_t sVertexShaderSizes[uint32_t(ShaderId::Count)] =
{
    StaticMesh_shbin_size,
    SkeletalMesh_shbin_size,
    Particle_shbin_size,
    Quad_shbin_size,
    Text_shbin_size
};
static_assert(uint32_t(ShaderId::Count) == 5, "Need to update shader binary size array");

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
    GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
    GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))


float FresnelFunc(float x, float power)
{
    return powf(1.0f - fabs(x), power);
}

float ToonFunc(float x, float levels)
{
    const float factor = levels - 1;
    return floorf(0.5f + x * factor) / factor;
}

void GFX_Initialize()
{
    C3D_Init(0xC0000 /*C3D_DEFAULT_CMDBUF_SIZE*/);

    // Initialize the render targets
    gC3dContext.mRenderTargetLeft = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    gC3dContext.mRenderTargetRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    gC3dContext.mRenderTargetBottom = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    C3D_RenderTargetSetOutput(gC3dContext.mRenderTargetLeft, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
    C3D_RenderTargetSetOutput(gC3dContext.mRenderTargetRight, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
    C3D_RenderTargetSetOutput(gC3dContext.mRenderTargetBottom, GFX_BOTTOM, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

    // Setup Light LUT
    LightLut_Phong(&gC3dContext.mLightLut[Shininess2], 2);
    LightLut_Phong(&gC3dContext.mLightLut[Shininess4], 4);
    LightLut_Phong(&gC3dContext.mLightLut[Shininess8], 8);
    LightLut_Phong(&gC3dContext.mLightLut[Shininess16], 16);
    LightLut_Phong(&gC3dContext.mLightLut[Shininess32], 32);
    LightLut_Phong(&gC3dContext.mLightLut[Shininess64], 64);

    // Setup Fresnel LUT
    LightLut_FromFunc(&gC3dContext.mFresnelLut[FresnelPower1], FresnelFunc, 1.0, false);
    LightLut_FromFunc(&gC3dContext.mFresnelLut[FresnelPower1_5], FresnelFunc, 1.5, false);
    LightLut_FromFunc(&gC3dContext.mFresnelLut[FresnelPower2], FresnelFunc, 2.0, false);
    LightLut_FromFunc(&gC3dContext.mFresnelLut[FresnelPower4], FresnelFunc, 4.0, false);

    // Toon LUT
    LightLut_FromFunc(&gC3dContext.mToonLut[ToonLevel2], ToonFunc, 2, false);
    LightLut_FromFunc(&gC3dContext.mToonLut[ToonLevel3], ToonFunc, 3, false);

    // Load shaders
    for (uint32_t i = 0; i < uint32_t(ShaderId::Count); ++i)
    {
        gC3dContext.mShaderDvlbs[i] = DVLB_ParseFile((uint32_t*)(sVertexShaderBinaries[i]), sVertexShaderSizes[i]);
        shaderProgramInit(&gC3dContext.mShaderPrograms[i]);
        shaderProgramSetVsh(&gC3dContext.mShaderPrograms[i], &gC3dContext.mShaderDvlbs[i]->DVLE[0]);
    }

    // Fetch uniform locations

    // StaticMesh Uniforms
    {
        shaderInstance_s* shader = gC3dContext.mShaderPrograms[uint32_t(ShaderId::StaticMesh)].vertexShader;
        gC3dContext.mStaticMeshLocs.mWorldViewMtx = shaderInstanceGetUniformLocation(shader, "WorldViewMtx");
        gC3dContext.mStaticMeshLocs.mNormalMtx = shaderInstanceGetUniformLocation(shader, "NormalMtx");
        gC3dContext.mStaticMeshLocs.mProjMtx = shaderInstanceGetUniformLocation(shader, "ProjMtx");
        gC3dContext.mStaticMeshLocs.mWorldMtx = shaderInstanceGetUniformLocation(shader, "WorldMtx");
        gC3dContext.mStaticMeshLocs.mUvOffsetScale0 = shaderInstanceGetUniformLocation(shader, "UvOffsetScale0");
        gC3dContext.mStaticMeshLocs.mUvOffsetScale1 = shaderInstanceGetUniformLocation(shader, "UvOffsetScale1");
        gC3dContext.mStaticMeshLocs.mUvMaps = shaderInstanceGetUniformLocation(shader, "UvMaps");
        gC3dContext.mStaticMeshLocs.mUvSources = shaderInstanceGetUniformLocation(shader, "UvSources");
        gC3dContext.mStaticMeshLocs.mColorMult = shaderInstanceGetUniformLocation(shader, "ColorMult");
    }

    // SkeletalMesh Uniforms
    {
        shaderInstance_s* shader = gC3dContext.mShaderPrograms[uint32_t(ShaderId::SkeletalMesh)].vertexShader;
        gC3dContext.mSkeletalMeshLocs.mWorldViewMtx = shaderInstanceGetUniformLocation(shader, "WorldViewMtx");
        gC3dContext.mSkeletalMeshLocs.mNormalMtx = shaderInstanceGetUniformLocation(shader, "NormalMtx");
        gC3dContext.mSkeletalMeshLocs.mProjMtx = shaderInstanceGetUniformLocation(shader, "ProjMtx");
        gC3dContext.mSkeletalMeshLocs.mWorldMtx = shaderInstanceGetUniformLocation(shader, "WorldMtx");
        gC3dContext.mSkeletalMeshLocs.mUvOffsetScale0 = shaderInstanceGetUniformLocation(shader, "UvOffsetScale0");
        gC3dContext.mSkeletalMeshLocs.mUvOffsetScale1 = shaderInstanceGetUniformLocation(shader, "UvOffsetScale1");
        gC3dContext.mSkeletalMeshLocs.mUvMaps = shaderInstanceGetUniformLocation(shader, "UvMaps");
        gC3dContext.mSkeletalMeshLocs.mUvSources = shaderInstanceGetUniformLocation(shader, "UvSources");
        gC3dContext.mSkeletalMeshLocs.mUniformColor = shaderInstanceGetUniformLocation(shader, "UniformColor");
        gC3dContext.mSkeletalMeshLocs.mBoneMtx = shaderInstanceGetUniformLocation(shader, "BoneMtx");
    }

    // Particle Uniforms
    {
        shaderInstance_s* shader = gC3dContext.mShaderPrograms[uint32_t(ShaderId::Particle)].vertexShader;
        gC3dContext.mParticleLocs.mWorldViewMtx = shaderInstanceGetUniformLocation(shader, "WorldViewMtx");
        gC3dContext.mParticleLocs.mProjMtx = shaderInstanceGetUniformLocation(shader, "ProjMtx");
        gC3dContext.mParticleLocs.mUvOffsetScale = shaderInstanceGetUniformLocation(shader, "UvOffsetScale");
    }

    // Quad Uniforms
    {
        shaderInstance_s* shader = gC3dContext.mShaderPrograms[uint32_t(ShaderId::Quad)].vertexShader;
        gC3dContext.mQuadLocs.mProjMtx = shaderInstanceGetUniformLocation(shader, "ProjMtx");
    }

    // Text Uniforms
    {
        shaderInstance_s* shader = gC3dContext.mShaderPrograms[uint32_t(ShaderId::Text)].vertexShader;
        gC3dContext.mTextLocs.mWorldViewMtx = shaderInstanceGetUniformLocation(shader, "WorldViewMtx");
        gC3dContext.mTextLocs.mProjMtx = shaderInstanceGetUniformLocation(shader, "ProjMtx");
    }
}

void GFX_Shutdown()
{
    // Load shaders
    for (uint32_t i = 0; i < uint32_t(ShaderId::Count); ++i)
    {
        shaderProgramFree(&gC3dContext.mShaderPrograms[i]);
        DVLB_Free(gC3dContext.mShaderDvlbs[i]);
    }

    C3D_Fini();
}

void GFX_BeginFrame()
{
    gC3dContext.mWorld = Renderer::Get()->GetCurrentWorld();

    if (Renderer::Get()->IsRenderingFirstScreen())
    {
        // According to Oreo:
        // C3D_GetDrawingTime() is the time in miliseconds between C3D_FrameEnd() and the callback when the gpu finishes processing the commands.
        // C3D_GetProcessingTime() is the time in miliseconds between C3D_FrameBegin() and C3D_FrameEnd()
        //LogDebug("Draw: %.2f, Proc: %.2f", C3D_GetDrawingTime(), C3D_GetProcessingTime());
        GetProfiler()->SetGpuStatTime("Draw", C3D_GetDrawingTime());
        GetProfiler()->SetGpuStatTime("Processing", C3D_GetProcessingTime());

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

        // Take care of pending deletes.
        ProcessQueuedFrees();
    }

    // Setup lighting now that our light array might have changed this frame
    SetupLighting(0x01, false);

    // Refresh color scale (this should really stay constant the entire lifespan of game though)
    gC3dContext.mColorScale = Renderer::Get()->GetColorScale();
    gC3dContext.mInvColorScale = Renderer::Get()->GetColorScaleInverse();
    if (gC3dContext.mColorScale > 1.0f)
    {
        gC3dContext.mColorScaleEnum = (gC3dContext.mColorScale == 2.0f) ? GPU_TEVSCALE_2 : GPU_TEVSCALE_4;
    }
    else
    {
        gC3dContext.mColorScaleEnum = GPU_TEVSCALE_1;
    }

    gC3dContext.mLastBoundShaderId = ShaderId::Count;
    gC3dContext.mLastBoundMaterial = nullptr;
}

void GFX_EndFrame()
{
    if (Renderer::Get()->IsRenderingLastScreen())
    {
        C3D_FrameEnd(0);

        gC3dContext.mFrameIndex = (gC3dContext.mFrameIndex + 1) % MAX_FRAMES;

        // For debugging - Finish processing command list
        //C3D_FrameSplit(GX_CMDLIST_FLUSH);
        //gspWaitForP3D();
    }
}

void GFX_BeginScreen(uint32_t screenIndex)
{
    gC3dContext.mCurrentScreen = screenIndex;
}

void GFX_BeginView(uint32_t viewIndex)
{
    uint32_t clearColor = ColorFloat4ToUint32(Renderer::Get()->GetClearColor());
    Swap32(clearColor);

    if (gC3dContext.mCurrentScreen == 0)
    {
        gC3dContext.mCurrentView = viewIndex;

        float slider = GetEngineState()->mSystem.mSlider;
        gC3dContext.mIod = slider / 3;

        if (viewIndex == 0)
        {
            gC3dContext.mIod *= -1.0f;
            C3D_RenderTargetClear(gC3dContext.mRenderTargetLeft, C3D_CLEAR_ALL, clearColor, 0);
            C3D_FrameDrawOn(gC3dContext.mRenderTargetLeft);
        }
        else
        {
            C3D_RenderTargetClear(gC3dContext.mRenderTargetRight, C3D_CLEAR_ALL, clearColor, 0);
            C3D_FrameDrawOn(gC3dContext.mRenderTargetRight);
        }

        // Need to recompute perspective matrix
        Camera3D* camera = gC3dContext.mWorld->GetActiveCamera();
        if (camera != nullptr)
        {
            camera->ComputeMatrices();
        }
    }
    else if (gC3dContext.mCurrentScreen == 1)
    {
        // Only a single view on screen 2.
        C3D_RenderTargetClear(gC3dContext.mRenderTargetBottom, C3D_CLEAR_ALL, clearColor, 0);
        C3D_FrameDrawOn(gC3dContext.mRenderTargetBottom);
    }

    gC3dContext.mLastBoundShaderId = ShaderId::Count;
    gC3dContext.mLastBoundMaterial = nullptr;
}

bool GFX_ShouldCullLights()
{
    return true;
}

void GFX_BeginRenderPass(RenderPassId renderPassId)
{
    switch (renderPassId)
    {
    case RenderPassId::Forward:
        PrepareForwardRendering();
        break;
    case RenderPassId::Ui:
        PrepareUiRendering();
        break;
    default:
        break;
    }
}

void GFX_EndRenderPass()
{

}

void GFX_SetPipelineState(PipelineConfig config)
{

}

void GFX_SetViewport(int32_t x, int32_t y, int32_t width, int32_t height, bool handlePrerotation)
{
    // Reverse width and height on 3ds?
    C3D_SetViewport(uint32_t(y), uint32_t(x), uint32_t(height), uint32_t(width));
}

void GFX_SetScissor(int32_t x, int32_t y, int32_t width, int32_t height, bool handlePrerotation)
{
    //C3D_SetScissor(GPU_SCISSOR_NORMAL, uint32_t(y), uint32_t(x), uint32_t(y + height), uint32_t(x + width));

    // The subtractions below are unsigned, so a rect that reaches past the screen
    // (or starts before it) wrapped around to a huge value. Clamp to the screen
    // first; a rect entirely outside it collapses to an empty scissor.
    const int32_t screenWidth = (gC3dContext.mCurrentScreen == 0) ? 400 : 320;
    const int32_t screenHeight = 240;

    auto clampTo = [](int32_t value, int32_t low, int32_t high) -> int32_t
    {
        return (value < low) ? low : ((value > high) ? high : value);
    };

    int32_t x0 = clampTo(x, 0, screenWidth);
    int32_t y0 = clampTo(y, 0, screenHeight);
    int32_t x1 = clampTo(x + width, x0, screenWidth);
    int32_t y1 = clampTo(y + height, y0, screenHeight);

    C3D_SetScissor(GPU_SCISSOR_NORMAL,
        uint32_t(screenHeight - y1),
        uint32_t(screenWidth - x1),
        uint32_t(screenHeight - y0),
        uint32_t(screenWidth - x0));
}

glm::mat4 GFX_MakePerspectiveMatrix(float fovyDegrees, float aspectRatio, float zNear, float zFar)
{
    C3D_Mtx projection;
    Mtx_PerspStereoTilt(&projection, C3D_AngleFromDegrees(fovyDegrees), aspectRatio /*C3D_AspectRatioTop*/, zNear, zFar, gC3dContext.mIod, 2.0f, false);
    //Mtx_PerspStereoTilt(&projection, C3D_AngleFromDegrees(40.0f), C3D_AspectRatioTop, 0.01f, 1000.0f, iod, 2.0f, false);
    glm::mat4 retMatrix = *reinterpret_cast<glm::mat4*>(&projection);
    return retMatrix;
}

glm::mat4 GFX_MakeOrthographicMatrix(float left, float right, float bottom, float top, float zNear, float zFar)
{
    C3D_Mtx projection;
    Mtx_OrthoTilt(&projection, left, right, bottom, top, zNear, zFar, false);
    //Mtx_OrthoTilt(&projection, 0.0, 400.0, 0.0, 240.0, 0.0, 1.0, true);
    glm::mat4 retMatrix = *reinterpret_cast<glm::mat4*>(&projection);
    return retMatrix;
}

void GFX_SetFog(const FogSettings& fogSettings)
{
    // The 3DS fog LUT is depth-indexed and stores per-sample "clarity" (built below):
    // C3D_FogGasMode(GPU_FOG, GPU_DEPTH_DENSITY) blends fragColor toward the fog color as
    // clarity drops from 1 (near) to 0 (far).
    if (fogSettings.mEnabled)
    {
        Camera3D* camera = gC3dContext.mWorld->GetActiveCamera();
        float camNearZ = camera ? camera->GetNearZ() : 0.1f;
        float camFarZ = camera ? camera->GetFarZ() : 100.0f;
        float nearZ = fogSettings.mNear;
        float farZ = fogSettings.mFar;

        uint32_t color = GlmColorToRGB8(fogSettings.mColor);

        // Only recalculate the fog Lut if densityFunc/near/far values changed.
        if (fogSettings.mNear != gC3dContext.mFogNear ||
            fogSettings.mFar != gC3dContext.mFogFar ||
            fogSettings.mDensityFunc != gC3dContext.mFogDensityFunc)
        {
            gC3dContext.mFogNear = fogSettings.mNear;
            gC3dContext.mFogFar = fogSettings.mFar;
            gC3dContext.mFogDensityFunc = fogSettings.mDensityFunc;

            // Build the fog LUT. The 3DS fog LUT stores a per-depth "clarity" value where
            // 1.0 = fully visible (no fog) and 0.0 = full fog color. data[0..127] hold the
            // sample values and data[128..255] hold the deltas between consecutive samples,
            // which is exactly the layout Citro3D's FogLut_FromArray expects (mirroring how
            // its FogLut_Exp helper fills the array). The previous version forced data[0]=0,
            // which made the nearest depth read as fully fogged and corrupted the whole curve.
            const bool exponential = (fogSettings.mDensityFunc == FogDensityFunc::Exponential);
            const float maxFog = glm::clamp(fogSettings.mColor.a, 0.0f, 1.0f);
            const float fogRange = (farZ - nearZ);

            float data[256];
            for (uint32_t i = 0; i <= 128; ++i)
            {
                // Eye-space distance this LUT slot corresponds to.
                float x = FogLut_CalcZ(i / 128.0f, camNearZ, camFarZ);

                // Linear fog ramp in [0,1]: 0 at/inside near, 1 at/beyond far. Apply the
                // fog color's alpha as a max-fog cap here, matching Fog.glsl's ordering.
                float fogAlpha = (fogRange != 0.0f) ? glm::clamp((x - nearZ) / fogRange, 0.0f, 1.0f) : 0.0f;
                fogAlpha *= maxFog;

                float fogFactor = fogAlpha;
                if (exponential)
                {
                    // Match the desktop/Vulkan exponential approximation in Fog.glsl.
                    fogFactor = 1.0f - glm::clamp(powf(20.0f, -fogAlpha), 0.0f, 1.0f);
                }

                // The LUT stores clarity = 1 - fog amount.
                float val = 1.0f - fogFactor;

                if (i < 128)
                {
                    data[i] = val;
                }
                if (i > 0)
                {
                    data[i + 127] = val - data[i - 1];
                }
            }

            FogLut_FromArray(&gC3dContext.mFogLut, data);
        }

        C3D_FogGasMode(GPU_FOG, GPU_DEPTH_DENSITY, false);
        C3D_FogColor(color);
        C3D_FogLutBind(&gC3dContext.mFogLut);
    }
    else
    {
        C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    }

    gC3dContext.mFogEnabled = fogSettings.mEnabled;
    gC3dContext.mMaterialApplyFog = fogSettings.mEnabled;
}

void GFX_DrawLines(const std::vector<Line>& lines)
{

}

void GFX_DrawSplats(const GaussianSplatInstance* /*instances*/, uint32_t /*count*/,
                    const glm::vec3& /*cameraRight*/, const glm::vec3& /*cameraUp*/)
{
    // C3D backend has no instanced quad path. Splat addons fall back to the
    // proxy-mesh workflow described in the spec.
}

void GFX_DrawFullscreen()
{

}

void GFX_ResizeWindow()
{

}

void GFX_Reset()
{

}

Node3D* GFX_ProcessHitCheck(World* world, int32_t x, int32_t y, uint32_t* outInstance)
{
    return nullptr;
}

uint32_t GFX_GetNumViews()
{
    SystemState& system = GetEngineState()->mSystem;
    return (gC3dContext.mCurrentScreen == 0 && system.mSlider > 0.0f) ? 2 : 1;
}

void GFX_SetFrameRate(int32_t frameRate)
{
    C3D_FrameRate(float(frameRate));
}

void GFX_PathTrace()
{

}

void GFX_BeginLightBake()
{

}

void GFX_UpdateLightBake()
{

}

void GFX_EndLightBake()
{

}

bool GFX_IsLightBakeInProgress()
{
    return false;
}

float GFX_GetLightBakeProgress()
{
    return 0.0f;
}

void GFX_EnableMaterials(bool enable)
{

}

void GFX_BeginGpuTimestamp(const char* name)
{

}

void GFX_EndGpuTimestamp(const char* name)
{

}

// Texture
void GFX_CreateTextureResource(Texture* texture, std::vector<uint8_t>& data)
{
    TextureResource* resource = texture->GetResource();

    // Streaming texture path: raw RGBA8 pixels, no t3x backing. Used by runtime
    // producers like VideoPlayer3D that push fresh frames each tick. The GPU
    // wants tiled data, so we keep a linear scratch buffer here and DMA it
    // through GX_DisplayTransfer (which swizzles linear -> tiled) on every
    // UpdatePixels call.
    //
    // 3DS texture dimensions must be a POWER OF TWO, in [8, 1024]. citro3d's
    // checkTexSize rejects anything else outright. Pad up to next PoT — the
    // bottom/right edge becomes a black strip that's visible unless the
    // renderer scales UVs to crop. Cook params should pick PoT dimensions
    // (8, 16, 32, ..., 256, 512, 1024) for a clean fit; common video sizes:
    //   - Top screen 16:9: 256x128 or 256x256 letterbox
    //   - Bottom screen: 256x256
    //   - Anything wider: 512x256 (4:1 fit) or 512x512
    if (texture->GetFormat() == PixelFormat::RGBA8 &&
        data.size() == size_t(texture->GetWidth()) * size_t(texture->GetHeight()) * 4)
    {
        // This branch is entered on pixel size alone, so a cooked asset that
        // somehow arrived as raw RGBA8 (cooked for the wrong platform, or an
        // older asset version) lands here and gets an empty texture with no
        // other diagnostic. Name it so that case is identifiable in the log.
        LogDebug("Streaming texture path for '%s' (%ux%u)",
            texture->GetName().c_str(), texture->GetWidth(), texture->GetHeight());

        // Next-power-of-two helper. Caps at 1024 (3DS GPU max).
        auto nextPow2 = [](uint32_t v) -> uint32_t {
            if (v <= 8u) return 8u;
            uint32_t p = 8u;
            while (p < v && p < 1024u) p <<= 1;
            return p;
        };
        uint32_t texW = nextPow2(texture->GetWidth());
        uint32_t texH = nextPow2(texture->GetHeight());
        if (texW > 1024u) texW = 1024u;
        if (texH > 1024u) texH = 1024u;

        if (!C3D_TexInit(&resource->mTex, (u16)texW, (u16)texH, GPU_RGBA8))
        {
            LogError("C3D_TexInit failed for streaming RGBA8 texture %ux%u", texW, texH);
            return;
        }

        resource->mTexWidth      = texW;
        resource->mTexHeight     = texH;
        resource->mLinearBufSize = texW * texH * 4;
        resource->mLinearBuf     = linearAlloc(resource->mLinearBufSize);

        // Tell the renderer how much of the physical PoT texture is actual
        // content. The Quad / sprite vertex generators multiply their UVs by
        // this so they sample only the top-left content region and never the
        // black padding strips on the right/bottom.
        const float uMax = float(texture->GetWidth())  / float(texW);
        const float vMax = float(texture->GetHeight()) / float(texH);
        texture->SetUVMax(glm::vec2(uMax, vMax));
        if (resource->mLinearBuf == nullptr)
        {
            LogError("linearAlloc failed for streaming texture (%u bytes)", resource->mLinearBufSize);
            return;
        }
        // Initialize to opaque black so the padded edge isn't garbage on first
        // bind before UpdatePixels has run.
        memset(resource->mLinearBuf, 0, resource->mLinearBufSize);
        for (uint32_t i = 3; i < resource->mLinearBufSize; i += 4)
        {
            ((uint8_t*)resource->mLinearBuf)[i] = 0xFF; // alpha = 1
        }

        GPU_TEXTURE_FILTER_PARAM streamFilter = (texture->GetFilterType() == FilterType::Nearest)
            ? GPU_NEAREST : GPU_LINEAR;
        GPU_TEXTURE_WRAP_PARAM streamWrap;
        switch (texture->GetWrapMode())
        {
            case WrapMode::Clamp:  streamWrap = GPU_CLAMP_TO_EDGE; break;
            case WrapMode::Mirror: streamWrap = GPU_MIRRORED_REPEAT; break;
            default:               streamWrap = GPU_REPEAT; break;
        }
        C3D_TexSetFilter(&resource->mTex, streamFilter, streamFilter);
        C3D_TexSetWrap(&resource->mTex, streamWrap, streamWrap);
        return;
    }

    resource->mT3dsData = SYS_AlignedMalloc((uint32_t)data.size(), 32);
    memcpy(resource->mT3dsData, data.data(), data.size());

    // VRAM is only 6MB and the three render targets already claim ~2MB of it, so a
    // big texture has nowhere to go -- a 1024x1024 RGBA8 needs 4MB by itself. The
    // import then fails outright and leaves a zeroed C3D_Tex, which draws black with
    // no other symptom. Retry on the linear heap: sampling out of main RAM costs
    // bandwidth, but it renders.
    Tex3DS_Texture t3x = Tex3DS_TextureImport(
        resource->mT3dsData,
        (uint32_t)data.size(),
        &resource->mTex,
        nullptr,
        true);

    if (!t3x)
    {
        t3x = Tex3DS_TextureImport(
            resource->mT3dsData,
            (uint32_t)data.size(),
            &resource->mTex,
            nullptr,
            false);

        if (t3x)
        {
            LogWarning("Texture '%s' (%ux%u) did not fit in VRAM; fell back to the linear heap. "
                       "Lower its Downsample Factor or LqMaxTextureSize to keep it in VRAM.",
                texture->GetName().c_str(), texture->GetWidth(), texture->GetHeight());
        }
        else
        {
            LogError("Failed to import t3x for '%s' (%ux%u, %u bytes) -- it will draw untextured",
                texture->GetName().c_str(), texture->GetWidth(), texture->GetHeight(), (uint32_t)data.size());
        }
    }

    // Delete the t3x object since we don't need it
    Tex3DS_TextureFree(t3x);

    SYS_AlignedFree(resource->mT3dsData);
    resource->mT3dsData = nullptr;

    GPU_TEXTURE_FILTER_PARAM gpuFilter = GPU_LINEAR;
    GPU_TEXTURE_WRAP_PARAM gpuWrap = GPU_REPEAT;

    switch (texture->GetFilterType())
    {
    case FilterType::Linear: gpuFilter = GPU_LINEAR; break;
    case FilterType::Nearest: gpuFilter = GPU_NEAREST; break;
    default: break;
    }

    switch (texture->GetWrapMode())
    {
    case WrapMode::Clamp: gpuWrap = GPU_CLAMP_TO_EDGE; break;
    case WrapMode::Repeat: gpuWrap = GPU_REPEAT; break;
    case WrapMode::Mirror: gpuWrap = GPU_MIRRORED_REPEAT; break;
    default: break;
    }

    C3D_TexSetFilter(&resource->mTex, gpuFilter, gpuFilter);
    C3D_TexSetWrap(&resource->mTex, gpuWrap, gpuWrap);

    if (texture->IsMipmapped())
    {
        // Nearest textures pick a single mip level instead of blending two:
        // trilinear blending on a 400x240 target (where almost everything is
        // minified) makes a Nearest texture look Linear.
        C3D_TexSetFilterMipmap(&resource->mTex, gpuFilter);
    }
}

void GFX_DestroyTextureResource(Texture* texture)
{
    TextureResource* resource = texture->GetResource();
    QueueTexFree(resource->mTex);

    if (resource->mT3dsData != nullptr)
    {
        SYS_AlignedFree(resource->mT3dsData);
        resource->mT3dsData = nullptr;
    }
    if (resource->mLinearBuf != nullptr)
    {
        linearFree(resource->mLinearBuf);
        resource->mLinearBuf     = nullptr;
        resource->mLinearBufSize = 0;
    }
    resource->mTexWidth  = 0;
    resource->mTexHeight = 0;
}

// Streaming RGBA8 update: copy caller bytes into our linearAlloc'd scratch
// (padding rows/cols with zeros if source dims are smaller than the C3D_Tex
// physical dims), flush CPU cache, then GX_DisplayTransfer linear -> tiled
// into the texture's GPU memory. The PPF (Pixel Processing Function) handles
// the swizzle for us at DMA speed — much faster than CPU swizzle.
void GFX_UpdateTextureResourcePixels(Texture* texture, const uint8_t* src,
                                     uint32_t srcWidth, uint32_t srcHeight)
{
    TextureResource* resource = texture->GetResource();
    if (resource == nullptr || resource->mLinearBuf == nullptr)
    {
        // Not a streaming texture (no linear scratch). Caller should only invoke
        // UpdatePixels on streaming textures.
        return;
    }
    if (src == nullptr || srcWidth == 0 || srcHeight == 0) return;

    const uint32_t texW = resource->mTexWidth;
    const uint32_t texH = resource->mTexHeight;
    const uint32_t copyW = (srcWidth  < texW) ? srcWidth  : texW;
    const uint32_t copyH = (srcHeight < texH) ? srcHeight : texH;

    // Channel-order swap: callers pass RGBA bytes (stb_image / engine convention)
    // but the 3DS GPU's GPU_RGBA8 expects ABGR byte order in memory (so the LE
    // uint32 read decodes to R high, A low — i.e. components stored "high to
    // low" as RGBA = bytes ABGR low-to-high). GX_DisplayTransfer only tiles,
    // it doesn't swap channels, so we do it here per pixel during the row
    // copy. Source byte 0 (R) -> dst byte 3, src 1 (G) -> dst 2, src 2 (B) ->
    // dst 1, src 3 (A) -> dst 0.
    auto swapRowRgbaToAbgr = [](uint8_t* outAbgr, const uint8_t* inRgba, uint32_t pixels) {
        for (uint32_t i = 0; i < pixels; ++i)
        {
            outAbgr[i * 4 + 0] = inRgba[i * 4 + 3]; // A
            outAbgr[i * 4 + 1] = inRgba[i * 4 + 2]; // B
            outAbgr[i * 4 + 2] = inRgba[i * 4 + 1]; // G
            outAbgr[i * 4 + 3] = inRgba[i * 4 + 0]; // R
        }
    };

    uint8_t* dst = (uint8_t*)resource->mLinearBuf;
    const uint32_t srcStride = srcWidth * 4u;
    const uint32_t dstStride = texW * 4u;
    for (uint32_t y = 0; y < copyH; ++y)
    {
        swapRowRgbaToAbgr(dst + y * dstStride, src + y * srcStride, copyW);
        if (texW > copyW)
        {
            // Right padding stays opaque black: A=0xFF, B=G=R=0.
            uint8_t* padStart = dst + y * dstStride + copyW * 4u;
            for (uint32_t i = 0; i < (texW - copyW); ++i)
            {
                padStart[i * 4 + 0] = 0xFF; // A
                padStart[i * 4 + 1] = 0;    // B
                padStart[i * 4 + 2] = 0;    // G
                padStart[i * 4 + 3] = 0;    // R
            }
        }
    }
    // Bottom pad rows: opaque black.
    if (copyH < texH)
    {
        uint8_t* botStart = dst + copyH * dstStride;
        const uint32_t botPixels = (texH - copyH) * texW;
        for (uint32_t i = 0; i < botPixels; ++i)
        {
            botStart[i * 4 + 0] = 0xFF;
            botStart[i * 4 + 1] = 0;
            botStart[i * 4 + 2] = 0;
            botStart[i * 4 + 3] = 0;
        }
    }

    GSPGPU_FlushDataCache(resource->mLinearBuf, resource->mLinearBufSize);

    // GX_DisplayTransfer wants the buffer-dimension macro; bytes are interpreted
    // per the IN/OUT formats. Output tiled, input linear, no scaling.
    //
    // FLIP_VERT(1) is REQUIRED here: the GPU's tile-storage origin is bottom-
    // left while a linear RGBA8 source from stb_image / video decode is top-
    // down. Without the flag the rendered texture comes out upside down.
    const u32 flags = GX_TRANSFER_FLIP_VERT(1) |
                      GX_TRANSFER_OUT_TILED(1) |
                      GX_TRANSFER_RAW_COPY(0)  |
                      GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                      GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                      GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);

    GX_DisplayTransfer((u32*)resource->mLinearBuf,
                       GX_BUFFER_DIM(texW, texH),
                       (u32*)resource->mTex.data,
                       GX_BUFFER_DIM(texW, texH),
                       flags);
    gspWaitForPPF();
}

// Material
void GFX_CreateMaterialResource(Material* material)
{

}

void GFX_DestroyMaterialResource(Material* material)
{

}

// StaticMesh
void GFX_CreateStaticMeshResource(StaticMesh* staticMesh, bool hasColor, uint32_t numVertices, void* vertices, uint32_t numIndices, IndexType* indices)
{
    StaticMeshResource* resource = staticMesh->GetResource();

    uint32_t vertexSize = hasColor ? sizeof(VertexColor) : sizeof(Vertex);

    resource->mVertexData = linearAlloc(numVertices * vertexSize);
    resource->mIndexData = linearAlloc(numIndices * sizeof(IndexType));

    memcpy(resource->mVertexData, vertices, numVertices * vertexSize);
    memcpy(resource->mIndexData, indices, numIndices * sizeof(IndexType));

    // Flush the data cache so the GPU gets the updated data.
    GSPGPU_FlushDataCache(resource->mVertexData, numVertices * vertexSize);
    GSPGPU_FlushDataCache(resource->mIndexData, numIndices * sizeof(IndexType));

    // TODO: Use VRAM for static mesh vertex/index data
    // This snippet was taken from 
    // https://github.com/XProger/OpenLara/blob/a4eac0afa15bf11c1c62544cd62f50f277fa2a6c/src/gapi/c3d.h
#if 0
    void mmCopy(void *dst, void *src, size_t size) {
        if (mmIsVRAM(dst)) {
            GSPGPU_FlushDataCache(src, size);
            GX_RequestDma((u32*)src, (u32*)dst, size);
            gspWaitForDMA();
        }
        else {
            memcpy(dst, src, size);
            GSPGPU_FlushDataCache(dst, size);
        }
    }
#endif

}

void GFX_DestroyStaticMeshResource(StaticMesh* staticMesh)
{
    StaticMeshResource* resource = staticMesh->GetResource();

    if (resource->mVertexData != nullptr)
    {
        QueueLinearFree(resource->mVertexData);
        resource->mVertexData = nullptr;
    }

    if (resource->mIndexData != nullptr)
    {
        QueueLinearFree(resource->mIndexData);
        resource->mIndexData = nullptr;
    }
}

// SkeletalMesh
void GFX_CreateSkeletalMeshResource(SkeletalMesh* skeletalMesh, uint32_t numVertices, VertexSkinned* vertices, uint32_t numIndices, IndexType* indices)
{
    SkeletalMeshResource* resource = skeletalMesh->GetResource();
    resource->mVertexData = linearAlloc(sizeof(VertexSkinned) * numVertices);
    resource->mIndexData = linearAlloc(numIndices * sizeof(IndexType));

    memcpy(resource->mVertexData, vertices, sizeof(VertexSkinned) * numVertices);
    memcpy(resource->mIndexData, indices, sizeof(IndexType) * numIndices);

    // Flush the data cache so the GPU gets the updated data.
    GSPGPU_FlushDataCache(resource->mVertexData, sizeof(VertexSkinned) * numVertices);
    GSPGPU_FlushDataCache(resource->mIndexData, sizeof(IndexType) * numIndices);
}

void GFX_DestroySkeletalMeshResource(SkeletalMesh* skeletalMesh)
{
    SkeletalMeshResource* resource = skeletalMesh->GetResource();

    if (resource->mVertexData != nullptr)
    {
        QueueLinearFree(resource->mVertexData);
        resource->mVertexData = nullptr;
    }

    if (resource->mIndexData != nullptr)
    {
        QueueLinearFree(resource->mIndexData);
        resource->mIndexData = nullptr;
    }
}

// StaticMeshComp
void GFX_CreateStaticMeshCompResource(StaticMesh3D* staticMeshComp)
{

}

void GFX_DestroyStaticMeshCompResource(StaticMesh3D* staticMeshComp)
{

}

void GFX_UpdateStaticMeshCompResourceColors(StaticMesh3D* staticMeshComp)
{
    StaticMeshCompResource* resource = staticMeshComp->GetResource();

    const std::vector<uint32_t>& instanceColors = staticMeshComp->GetInstanceColors();
    uint32_t colorBufferSize = sizeof(uint32_t) * uint32_t(instanceColors.size());

    if (instanceColors.size() == 0)
    {
        if (resource->mColorVertexData != nullptr)
        {
            QueueLinearFree(resource->mColorVertexData);
            resource->mColorVertexData = nullptr;
        }
    }
    else
    {
        if (resource->mColorVertexData != nullptr)
        {
            QueueLinearFree(resource->mColorVertexData);
            resource->mColorVertexData = nullptr;
        }

        if (resource->mColorVertexData == nullptr)
        {
            resource->mColorVertexData = linearAlloc(colorBufferSize);
            memcpy(resource->mColorVertexData, instanceColors.data(), colorBufferSize);
            GSPGPU_FlushDataCache(resource->mColorVertexData, colorBufferSize);
        }
    }
}

void GFX_DrawStaticMeshComp(StaticMesh3D* staticMeshComp, StaticMesh* meshOverride)
{
    StaticMeshCompResource* meshCompResource = staticMeshComp->GetResource();
    StaticMesh* mesh = meshOverride ? meshOverride : staticMeshComp->GetStaticMesh();

    if (mesh != nullptr)
    {
        bool useBakedLighting = staticMeshComp->HasBakedLighting();
        bool hasInstanceColors = staticMeshComp->HasInstanceColors();
        const void* instanceColors = nullptr;

        if (hasInstanceColors)
        {
            OCT_ASSERT(meshCompResource->mColorVertexData != nullptr);
            instanceColors = meshCompResource->mColorVertexData;
        }

        BindStaticMesh(mesh, instanceColors);

        MaterialLite* material = Material::AsLite(staticMeshComp->GetMaterial());

        if (material == nullptr)
        {
            material = Renderer::Get()->GetDefaultMaterial();
            OCT_ASSERT(material != nullptr);
        }

        bool useVertexColor = hasInstanceColors || mesh->HasVertexColor();

        BindMaterial(material, staticMeshComp, useVertexColor, useBakedLighting);

        // Upload Uniforms
        C3D_Mtx worldMtx;
        C3D_Mtx viewMtx;
        C3D_Mtx worldViewMtx;

        glm::mat4 modelSrc = staticMeshComp->GetRenderTransform();
        glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

        CopyMatrixGlmToC3d(&worldMtx, modelSrc);
        CopyMatrixGlmToC3d(&viewMtx, viewSrc);
        Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

        C3D_Mtx projMtx;
        glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
        memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

        C3D_Mtx normalMtx;
        memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
        Mtx_Inverse(&normalMtx);
        Mtx_Transpose(&normalMtx);

        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mWorldViewMtx, &worldViewMtx);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mNormalMtx, &normalMtx);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mProjMtx, &projMtx);
        UploadWorldMtx(gC3dContext.mStaticMeshLocs.mWorldMtx, worldMtx);

        UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale0, material, 0);
        UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale1, material, 1);
        UploadUvSources(gC3dContext.mStaticMeshLocs.mUvSources, material);

        C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvMaps, material->GetUvMap(0), material->GetUvMap(1), material->GetUvMap(2), 0);

        float colorScale = gC3dContext.mColorScale;
        if (material->GetVertexColorMode() == VertexColorMode::TextureBlend)
        {
            // Texture blending weights should not adhere to color scale because they are directly used for interpolating between textures.
            C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, colorScale, colorScale, colorScale, 1.0f);
        }
        else
        {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);
        }

        // Draw
        C3D_DrawElements(
            GPU_TRIANGLES,
            mesh->GetNumIndices(),
            C3D_UNSIGNED_SHORT,
            mesh->GetResource()->mIndexData);
    }
}

// SkeletalMeshComp
void GFX_CreateSkeletalMeshCompResource(SkeletalMesh3D* skeletalMeshComp)
{

}

void GFX_DestroySkeletalMeshCompResource(SkeletalMesh3D* skeletalMeshComp)
{
    SkeletalMeshCompResource* resource = skeletalMeshComp->GetResource();
    resource->mVertexData.Free();
}

void GFX_ReallocateSkeletalMeshCompVertexBuffer(SkeletalMesh3D* skeletalMeshComp, uint32_t numVertices)
{
    SkeletalMeshCompResource* resource = skeletalMeshComp->GetResource();

    if (GFX_IsCpuSkinningRequired(skeletalMeshComp))
    {
        resource->mVertexData.Free();
        resource->mVertexData.Alloc(numVertices * sizeof(Vertex));
    }
}

void GFX_UpdateSkeletalMeshCompVertexBuffer(SkeletalMesh3D* skeletalMeshComp, const std::vector<Vertex>& skinnedVertices)
{
    SkeletalMeshCompResource* resource = skeletalMeshComp->GetResource();

    if (resource->mVertexData.Get() != nullptr)
    {
        resource->mVertexData.Update(skinnedVertices.data(), skinnedVertices.size() * sizeof(Vertex));
    }
}

void GFX_DrawSkeletalMeshComp(SkeletalMesh3D* skeletalMeshComp)
{
    SkeletalMesh* mesh = skeletalMeshComp->GetSkeletalMesh();

    if (mesh != nullptr)
    {
        // Bind shader program
        bool cpuSkinned = GFX_IsCpuSkinningRequired(skeletalMeshComp);

        int8_t worldViewMtxLoc = -1;
        int8_t normalMtxLoc = -1;
        int8_t projMtxLoc = -1;
        int8_t worldMtxLoc = -1;
        int8_t uvOffsetScaleLoc0 = -1;
        int8_t uvOffsetScaleLoc1 = -1;
        int8_t uvMapsLoc = -1;
        int8_t uvSourcesLoc = -1;

        if (cpuSkinned)
        {
            // Use the static mesh program
            BindVertexShader(ShaderId::StaticMesh);

            // Setup vertex attributes
            C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
            AttrInfo_Init(attrInfo);
            AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
            AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord0
            AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2); // v2=texcoord1
            AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 3); // v3=normal
            AttrInfo_AddFixed(attrInfo, 4); // v4=color
            float defaultColor = 255.0f * gC3dContext.mInvColorScale;
            C3D_FixedAttribSet(4, defaultColor, defaultColor, defaultColor, defaultColor);

            C3D_BufInfo* bufInfo = C3D_GetBufInfo();
            BufInfo_Init(bufInfo);
            BufInfo_Add(bufInfo, skeletalMeshComp->GetResource()->mVertexData.Get(), sizeof(Vertex), 4, 0x3210);

            worldViewMtxLoc = gC3dContext.mStaticMeshLocs.mWorldViewMtx;
            normalMtxLoc = gC3dContext.mStaticMeshLocs.mNormalMtx;
            projMtxLoc = gC3dContext.mStaticMeshLocs.mProjMtx;
            worldMtxLoc = gC3dContext.mStaticMeshLocs.mWorldMtx;
            uvOffsetScaleLoc0 = gC3dContext.mStaticMeshLocs.mUvOffsetScale0;
            uvOffsetScaleLoc1 = gC3dContext.mStaticMeshLocs.mUvOffsetScale1;
            uvMapsLoc = gC3dContext.mStaticMeshLocs.mUvMaps;
            uvSourcesLoc = gC3dContext.mStaticMeshLocs.mUvSources;
        }
        else
        {
            BindVertexShader(ShaderId::SkeletalMesh);

            // Setup vertex attributes
            C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
            AttrInfo_Init(attrInfo);
            AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3);          // v0=position
            AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2);          // v1=texcoord0
            AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2);          // v2=texcoord1
            AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 3);          // v3=normal
            AttrInfo_AddLoader(attrInfo, 4, GPU_UNSIGNED_BYTE, 4);  // v4=boneIndex
            AttrInfo_AddLoader(attrInfo, 5, GPU_FLOAT, 4);          // v5=boneWeight

            C3D_BufInfo* bufInfo = C3D_GetBufInfo();
            BufInfo_Init(bufInfo);
            BufInfo_Add(bufInfo, mesh->GetResource()->mVertexData, sizeof(VertexSkinned), 6, 0x543210);

            // Setup bone uniforms
            for (uint32_t i = 0; i < skeletalMeshComp->GetNumBones(); ++i)
            {
                C3D_Mtx boneMtx;
                glm::mat4 srcMtx = skeletalMeshComp->GetBoneTransform(i);

                CopyMatrixGlmToC3d(&boneMtx, srcMtx);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mSkeletalMeshLocs.mBoneMtx + (i * 4), &boneMtx);
            }

            worldViewMtxLoc = gC3dContext.mSkeletalMeshLocs.mWorldViewMtx;
            normalMtxLoc = gC3dContext.mSkeletalMeshLocs.mNormalMtx;
            projMtxLoc = gC3dContext.mSkeletalMeshLocs.mProjMtx;
            worldMtxLoc = gC3dContext.mSkeletalMeshLocs.mWorldMtx;
            uvOffsetScaleLoc0 = gC3dContext.mSkeletalMeshLocs.mUvOffsetScale0;
            uvOffsetScaleLoc1 = gC3dContext.mSkeletalMeshLocs.mUvOffsetScale1;
            uvMapsLoc = gC3dContext.mSkeletalMeshLocs.mUvMaps;
            uvSourcesLoc = gC3dContext.mSkeletalMeshLocs.mUvSources;
        }

        MaterialLite* defaultMat = Material::AsLite(skeletalMeshComp->GetMaterial());

        if (defaultMat == nullptr)
        {
            defaultMat = Renderer::Get()->GetDefaultMaterial();
            OCT_ASSERT(defaultMat != nullptr);
        }

        // Compute matrices once (same for every section).
        C3D_Mtx worldMtx;
        C3D_Mtx viewMtx;
        C3D_Mtx worldViewMtx;

        glm::mat4 modelSrc = skeletalMeshComp->GetRenderTransform();
        glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

        CopyMatrixGlmToC3d(&worldMtx, modelSrc);
        CopyMatrixGlmToC3d(&viewMtx, viewSrc);
        Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

        C3D_Mtx projMtx;
        glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
        memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

        C3D_Mtx normalMtx;
        memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
        Mtx_Inverse(&normalMtx);
        Mtx_Transpose(&normalMtx);

        // One draw per section so each can bind its own material. Per-section
        // state setup MUST mirror the original single-draw ordering exactly:
        // BindMaterial first, THEN matrix/UV/color-scale uniforms, THEN draw.
        // Swapping that order leaves the first section's draw on stale state
        // (only the second section onwards inherits a fully-applied material).
        // Legacy meshes have a single default section spanning the full range.
        const uint32_t numSections = mesh->GetNumSections();
        const uint32_t sectionCount = numSections > 0 ? numSections : 1;
        const uint16_t* indexBase = (const uint16_t*)mesh->GetResource()->mIndexData;

        for (uint32_t s = 0; s < sectionCount; ++s)
        {
            uint32_t firstIndex = 0;
            uint32_t indexCount = mesh->GetNumIndices();

            if (numSections > 0)
            {
                const SkeletalMeshSection& section = mesh->GetSection(s);
                if (section.mIndexCount == 0)
                {
                    continue;
                }
                firstIndex = section.mFirstIndex;
                indexCount = section.mIndexCount;
            }

            MaterialLite* material = Material::AsLite(skeletalMeshComp->GetMaterialSlot(s));
            if (material == nullptr)
            {
                material = defaultMat;
            }

            BindMaterial(material, skeletalMeshComp, false, false);

            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, worldViewMtxLoc, &worldViewMtx);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, normalMtxLoc, &normalMtx);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, projMtxLoc, &projMtx);
            UploadWorldMtx(worldMtxLoc, worldMtx);

            UploadUvOffsetScale(uvOffsetScaleLoc0, material, 0);
            UploadUvOffsetScale(uvOffsetScaleLoc1, material, 1);
            UploadUvSources(uvSourcesLoc, material);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, uvMapsLoc, material->GetUvMap(0), material->GetUvMap(1), material->GetUvMap(2), 0);

            if (cpuSkinned)
            {
                C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);
            }
            else
            {
                float invColorScale = gC3dContext.mInvColorScale;
                C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mSkeletalMeshLocs.mUniformColor, invColorScale, invColorScale, invColorScale, invColorScale);
            }

            C3D_DrawElements(
                GPU_TRIANGLES,
                indexCount,
                C3D_UNSIGNED_SHORT,
                indexBase + firstIndex);
        }
    }
}

bool GFX_IsCpuSkinningRequired(SkeletalMesh3D* skeletalMeshComp)
{
    if (skeletalMeshComp->GetSkeletalMesh() == nullptr)
    {
        return false;
    }
    else
    {
        return skeletalMeshComp->GetSkeletalMesh()->GetNumBones() > MAX_GPU_BONES;
    }
}

// ShadowMeshComp
void GFX_DrawShadowMeshComp(ShadowMesh3D* shadowMeshComp)
{
    StaticMesh* mesh = shadowMeshComp->GetStaticMesh();

    if (mesh != nullptr)
    {
        BindStaticMesh(mesh, nullptr);

        // Upload Uniforms
        C3D_Mtx worldMtx;
        C3D_Mtx viewMtx;
        C3D_Mtx worldViewMtx;

        glm::mat4 modelSrc = shadowMeshComp->GetRenderTransform();
        glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

        CopyMatrixGlmToC3d(&worldMtx, modelSrc);
        CopyMatrixGlmToC3d(&viewMtx, viewSrc);
        Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

        C3D_Mtx projMtx;
        glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
        memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

        C3D_Mtx normalMtx;
        memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
        Mtx_Inverse(&normalMtx);
        Mtx_Transpose(&normalMtx);

        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mWorldViewMtx, &worldViewMtx);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mNormalMtx, &normalMtx);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mProjMtx, &projMtx);

        C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvOffsetScale0, 0.0f, 0.0f, 1.0f, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvOffsetScale1, 0.0f, 0.0f, 1.0f, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);

        ResetTexEnv();
        ResetLightingEnv();

        glm::vec4 shadowColor = gC3dContext.mWorld->GetShadowColor();

        shadowColor = glm::clamp(shadowColor, 0.0f, 1.0f);
        uint8_t matColor4[4] =
        {
            uint8_t(shadowColor.r * 255.0f),
            uint8_t(shadowColor.g * 255.0f),
            uint8_t(shadowColor.b * 255.0f),
            uint8_t(shadowColor.a * 255.0f)
        };

        // Shading, render pure shadow color.
        C3D_TexEnv* env = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env);
        C3D_TexEnvColor(env, *reinterpret_cast<uint32_t*>(matColor4));
        C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
        C3D_TexEnvScale(env, C3D_Both, gC3dContext.mColorScaleEnum);

        C3D_AlphaTest(false, GPU_ALWAYS, 0);

        // (1) Back faces. Reverse depth test. Write shadow opacity in alpha.
        C3D_DepthTest(true, GPU_LEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_ONE, GPU_ONE, GPU_ZERO);
        C3D_CullFace(GPU_CULL_FRONT_CCW);
        C3D_DrawElements(GPU_TRIANGLES, mesh->GetNumIndices(), C3D_UNSIGNED_SHORT, mesh->GetResource()->mIndexData);

        // (2) Front faces. Normal depth test. Blend shadow color based on framebuffer alpha.
        C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_DST_ALPHA, GPU_ONE_MINUS_DST_ALPHA, GPU_ZERO, GPU_ONE);
        C3D_CullFace(GPU_CULL_BACK_CCW);
        C3D_DrawElements(GPU_TRIANGLES, mesh->GetNumIndices(), C3D_UNSIGNED_SHORT, mesh->GetResource()->mIndexData);

        // (3) Clear faces. Normal depth test.
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_ONE, GPU_ZERO, GPU_ZERO);
        C3D_CullFace(GPU_CULL_BACK_CCW);
        C3D_DrawElements(GPU_TRIANGLES, mesh->GetNumIndices(), C3D_UNSIGNED_SHORT, mesh->GetResource()->mIndexData);

        gC3dContext.mLastBoundMaterial = nullptr;
    }
}

// InstancedMeshComp
void GFX_DrawInstancedMeshComp(InstancedMesh3D* instancedMeshComp)
{

}

// TextMeshComp
void GFX_CreateTextMeshCompResource(TextMesh3D* textMeshComp)
{

}

void GFX_DestroyTextMeshCompResource(TextMesh3D* textMeshComp)
{

}

void GFX_UpdateTextMeshCompVertexBuffer(TextMesh3D* textMeshComp, const std::vector<Vertex>& vertices)
{
    if (vertices.size() == 0 ||
        textMeshComp->GetNumVisibleCharacters() == 0)
    {
        return;
    }

    TextMeshCompResource* resource = textMeshComp->GetResource();

    uint32_t numVertices = uint32_t(textMeshComp->GetNumVisibleCharacters() * 6);
    OCT_ASSERT(numVertices % 6 == 0);
    OCT_ASSERT(numVertices <= vertices.size());

    size_t newBufferSize = numVertices * sizeof(Vertex);

    if (resource->mVertexData.GetSize() < newBufferSize)
    {
        resource->mVertexData.Free();
        resource->mVertexData.Alloc(newBufferSize);
    }

    resource->mVertexData.Update(vertices.data(), numVertices * sizeof(Vertex));

    // Flush the data cache so the GPU gets the updated data.
    GSPGPU_FlushDataCache(resource->mVertexData.Get(), numVertices * sizeof(Vertex));
}

void GFX_DrawTextMeshComp(TextMesh3D* textMeshComp)
{
    if (textMeshComp->GetNumVisibleCharacters() == 0)
        return;

    TextMeshCompResource* resource = textMeshComp->GetResource();

    uint32_t numChars = (uint32_t)textMeshComp->GetNumVisibleCharacters();
    uint32_t numVertices = numChars * 6;

    // Bind shader program
    BindVertexShader(ShaderId::StaticMesh);

    // Setup vertex attributes
    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord0
    AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2); // v2=texcoord1
    AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 3); // v3=normal
    AttrInfo_AddFixed(attrInfo, 4); // v4=color
    float defaultColor = gC3dContext.mInvColorScale * 255.0f;
    C3D_FixedAttribSet(4, defaultColor, defaultColor, defaultColor, defaultColor);

    // Setup vertex buffer state
    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(Vertex), 4, 0x3210);

    MaterialLite* material = Material::AsLite(textMeshComp->GetMaterial());

    if (material == nullptr)
    {
        material = Renderer::Get()->GetDefaultMaterial();
        OCT_ASSERT(material != nullptr);
    }

    BindMaterial(material, textMeshComp, false, false);

    // Upload Uniforms
    C3D_Mtx worldMtx;
    C3D_Mtx viewMtx;
    C3D_Mtx worldViewMtx;

    glm::mat4 modelSrc = textMeshComp->GetRenderTransform();
    glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

    CopyMatrixGlmToC3d(&worldMtx, modelSrc);
    CopyMatrixGlmToC3d(&viewMtx, viewSrc);
    Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

    C3D_Mtx projMtx;
    glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
    memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

    C3D_Mtx normalMtx;
    memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
    Mtx_Inverse(&normalMtx);
    Mtx_Transpose(&normalMtx);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mWorldViewMtx, &worldViewMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mNormalMtx, &normalMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mProjMtx, &projMtx);
    UploadWorldMtx(gC3dContext.mStaticMeshLocs.mWorldMtx, worldMtx);

    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale0, material, 0);
    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale1, material, 1);
    UploadUvSources(gC3dContext.mStaticMeshLocs.mUvSources, material);

    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvMaps, material->GetUvMap(0), material->GetUvMap(1), material->GetUvMap(2), 0);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);

    // Draw
    C3D_DrawArrays(GPU_TRIANGLES, 0, numVertices);
}

// Voxel3D
void GFX_CreateVoxel3DResource(Voxel3D* voxel)
{
    // DoubleBuffers are allocated on first update
}

void GFX_DestroyVoxel3DResource(Voxel3D* voxel)
{
    Voxel3DResource* resource = voxel->GetResource();
    resource->mVertexData.Free();
    resource->mIndexData.Free();
}

void GFX_UpdateVoxel3DResource(Voxel3D* voxel, const std::vector<VertexColor>& vertices, const std::vector<IndexType>& indices)
{
    if (vertices.size() == 0 || indices.size() == 0)
        return;

    Voxel3DResource* resource = voxel->GetResource();

    uint32_t numVertices = uint32_t(vertices.size());
    uint32_t numIndices = uint32_t(indices.size());

    size_t vertexBufferSize = numVertices * sizeof(VertexColor);
    size_t indexBufferSize = numIndices * sizeof(IndexType);

    // Reallocate if buffers are too small
    if (resource->mVertexData.GetSize() < vertexBufferSize)
    {
        resource->mVertexData.Free();
        resource->mVertexData.Alloc(vertexBufferSize);
    }

    if (resource->mIndexData.GetSize() < indexBufferSize)
    {
        resource->mIndexData.Free();
        resource->mIndexData.Alloc(indexBufferSize);
    }

    // Update buffer data
    resource->mVertexData.Update(vertices.data(), vertexBufferSize);
    resource->mIndexData.Update(indices.data(), indexBufferSize);

    // Flush the data cache so the GPU gets the updated data
    GSPGPU_FlushDataCache(resource->mVertexData.Get(), vertexBufferSize);
    GSPGPU_FlushDataCache(resource->mIndexData.Get(), indexBufferSize);
}

void GFX_DrawVoxel3D(Voxel3D* voxel)
{
    uint32_t numIndices = voxel->GetNumIndices();
    if (numIndices == 0)
        return;

    Voxel3DResource* resource = voxel->GetResource();

    // Bind shader program
    BindVertexShader(ShaderId::StaticMesh);

    // Setup vertex attributes for VertexColor format
    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3);         // v0=position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2);         // v1=texcoord0
    AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2);         // v2=texcoord1
    AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 3);         // v3=normal
    AttrInfo_AddLoader(attrInfo, 4, GPU_UNSIGNED_BYTE, 4); // v4=color

    // Setup vertex buffer state
    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(VertexColor), 5, 0x43210);

    // Bind material
    MaterialLite* material = Material::AsLite(voxel->GetMaterial());
    if (material == nullptr)
    {
        material = Renderer::Get()->GetDefaultMaterial();
        OCT_ASSERT(material != nullptr);
    }

    // Force full material and lighting setup for Voxel3D
    // This ensures TEV units and light environment are properly configured
    gC3dContext.mLastBoundMaterial = nullptr;
    gC3dContext.mLightEnv.mLightingChannels = 0;  // Force lighting reconfiguration

    BindMaterial(material, voxel, true, false);

    // Upload Uniforms
    C3D_Mtx worldMtx;
    C3D_Mtx viewMtx;
    C3D_Mtx worldViewMtx;

    glm::mat4 modelSrc = voxel->GetRenderTransform();
    glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

    CopyMatrixGlmToC3d(&worldMtx, modelSrc);
    CopyMatrixGlmToC3d(&viewMtx, viewSrc);
    Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

    C3D_Mtx projMtx;
    glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
    memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

    C3D_Mtx normalMtx;
    memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
    Mtx_Inverse(&normalMtx);
    Mtx_Transpose(&normalMtx);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mWorldViewMtx, &worldViewMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mNormalMtx, &normalMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mProjMtx, &projMtx);
    UploadWorldMtx(gC3dContext.mStaticMeshLocs.mWorldMtx, worldMtx);

    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale0, material, 0);
    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale1, material, 1);
    UploadUvSources(gC3dContext.mStaticMeshLocs.mUvSources, material);

    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvMaps, material->GetUvMap(0), material->GetUvMap(1), material->GetUvMap(2), 0);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);

    // Draw with indexed rendering
    C3D_DrawElements(
        GPU_TRIANGLES,
        numIndices,
        C3D_UNSIGNED_SHORT,
        resource->mIndexData.Get());
}

// Terrain3D — same VertexColor pipeline as Voxel3D
void GFX_CreateTerrain3DResource(Terrain3D* terrain)
{
    // DoubleBuffers are allocated on first update
}

void GFX_DestroyTerrain3DResource(Terrain3D* terrain)
{
    Terrain3DResource* resource = terrain->GetResource();
    resource->mVertexData.Free();
    resource->mIndexData.Free();
}

void GFX_UpdateTerrain3DResource(Terrain3D* terrain, const std::vector<VertexColor>& vertices, const std::vector<IndexType>& indices)
{
    if (vertices.size() == 0 || indices.size() == 0)
        return;

    Terrain3DResource* resource = terrain->GetResource();

    uint32_t numVertices = uint32_t(vertices.size());
    uint32_t numIndices = uint32_t(indices.size());

    size_t vertexBufferSize = numVertices * sizeof(VertexColor);
    size_t indexBufferSize = numIndices * sizeof(IndexType);

    if (resource->mVertexData.GetSize() < vertexBufferSize)
    {
        resource->mVertexData.Free();
        resource->mVertexData.Alloc(vertexBufferSize);
    }

    if (resource->mIndexData.GetSize() < indexBufferSize)
    {
        resource->mIndexData.Free();
        resource->mIndexData.Alloc(indexBufferSize);
    }

    resource->mVertexData.Update(vertices.data(), vertexBufferSize);
    resource->mIndexData.Update(indices.data(), indexBufferSize);

    GSPGPU_FlushDataCache(resource->mVertexData.Get(), vertexBufferSize);
    GSPGPU_FlushDataCache(resource->mIndexData.Get(), indexBufferSize);
}

void GFX_DrawTerrain3D(Terrain3D* terrain)
{
    uint32_t numIndices = terrain->GetNumIndices();
    if (numIndices == 0)
        return;

    Terrain3DResource* resource = terrain->GetResource();

    BindVertexShader(ShaderId::StaticMesh);

    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3);         // v0=position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2);         // v1=texcoord0
    AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2);         // v2=texcoord1
    AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 3);         // v3=normal
    AttrInfo_AddLoader(attrInfo, 4, GPU_UNSIGNED_BYTE, 4); // v4=color

    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(VertexColor), 5, 0x43210);

    MaterialLite* material = Material::AsLite(terrain->GetMaterial());
    if (material == nullptr)
    {
        material = Renderer::Get()->GetDefaultMaterial();
        OCT_ASSERT(material != nullptr);
    }

    gC3dContext.mLastBoundMaterial = nullptr;
    gC3dContext.mLightEnv.mLightingChannels = 0;

    BindMaterial(material, terrain, true, false);

    C3D_Mtx worldMtx;
    C3D_Mtx viewMtx;
    C3D_Mtx worldViewMtx;

    glm::mat4 modelSrc = terrain->GetRenderTransform();
    glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

    CopyMatrixGlmToC3d(&worldMtx, modelSrc);
    CopyMatrixGlmToC3d(&viewMtx, viewSrc);
    Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

    C3D_Mtx projMtx;
    glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
    memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

    C3D_Mtx normalMtx;
    memcpy(&normalMtx, &worldViewMtx, sizeof(float) * 4 * 4);
    Mtx_Inverse(&normalMtx);
    Mtx_Transpose(&normalMtx);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mWorldViewMtx, &worldViewMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mNormalMtx, &normalMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mProjMtx, &projMtx);
    UploadWorldMtx(gC3dContext.mStaticMeshLocs.mWorldMtx, worldMtx);

    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale0, material, 0);
    UploadUvOffsetScale(gC3dContext.mStaticMeshLocs.mUvOffsetScale1, material, 1);
    UploadUvSources(gC3dContext.mStaticMeshLocs.mUvSources, material);

    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mUvMaps, material->GetUvMap(0), material->GetUvMap(1), material->GetUvMap(2), 0);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, gC3dContext.mStaticMeshLocs.mColorMult, 1.0f, 1.0f, 1.0f, 1.0f);

    C3D_DrawElements(
        GPU_TRIANGLES,
        numIndices,
        C3D_UNSIGNED_SHORT,
        resource->mIndexData.Get());
}

// TileMap2D — Phase 1 stubs. The XY-plane render path will land in a later
// phase that's tuned for the C3D fixed-function pipeline.
void GFX_CreateTileMap2DResource(TileMap2D* tileMap)
{
}

void GFX_DestroyTileMap2DResource(TileMap2D* tileMap)
{
}

void GFX_UpdateTileMap2DResource(TileMap2D* tileMap, const std::vector<VertexColor>& vertices, const std::vector<IndexType>& indices)
{
}

void GFX_DrawTileMap2D(TileMap2D* tileMap)
{
}

// ParticleComp
void GFX_CreateParticleCompResource(Particle3D* particleComp)
{

}

void GFX_DestroyParticleCompResource(Particle3D* particleComp)
{
    ParticleCompResource* resource = particleComp->GetResource();

    resource->mVertexData.Free();
    resource->mIndexData.Free();
}

void GFX_UpdateParticleCompVertexBuffer(Particle3D* particleComp, const std::vector<VertexParticle>& vertices)
{
    if (vertices.size() == 0)
        return;

    ParticleCompResource* resource = particleComp->GetResource();

    uint32_t numVertices = uint32_t(vertices.size());
    OCT_ASSERT(numVertices % 4 == 0);
    uint32_t numIndices = (3 * numVertices) / 2; // 6 indices per 4 vertices

    uint32_t vertexCapacity = uint32_t(vertices.capacity());
    OCT_ASSERT(vertexCapacity % 4 == 0);
    uint32_t indexCapacity = (3 * vertexCapacity) / 2; // 6 indices per 4 vertices

    if (resource->mNumVerticesAllocated < vertexCapacity)
    {
        resource->mVertexData.Free();
        resource->mIndexData.Free();

        resource->mVertexData.Alloc(vertexCapacity * sizeof(VertexParticle));
        resource->mIndexData.Alloc(indexCapacity * sizeof(IndexType));

        resource->mNumVerticesAllocated = vertexCapacity;
    }

    IndexType* indices = (IndexType*)resource->mIndexData.Get();
    uint32_t i = 0;
    uint32_t v = 0;

    while (v < numVertices)
    {
        // First Triangle (upper left)
        indices[i + 0] = v + 0;
        indices[i + 1] = v + 1;
        indices[i + 2] = v + 2;

        // Second Triangle (bottom right)
        indices[i + 3] = v + 2;
        indices[i + 4] = v + 1;
        indices[i + 5] = v + 3;

        v += 4;
        i += 6;
    }

    resource->mVertexData.Update(vertices.data(), numVertices * sizeof(VertexParticle));

    // Flush the data cache so the GPU gets the updated data.
    //resource->mIndexData.Update(indices, numIndices * sizeof(IndexType));
    GSPGPU_FlushDataCache(resource->mIndexData.Get(), numIndices * sizeof(IndexType));
}

void GFX_DrawParticleComp(Particle3D* particleComp)
{
    if (particleComp->GetNumParticles() > 0)
    {
        const std::vector<VertexParticle>& vertices = particleComp->GetVertices();
        uint32_t numVertices = (uint32_t)vertices.size();

        BindVertexShader(ShaderId::Particle);

        // Setup vertex attributes
        C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
        AttrInfo_Init(attrInfo);
        AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0=position
        AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord0
        AttrInfo_AddLoader(attrInfo, 2, GPU_UNSIGNED_BYTE, 4); // v2=color

        // Setup vertex buffer state
        C3D_BufInfo* bufInfo = C3D_GetBufInfo();
        BufInfo_Init(bufInfo);
        BufInfo_Add(bufInfo, particleComp->GetResource()->mVertexData.Get(), sizeof(VertexParticle), 3, 0x210);

        // TODO: Do we need to flush the cache??
        // Maybe only if vertex data is stored in VRAM?
        //DCFlushRange((void*)vertices.data(), numVertices * sizeof(VertexParticle));
        //GX_InvVtxCache();

        MaterialLite* material = Material::AsLite(particleComp->GetMaterial());

        if (material == nullptr)
        {
            material = Renderer::Get()->GetDefaultMaterial();
            OCT_ASSERT(material != nullptr);
        }

        BindMaterial(material, particleComp, true, false);

        // Upload Uniforms
        C3D_Mtx worldMtx;
        C3D_Mtx viewMtx;
        C3D_Mtx worldViewMtx;

        glm::mat4 modelSrc = particleComp->GetUseLocalSpace() ? particleComp->GetTransform() : glm::mat4(1);
        glm::mat4 viewSrc = gC3dContext.mWorld->GetActiveCamera()->GetViewMatrix();

        CopyMatrixGlmToC3d(&worldMtx, modelSrc);
        CopyMatrixGlmToC3d(&viewMtx, viewSrc);
        Mtx_Multiply(&worldViewMtx, &viewMtx, &worldMtx);

        C3D_Mtx projMtx;
        glm::mat4 projSrc = gC3dContext.mWorld->GetActiveCamera()->GetProjectionMatrix();
        memcpy(&projMtx, &projSrc, sizeof(float) * 4 * 4);

        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mParticleLocs.mWorldViewMtx, &worldViewMtx);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mParticleLocs.mProjMtx, &projMtx);

        UploadUvOffsetScale(gC3dContext.mParticleLocs.mUvOffsetScale, material, 0);

        // Draw
        uint32_t numParticles = particleComp->GetNumParticles();
        OCT_ASSERT(numParticles * 4 == numVertices);

        C3D_DrawElements(
            GPU_TRIANGLES,
            numParticles * 6,
            C3D_UNSIGNED_SHORT,
            particleComp->GetResource()->mIndexData.Get());
    }
}

// Quad
void GFX_CreateQuadResource(Quad* quad)
{
    QuadResource* resource = quad->GetResource();

    resource->mVertexData.Alloc(Quad::kMaxQuadVertices * sizeof(VertexUI), quad->GetVertices());
}

void GFX_DestroyQuadResource(Quad* quad)
{
    QuadResource* resource = quad->GetResource();
    resource->mVertexData.Free();
}

void GFX_UpdateQuadResourceVertexData(Quad* quad)
{
    QuadResource* resource = quad->GetResource();
    resource->mVertexData.Update(quad->GetVertices(), quad->GetNumVertices() * sizeof(VertexUI));
}

void GFX_DrawQuad(Quad* quad)
{
    ResetTexEnv();
    ResetLightingEnv();

    QuadResource* resource = quad->GetResource();
    Texture* texture = quad->GetTexture() ? quad->GetTexture() : Renderer::Get()->mWhiteTexture.Get<Texture>();

    // Bind shader program
    BindVertexShader(ShaderId::Quad);

    // Setup vertex attributes
    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 2); // v0=position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord0
    AttrInfo_AddLoader(attrInfo, 2, GPU_UNSIGNED_BYTE, 4); // v2=color

    // Setup vertex buffer state
    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(VertexUI), 3, 0x210);

    // Setup Texture Environment
    // TEV 0 = Texture sample + vertex color modulation
    C3D_TexBind(0, &texture->GetResource()->mTex);
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    // TEV 1 = Constant color modulation
    env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    glm::vec4 uniColor = glm::clamp(quad->GetColor(), 0.0f, 1.0f);
    uint8_t uniColor4[4] =
    {
        uint8_t(uniColor.r * 255.0f),
        uint8_t(uniColor.g * 255.0f),
        uint8_t(uniColor.b * 255.0f),
        uint8_t(uniColor.a * 255.0f)
    };
    C3D_TexEnvColor(env, *reinterpret_cast<uint32_t*>(uniColor4));

    // Setup Light Environment

    // Upload Uniforms
    C3D_Mtx modelViewMtx;
    Mtx_Identity(&modelViewMtx);
    ApplyWidgetRotation(modelViewMtx, quad);
    C3D_Mtx projMtx;
    glm::vec2 ires = Renderer::Get()->GetScreenResolution(gC3dContext.mCurrentScreen);
    Mtx_OrthoTilt(&projMtx, 0.0, ires.x, ires.y, 0.0f, -1.0, 1.0, false);
    C3D_Mtx mvpMtx;
    Mtx_Multiply(&mvpMtx, &projMtx, &modelViewMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mQuadLocs.mProjMtx, &mvpMtx);

    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

    // Draw
    C3D_DrawArrays(GPU_TRIANGLE_FAN, 0, quad->GetNumVertices());
}

// Quad Border
void GFX_CreateQuadBorderResource(Quad* quad)
{
    QuadResource* resource = quad->GetBorderResource();
    resource->mVertexData.Alloc(Quad::kMaxQuadVertices * sizeof(VertexUI), quad->GetBorderVertices());
}

void GFX_DestroyQuadBorderResource(Quad* quad)
{
    QuadResource* resource = quad->GetBorderResource();
    resource->mVertexData.Free();
}

void GFX_UpdateQuadBorderResourceVertexData(Quad* quad)
{
    QuadResource* resource = quad->GetBorderResource();
    resource->mVertexData.Update(quad->GetBorderVertices(), quad->GetBorderNumVertices() * sizeof(VertexUI));
}

void GFX_DrawQuadBorder(Quad* quad)
{
    ResetTexEnv();
    ResetLightingEnv();

    QuadResource* resource = quad->GetBorderResource();
    Texture* texture = Renderer::Get()->mWhiteTexture.Get<Texture>();

    BindVertexShader(ShaderId::Quad);

    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attrInfo, 2, GPU_UNSIGNED_BYTE, 4);

    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(VertexUI), 3, 0x210);

    C3D_TexBind(0, &texture->GetResource()->mTex);
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    glm::vec4 borderColor = glm::clamp(quad->GetBorderColor(), 0.0f, 1.0f);
    uint8_t borderColor4[4] =
    {
        uint8_t(borderColor.r * 255.0f),
        uint8_t(borderColor.g * 255.0f),
        uint8_t(borderColor.b * 255.0f),
        uint8_t(borderColor.a * 255.0f)
    };
    C3D_TexEnvColor(env, *reinterpret_cast<uint32_t*>(borderColor4));

    C3D_Mtx modelViewMtx;
    Mtx_Identity(&modelViewMtx);
    ApplyWidgetRotation(modelViewMtx, quad);
    C3D_Mtx projMtx;
    glm::vec2 ires = Renderer::Get()->GetScreenResolution(gC3dContext.mCurrentScreen);
    Mtx_OrthoTilt(&projMtx, 0.0, ires.x, ires.y, 0.0f, -1.0, 1.0, false);
    C3D_Mtx mvpMtx;
    Mtx_Multiply(&mvpMtx, &projMtx, &modelViewMtx);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mQuadLocs.mProjMtx, &mvpMtx);

    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

    C3D_DrawArrays(GPU_TRIANGLE_FAN, 0, quad->GetBorderNumVertices());
}

// Text
void GFX_CreateTextResource(Text* text)
{
    GFX_UpdateTextResourceVertexData(text);
}

void GFX_DestroyTextResource(Text* text)
{
    TextResource* resource = text->GetResource();
    resource->mVertexData.Free();
    resource->mNumBufferCharsAllocated = 0;
}

void GFX_UpdateTextResourceUniformData(Text* text)
{

}

void GFX_UpdateTextResourceVertexData(Text* text)
{
    TextResource* resource = text->GetResource();

    uint32_t numCharsAllocated = text->GetNumCharactersAllocated();
    if (resource->mNumBufferCharsAllocated < numCharsAllocated)
    {
        resource->mVertexData.Free();

        if (text->GetText().size() > 0 && text->GetNumCharactersAllocated() > 0)
        {
            resource->mVertexData.Alloc(text->GetNumCharactersAllocated() * TEXT_VERTS_PER_CHAR * sizeof(VertexUI));
            resource->mNumBufferCharsAllocated = text->GetNumCharactersAllocated();
        }
    }

    if (resource->mVertexData.Get() != nullptr && 
        text->GetNumVisibleCharacters() > 0 &&
        resource->mNumBufferCharsAllocated > 0)
    {
        // Copy over the data
        resource->mVertexData.Update(text->GetVertices(), sizeof(VertexUI) * TEXT_VERTS_PER_CHAR * resource->mNumBufferCharsAllocated);
    }
}

void GFX_DrawText(Text* text)
{
    uint32_t numVisibleChars = text->GetNumVisibleCharacters();

    if (numVisibleChars == 0)
        return;

    ResetTexEnv();
    ResetLightingEnv();

    TextResource* resource = text->GetResource();

    Rect rect = text->GetRect();
    glm::vec2 justOff = text->GetJustifiedOffset();
    Font* font = text->GetFont();

    // Bind shader program
    BindVertexShader(ShaderId::Text);

    // Setup vertex attributes
    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 2); // v0=position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 2); // v1=texcoord0
    AttrInfo_AddLoader(attrInfo, 2, GPU_UNSIGNED_BYTE, 4); // v1=color

    // Setup vertex buffer state
    C3D_BufInfo* bufInfo = C3D_GetBufInfo();
    BufInfo_Init(bufInfo);
    BufInfo_Add(bufInfo, resource->mVertexData.Get(), sizeof(VertexUI), 3, 0x210);

    // Setup Texture Environment
    // TEV 0 = Font texture + vertex color modulation
    C3D_TexBind(0, &font->GetTexture()->GetResource()->mTex);
    C3D_TexEnv* env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR);
    C3D_TexEnvOpAlpha(env, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA);

    // TEV 1 = Constant color modulation
    env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    glm::vec4 uniColor = glm::clamp(text->GetColor(), 0.0f, 1.0f);
    uint8_t uniColor4[4] =
    {
        uint8_t(uniColor.r * 255.0f),
        uint8_t(uniColor.g * 255.0f),
        uint8_t(uniColor.b * 255.0f),
        uint8_t(uniColor.a * 255.0f)
    };
    C3D_TexEnvColor(env, *reinterpret_cast<uint32_t*>(uniColor4));

    // Setup Light Environment

    // Upload Uniforms
    C3D_Mtx worldViewMtx;
    glm::vec2 translation = glm::vec2(rect.mX + justOff.x, rect.mY + justOff.y);
    int32_t fontSize = font ? font->GetSize() : 32;
    float textScale = text->GetScaledTextSize() / fontSize;

    Mtx_Identity(&worldViewMtx);
    Mtx_Scale(&worldViewMtx, textScale, textScale, 1.0f);
    Mtx_Translate(&worldViewMtx, translation.x, translation.y, 0.0f, false);
    ApplyWidgetRotation(worldViewMtx, text);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mTextLocs.mWorldViewMtx, &worldViewMtx);

    C3D_Mtx projMtx;
    glm::vec2 ires = Renderer::Get()->GetScreenResolution(gC3dContext.mCurrentScreen);
    Mtx_OrthoTilt(&projMtx, 0.0, ires.x, ires.y, 0.0f, -1.0, 1.0, false);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, gC3dContext.mTextLocs.mProjMtx, &projMtx);

    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

    // Draw
    C3D_DrawArrays(GPU_TRIANGLES, 0, 6 * numVisibleChars);
}

// Poly
void GFX_CreatePolyResource(Poly* poly)
{

}

void GFX_DestroyPolyResource(Poly* poly)
{

}

void GFX_UpdatePolyResourceUniformData(Poly* poly)
{

}

void GFX_UpdatePolyResourceVertexData(Poly* poly)
{

}

void GFX_DrawPoly(Poly* poly)
{

}

void GFX_DrawStaticMesh(StaticMesh* mesh, Material* material, const glm::mat4& transform, glm::vec4 color)
{
    // TODO: For debug drawing
}

void GFX_RenderPostProcessPasses()
{

}

#endif