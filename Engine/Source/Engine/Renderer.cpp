#include "Renderer.h"
#include "AssetManager.h"
#include "Utilities.h"
#include "Engine.h"
#include "Profiler.h"
#include "Constants.h"
#include "Nodes/Widgets/Widget.h"
#include "Nodes/Widgets/Console.h"
#include "Nodes/Widgets/StatsOverlay.h"
#include "Assets/Font.h"
#include "Nodes/3D/PointLight3d.h"
#include "Nodes/3D/SpotLight3d.h"
#include "Nodes/3D/DirectionalLight3d.h"
#include "Nodes/3D/Primitive3d.h"
#include "Nodes/3D/Particle3d.h"
#include "Nodes/3D/SkeletalMesh3d.h"
#include "Nodes/3D/ShadowMesh3d.h"
#include "Nodes/3D/Spline3d.h"
#include "CameraFrustum.h"
#include "OcclusionData.h"
#include "Gizmos.h"
#include "Log.h"
#include "Line.h"
#include "Maths.h"
#include "InputDevices.h"

#include "Graphics/Graphics.h"
#include "Graphics/GraphicsConstants.h"

#if EDITOR
#include "EditorState.h"
#include "Viewport2d.h"
#include "PaintManager.h"
#include "SecondScreenPreview/SecondScreenPreview.h"
#include "GamePreview/GamePreview.h"
#include "ControllerServer/EditorScreenshot.h"
#include "AnimationBrowser/AnimationBrowser.h"
#include "EditorExtras.h"
#include "BoneMaskEditor/BoneMaskEditor.h"
#endif

// TEMPORARY!
#if API_VULKAN
#include "Graphics/Vulkan/VulkanContext.h"
#include "Graphics/Vulkan/VulkanUtils.h"
#include "Graphics/Vulkan/PostProcessChain.h"
#endif

#include "Assertion.h"
#include <stdlib.h>
#include <stdio.h>
#include <vector>
#include <set>
#include <fstream>
#include <algorithm>
#if !PLATFORM_MAC
#include <malloc.h>
#endif
#include <stdlib.h>

#include <btBulletDynamicsCommon.h>

#include <chrono>

#undef min
#undef max

using namespace std;
using namespace std::chrono;

Renderer* Renderer::sInstance = nullptr;

void Renderer::Create()
{
    Destroy();

    sInstance = new Renderer();
}

void Renderer::Destroy()
{
    if (sInstance != nullptr)
    {
        delete sInstance;
        sInstance = nullptr;
    }
}

Renderer* Renderer::Get()
{
    return sInstance;
}

Renderer::~Renderer()
{
    if (mConsoleWidget != nullptr)
    {
        mConsoleWidget->Destroy();
        mConsoleWidget = nullptr;
    }

    if (mStatsWidget != nullptr)
    {
        mStatsWidget->Destroy();
        mStatsWidget = nullptr;
    }
}

void Renderer::Initialize()
{
    SCOPED_STAT("Renderer::Initialize")

    LoadDefaultTextures();
    LoadDefaultMaterials();
    LoadDefaultMeshes();
    LoadDefaultFonts();

#if CONSOLE_ENABLED
    mConsoleWidget = Node::Construct<Console>();
#endif

    mStatsWidget = Node::Construct<StatsOverlay>();

#if (PLATFORM_WINDOWS || PLATFORM_LINUX || PLATFORM_MAC || PLATFORM_ANDROID) && !_DEBUG
    if (mConsoleWidget != nullptr)
    {
        mConsoleWidget->SetVisible(false);
    }
#endif

    if (mStatsWidget != nullptr)
    {
        mStatsWidget->SetVisible(false);
    }

#if EDITOR
    EnableProxyRendering(true);
#endif

    SetColorScale((float)GetEngineConfig()->mColorScale);
}

void Renderer::GatherProperties(std::vector<Property>& props)
{
    {
        SCOPED_CATEGORY("Rendering")

        props.push_back(Property(DatumType::Float, "Resolution Scale", nullptr, &(GetEngineState()->mGraphics.mResolutionScale)));

#if API_VULKAN
        GetVulkanContext()->GetPostProcessChain()->GatherProperties(props);
#endif

        props.push_back(Property(DatumType::Bool, "Light Fade", nullptr, &mEnableLightFade));
        props.push_back(Property(DatumType::Integer, "Light Fade Limit", nullptr, &mLightFadeLimit));
        props.push_back(Property(DatumType::Float, "Light Fade Speed", nullptr, &mLightFadeSpeed));

        props.push_back(Property(DatumType::Asset, "Environment Map", nullptr, &mEnvironmentMap, 1, nullptr, int32_t(Texture::GetStaticType())));
    }

    {
        SCOPED_CATEGORY("Light Baking")

        props.push_back(Property(DatumType::Integer, "Rays Per Pixel", nullptr, &mRaysPerPixel));
        props.push_back(Property(DatumType::Integer, "Max Bounces", nullptr, &mMaxBounces));
        props.push_back(Property(DatumType::Bool, "Accumulate", nullptr, &mPathTraceAccumulate));
        props.push_back(Property(DatumType::Integer, "Bake Rays Per Vertex", nullptr, &mBakeRaysPerVertex));
        props.push_back(Property(DatumType::Integer, "Bake Max Bounces", nullptr, &mBakeMaxBounces));
        props.push_back(Property(DatumType::Float, "Bake Shadow Bias", nullptr, &mBakeShadowBias));
        props.push_back(Property(DatumType::Integer, "Bake Indirect Iterations", nullptr, &mBakeIndirectIterations));
        props.push_back(Property(DatumType::Integer, "Bake Direct Diffusals", nullptr, &mBakeDiffuseDirectPasses));
        props.push_back(Property(DatumType::Integer, "Bake Indirect Diffusals", nullptr, &mBakeDiffuseIndirectPasses));
        props.push_back(Property(DatumType::Color, "Sky Zenith Color", nullptr, &mSkyZenithColor));
        props.push_back(Property(DatumType::Color, "Sky Horizon Color", nullptr, &mSkyHorizonColor));
        props.push_back(Property(DatumType::Color, "Ground Color", nullptr, &mGroundColor));
    }
}

Node3D* Renderer::ProcessHitCheck(World* world, int32_t x, int32_t y, uint32_t* outInstance)
{
    return GFX_ProcessHitCheck(world, x, y, outInstance);
}

void Renderer::SetDebugMode(DebugMode mode)
{
    mDebugMode = mode;

    // TODO: This was in vulkan code. Remove if not needed.
    //UpdateGlobalDescriptorSet();
}

DebugMode Renderer::GetDebugMode() const
{
    return mDebugMode;
}

void Renderer::EnableProxyRendering(bool enable)
{
    mEnableProxyRendering = enable;
}

bool Renderer::IsProxyRenderingEnabled() const
{
    return mEnableProxyRendering;
}

void Renderer::SetBoundsDebugMode(BoundsDebugMode mode)
{
    mBoundsDebugMode = mode;
}

BoundsDebugMode Renderer::GetBoundsDebugMode() const
{
    return mBoundsDebugMode;
}

void Renderer::EnableFrustumCulling(bool enable)
{
    mFrustumCulling = enable;
}

bool Renderer::IsFrustumCullingEnabled() const
{
    return mFrustumCulling;
}

void Renderer::EnableOcclusionCulling(bool enable)
{
    mOcclusionCulling = enable;
}

bool Renderer::IsOcclusionCullingEnabled() const
{
    return mOcclusionCulling;
}

void Renderer::EnableOcclusionPreview(bool enable)
{
    mOcclusionPreview = enable;
}

bool Renderer::IsOcclusionPreviewEnabled() const
{
    return mOcclusionPreview;
}

int32_t Renderer::GetNumFrustumCulled() const
{
    return mNumFrustumCulled;
}

int32_t Renderer::GetNumOcclusionCulled() const
{
    return mNumOcclusionCulled;
}

void Renderer::Enable3dRendering(bool enable)
{
    mEnable3dRendering = enable;
}

bool Renderer::Is3dRenderingEnabled() const
{
    return mEnable3dRendering;
}

void Renderer::Enable2dRendering(bool enable)
{
    mEnable2dRendering = enable;
}

bool Renderer::Is2dRenderingEnabled() const
{
    return mEnable2dRendering;
}

void Renderer::EnablePathTracing(bool enable)
{
    mEnablePathTracing = enable;
}

bool Renderer::IsPathTracingEnabled() const
{
    return mEnablePathTracing;
}

Texture* Renderer::GetBlackTexture()
{
    return mBlackTexture.Get<Texture>();
}

MaterialLite* Renderer::GetDefaultMaterial()
{
    return mDefaultMaterial.Get<MaterialLite>();
}

void Renderer::SetEngineState(EngineState* engineState)
{
    mEngineState = engineState;
}

uint32_t Renderer::GetFrameNumber() const
{
    return mFrameNumber;
}

uint32_t Renderer::GetFrameIndex() const
{
    return mFrameIndex;
}

uint32_t Renderer::GetScreenIndex() const
{
    return mScreenIndex;
}

bool Renderer::IsRenderingFirstScreen() const
{
    return (mScreenIndex == 0);
}

bool Renderer::IsRenderingLastScreen() const
{
#if SUPPORTS_SECOND_SCREEN
    return mScreenIndex == 1;
#else
    return mScreenIndex == 0;
#endif
}

World* Renderer::GetCurrentWorld()
{
    return mCurrentWorld;
}

glm::vec2 Renderer::GetScreenResolution(int32_t screen)
{
    glm::vec2 res = { 0.0f, 0.0f };

    if (screen == -1)
    {
        screen = mScreenIndex;
    }

    if (screen == 0)
    {
        res.x = (float)GetViewportWidth();
        res.y = (float)GetViewportHeight();
    }
    else if (screen == 1)
    {
        // TODO-NODE: Handle second screen / multiple viewports.
        res.x = (float)GetEngineState()->mSecondWindowWidth;
        res.y = (float)GetEngineState()->mSecondWindowHeight;
    }

    return res;
}

glm::vec2 Renderer::GetActiveScreenResolution()
{
    return GetScreenResolution(-1);
}

float Renderer::GetGlobalUiScale() const
{
    return mGlobalUiScale;
}

void Renderer::SetGlobalUiScale(float scale)
{
    mGlobalUiScale = scale;
    DirtyAllWidgets();
}

void Renderer::BeginFrame()
{
    GFX_BeginFrame();
    GFX_SetFog(mCurrentWorld->GetFogSettings());
}

void Renderer::EndFrame()
{
    GFX_EndFrame();

    if (IsRenderingLastScreen())
    {
        mFrameNumber++;
        mFrameIndex = mFrameNumber % MAX_FRAMES;
    }
}

void Renderer::EnableStatsOverlay(bool enable)
{
    // If the user placed a StatsOverlay in their scene, prefer that one and
    // keep the renderer-owned fallback hidden — otherwise both stack on the
    // same TopRight anchor and render over each other.
    bool hasScenePlaced = false;
    for (StatsOverlay* so : StatsOverlay::GetAllInstances())
    {
        if (so != mStatsWidget.Get())
        {
            so->SetVisible(enable);
            hasScenePlaced = true;
        }
    }

    if (mStatsWidget)
    {
        mStatsWidget->SetVisible(enable && !hasScenePlaced);
    }
}

bool Renderer::IsStatsOverlayEnabled() const
{
    for (StatsOverlay* so : StatsOverlay::GetAllInstances())
    {
        if (so != mStatsWidget.Get() && so->IsVisible()) return true;
    }
    return mStatsWidget && mStatsWidget->IsVisible();
}

void Renderer::EnableConsole(bool enable)
{
    if (mConsoleWidget)
    {
        mConsoleWidget->SetVisible(enable);
    }
}

bool Renderer::IsConsoleEnabled()
{
    return mConsoleWidget && mConsoleWidget->IsVisible();
}

void Renderer::DirtyAllWidgets()
{
    if (mConsoleWidget != nullptr)
        mConsoleWidget->MarkDirty();

    if (mStatsWidget != nullptr)
        mStatsWidget->MarkDirty();

    // TODO: Iterate over all worlds if we add multiple worlds
    for (int32_t i = 0; i < GetNumWorlds(); ++i)
    {
        GetWorld(i)->DirtyAllWidgets();
    }
}

Console* Renderer::GetConsoleWidget()
{
    return mConsoleWidget.Get();
}

StatsOverlay* Renderer::GetStatsWidget()
{
    return mStatsWidget.Get();
}

Renderer::Renderer()
{
    // TEMP
    mRaysPerPixel = 1;
    mMaxBounces = 3;
    mBakeIndirectIterations = 3;
    mBakeShadowBias = 0.01f;
}

void Renderer::LoadDefaultTextures()
{
    mWhiteTexture = LoadAsset("T_White");
    mBlackTexture = LoadAsset("T_Black");
    mDefaultColorTexture = LoadAsset("T_DefaultColor");
    mDefaultColorAlphaTexture = LoadAsset("T_DefaultColorAlpha");
    mDefaultNormalTexture = LoadAsset("T_DefaultNormal");
    mDefaultORMTexture = LoadAsset("T_DefaultORM");
}

void Renderer::LoadDefaultMaterials()
{
    mDefaultMaterial = LoadAsset("M_Default");
}

void Renderer::LoadDefaultMeshes()
{
    mConeMesh = LoadAsset("SM_Cone");
    mCubeMesh = LoadAsset("SM_Cube");
    mCylinderMesh = LoadAsset("SM_Cylinder");
    mPlaneMesh = LoadAsset("SM_Plane");
    mSphereMesh = LoadAsset("SM_Sphere");
    mSphere112Mesh = LoadAsset("SM_Sphere_112");
    mTorusMesh = LoadAsset("SM_Torus");

    // Setup collision on several meshes
    // Null-check guards: if the engine assets weren't loadable (e.g. a
    // console runtime built without EmbeddedAssets.cpp and without a
    // DragonFS / asset registry, like Phase-1 N64), AssetRef::Get returns
    // nullptr and the SetCollisionShape call would dereference a null
    // StaticMesh pointer. Skip the collision-shape setup in that case;
    // the engine continues to boot without default-mesh collision (the
    // primitive nodes that use these meshes just lose their collision
    // shape, which is acceptable on runtimes that lack the assets to
    // begin with).
    StaticMesh* cube   = mCubeMesh.Get<StaticMesh>();
    StaticMesh* sphere = mSphereMesh.Get<StaticMesh>();
    if (cube != nullptr)
    {
        cube->SetCollisionShape(new btBoxShape(btVector3(1.0f, 1.0f, 1.0f)));
    }
    if (sphere != nullptr)
    {
        sphere->SetCollisionShape(new btSphereShape(1.0f));
    }
}

void Renderer::LoadDefaultFonts()
{
    // Actually, maybe we don't want to load all of them if nothing is using them?
    // Text uses F_Roboto32 by default so just load that for now.
    mRoboto32 = LoadAsset("F_Roboto32");
    //mRoboto16 = LoadAsset("F_Roboto16");
    //mRobotoMono16 = LoadAsset("F_RobotoMono16");
    //mRobotoMono8 = LoadAsset("F_RobotoMono8");
}

void Renderer::AddDebugDraw(const DebugDraw& draw)
{
#if DEBUG_DRAW_ENABLED
    mDebugDraws.push_back(draw);
#endif
}

void Renderer::RemoveDebugDrawsForNode(Node* node)
{
#if DEBUG_DRAW_ENABLED
    for (int32_t i = int32_t(mDebugDraws.size()) - 1; i >= 0 ; --i)
    {
        if (mDebugDraws[i].mNode == node)
        {
            mDebugDraws.erase(mDebugDraws.begin() + i);
        }
    }
#endif
}

const std::vector<DebugDraw>& Renderer::GetDebugDraws() const
{
    return mDebugDraws;
}

uint64_t Renderer::RegisterCustomRenderPass(CustomRenderPassFn fn, void* userData)
{
    if (fn == nullptr) return 0;
    CustomRenderPassEntry e;
    e.mId       = mNextCustomRenderPassId++;
    e.mFn       = fn;
    e.mUserData = userData;
    mCustomRenderPasses.push_back(e);
    return e.mId;
}

void Renderer::UnregisterCustomRenderPass(uint64_t id)
{
    if (id == 0) return;
    for (auto it = mCustomRenderPasses.begin(); it != mCustomRenderPasses.end(); ++it)
    {
        if (it->mId == id)
        {
            mCustomRenderPasses.erase(it);
            return;
        }
    }
}

void Renderer::RunCustomRenderPasses()
{
    // Snapshot to a local list so a callback that re-enters
    // Register/Unregister doesn't invalidate our iterator. Common when a
    // plugin hot-reloads mid-frame.
    if (mCustomRenderPasses.empty()) return;
    auto snapshot = mCustomRenderPasses;
    for (const auto& e : snapshot)
    {
        if (e.mFn != nullptr) e.mFn(e.mUserData);
    }
}

void Renderer::GatherDrawData(World* world)
{
    bool enable3D = mEnable3dRendering;
    bool enable2D = mEnable2dRendering;
    bool onlySelected = false;
    OCT_UNUSED(onlySelected); // Unused in non-editor

#if EDITOR
    if (GetEditorState()->GetEditorMode() == EditorMode::Scene2D)
    {
        enable3D = false;
    }
    else if (GetEditorState()->GetEditorMode() == EditorMode::Scene3D)
    {
        enable2D = false;

        if (GetEditorState()->GetPaintMode() != PaintMode::None)
        {
            onlySelected = GetEditorState()->GetSelectedNodes().size() > 0 &&
                !IsControlDown() &&
                GetEditorState()->mPaintManager->mOnlyRenderSelected;
        }
    }
#endif

    mShadowDraws.clear();
    mOpaqueDraws.clear();
    mSimpleShadowDraws.clear();
    mPostShadowOpaqueDraws.clear();
    mTranslucentDraws.clear();
    mWireframeDraws.clear();
    mCollisionDraws.clear();
    mWidgetDraws.clear();

    if (world != nullptr && world->IsOccludeeResolvePending())
    {
        world->ResolveOccludees();
    }

    Camera3D* camera = world ? world->GetActiveCamera() : nullptr;

    if (world != nullptr)
    {
        glm::vec3 cameraPos = camera ? camera->GetWorldPosition() : glm::vec3(0.0f, 0.0f, 0.0f);

        auto gatherDrawData = [&](Node* node) -> bool
        {
            if (!node->IsVisible())
            {
                // If this node is not visible, then return false so we don't
                // traverse farther down the tree. Might have to add a new variable
                // on Node if we want to tread child visibility independent of the parent.
                return false;
            }

            // Filter by target screen for dual-screen rendering (3DS preview).
            // Nodes with targetScreen == 0xFF render on all screens (e.g. Skybox).
            if (mTargetScreenFilter >= 0 && node->GetParent() == world->GetRootNode())
            {
                if (node->GetTargetScreen() != (uint8_t)mTargetScreenFilter &&
                    node->GetTargetScreen() != 0xFF)
                {
                    return false; // Skip entire subtree -- belongs to another screen
                }
            }

#if EDITOR
            if (onlySelected &&
                !GetEditorState()->IsNodeSelected(node))
            {
                // Return true since a child may be selected
                return true;
            }
#endif

            if (enable3D &&
                camera != nullptr &&
                node->IsPrimitive3D())
            {
                DrawData data = node->GetDrawData();
                data.mNodeType = node->GetType();

                Primitive3D* prim = (Primitive3D*)node;
                bool simpleShadow = (data.mNodeType == ShadowMesh3D::GetStaticType());

                bool distanceCulled = false;
                data.mDistance2 = glm::distance2(cameraPos, data.mBounds.mCenter);
                const float cullDist = prim ? prim->GetCullDistance() : 0.0f;
                if (cullDist > 0.0f)
                {
                    const float cullDist2 = cullDist * cullDist;
                    if (data.mDistance2 > cullDist2)
                    {
                        distanceCulled = true;
                    }
                }

                if (data.mNode != nullptr &&
                    !distanceCulled)
                {
                    if (simpleShadow)
                    {
                        mSimpleShadowDraws.push_back(data);
                    }
                    else
                    {
                        switch (data.mBlendMode)
                        {
                        case BlendMode::Opaque:
                        case BlendMode::Masked:
                            if (data.mDepthless || prim->ShouldReceiveSimpleShadows())
                            {
                                mOpaqueDraws.push_back(data);
                            }
                            else
                            {
                                mPostShadowOpaqueDraws.push_back(data);
                            }
                            break;
                        case BlendMode::Translucent:
                        case BlendMode::Additive:
                            mTranslucentDraws.push_back(data);
                            break;
                        default:
                            break;
                        }

                        if (prim->ShouldCastShadows())
                        {
                            mShadowDraws.push_back(data);
                        }

                        if (mDebugMode == DEBUG_WIREFRAME)
                        {
                            mWireframeDraws.push_back(data);
                        }
                    }
                }
            }
            else if (enable2D && node->IsWidget())
            {
                Widget* widget = (Widget*)node;
                widget->PreRender();
                widget->MarkClean();

                DrawData data = node->GetDrawData();
                data.mNodeType = node->GetType();

                if (data.mNode != nullptr)
                {
                    mWidgetDraws.push_back(data);
                }
            }

#if DEBUG_DRAW_ENABLED
            bool proxyActorEnabled = true;

            bool isSpline = node->Is("Spline3D");
            bool drawSplineLines = isSpline && Spline3D::IsSplineLinesVisible();

            if ((mEnableProxyRendering || drawSplineLines) &&
                mDebugMode != DEBUG_COLLISION &&
                node->IsNode3D() &&
                proxyActorEnabled)
            {
                Node3D* node3d = (Node3D*)node;
                node3d->GatherProxyDraws(mDebugDraws);
            }

            if (mDebugMode == DEBUG_COLLISION &&
                node->IsPrimitive3D())
            {
                Primitive3D* prim = (Primitive3D*)node;
                prim->GatherProxyDraws(mCollisionDraws);
            }
#endif

#if EDITOR
            if (Gizmos::IsEnabled() && node->IsNode3D())
            {
                Node3D* node3d = (Node3D*)node;
                Gizmos::ResetState();
                node3d->OnDrawGizmos();
                if (GetEditorState()->IsNodeSelected(node))
                {
                    Gizmos::ResetState();
                    node3d->OnDrawGizmosSelected();
                }
            }
#endif

            return true;
        };

        if (world != nullptr)
        {
            if (world->GetRootNode() != nullptr)
            {
                world->GetRootNode()->Traverse(gatherDrawData);
            }

            // Need to render these widgets even if in 3D mode.
            enable2D = true;

            if (mStatsWidget != nullptr && mStatsWidget->IsVisible()) { mStatsWidget->Traverse(gatherDrawData); }
            if (mConsoleWidget != nullptr && mConsoleWidget->IsVisible()) { mConsoleWidget->Traverse(gatherDrawData); }

#if EDITOR
            // Kinda hacky but doing this to draw overlay text when in editor.
            if (GetEditorState()->mOverlayText)
            {
                GetEditorState()->mOverlayText->Traverse(gatherDrawData);
            }
#endif
        }

        auto materialSort = [](const DrawData& l, const DrawData& r)
        {
            // Sort by priority first (e.g. skybox uses negative priority to render first).
            if (l.mSortPriority != r.mSortPriority)
            {
                return l.mSortPriority < r.mSortPriority;
            }

            // Depthless materials should render last.
            if (l.mDepthless != r.mDepthless)
            {
                return r.mDepthless;
            }

            // Sort by blend mode. Render opaque first, then masked.
            if (l.mBlendMode != r.mBlendMode)
            {
                return l.mBlendMode > r.mBlendMode;
            }

            // Sort by material first (just use address)
            if (l.mMaterial != r.mMaterial)
            {
                return l.mMaterial < r.mMaterial;
            }

            // Then sort by distance, render closer objects first to get
            // more early depth testing kills.
            return l.mDistance2 < r.mDistance2;
        };

        // Sort opaque draw and masked draws by material
        std::sort(mOpaqueDraws.begin(),
                    mOpaqueDraws.end(),
                    materialSort);

        std::sort(mPostShadowOpaqueDraws.begin(),
                    mPostShadowOpaqueDraws.end(),
                    materialSort);

        // Sort translucent draws by distance
        std::sort(mTranslucentDraws.begin(), 
                    mTranslucentDraws.end(),
                    [cameraPos](const DrawData& l, const DrawData& r)
                    {
                        if (l.mDepthless != r.mDepthless)
                        {
                            return r.mDepthless;
                        }

                        if (l.mSortPriority != r.mSortPriority)
                        {
                            return l.mSortPriority < r.mSortPriority;
                        }

                        float distL = glm::distance2(l.mPosition, cameraPos);
                        float distR = glm::distance2(r.mPosition, cameraPos);
                        return distL > distR;
                    });
    }
}

static void SetLightData(LightData& lightData, Light3D* comp)
{
    lightData.mDomain = comp->GetLightingDomain();
    lightData.mLightingChannels = comp->GetLightingChannels();
    lightData.mPosition = comp->GetWorldPosition();
    lightData.mColor = comp->GetColor();
    lightData.mIntensity = glm::max(comp->GetIntensity(), 0.0f);

    RuntimeId id = comp->InstanceRuntimeId();

    if (id == PointLight3D::ClassRuntimeId())
    {
        PointLight3D* pointComp = comp->As<PointLight3D>();
        lightData.mType = LightType::Point;
        lightData.mRadius = pointComp->GetRadius();
        lightData.mDirection = { 0.0f, 0.0f, 0.0f };
        lightData.mInnerConeAngle = 0.0f;
        lightData.mOuterConeAngle = 0.0f;
    }
    else if (id == SpotLight3D::ClassRuntimeId())
    {
        SpotLight3D* spotComp = comp->As<SpotLight3D>();
        lightData.mType = LightType::Spot;
        lightData.mRadius = spotComp->GetRadius();
        lightData.mDirection = spotComp->GetDirection();
        lightData.mOuterConeAngle = glm::clamp(spotComp->GetOuterAngle(), 0.1f, 89.9f);
        lightData.mInnerConeAngle = glm::clamp(spotComp->GetInnerAngle(), 0.0f, lightData.mOuterConeAngle);
    }
    else if (id == DirectionalLight3D::ClassRuntimeId())
    {
        DirectionalLight3D* dirComp = comp->As<DirectionalLight3D>();
        lightData.mType = LightType::Directional;
        lightData.mDirection = dirComp->GetDirection();
        lightData.mRadius = 0.0f;
        lightData.mInnerConeAngle = 0.0f;
        lightData.mOuterConeAngle = 0.0f;
    }
}

// GatherDrawData prunes by target screen during traversal, but lights are pulled
// from World's flat registration list, which has no hierarchy to prune. Walk up to
// the scene-root-level ancestor and read the screen there -- Target Screen isn't
// inherited, so the light's own value is always the default 0. Without this, a
// dual-screen scene lights every screen with *both* scenes' lights: doubled diffuse
// and doubled specular, which on the fixed-function backends blows lit surfaces out
// to white.
bool Renderer::PassesTargetScreenFilter(Node* node, World* world) const
{
    if (mTargetScreenFilter < 0 ||
        node == nullptr ||
        world == nullptr)
    {
        return true;
    }

    // Resolve against the world we are actually rendering rather than node->GetWorld(),
    // since on 3DS world 0 gets rendered a second time for the bottom screen.
    uint8_t targetScreen = node->GetEffectiveTargetScreen(world->GetRootNode());
    return (targetScreen == (uint8_t)mTargetScreenFilter || targetScreen == 0xFF);
}

void Renderer::GatherLightData(World* world)
{
    static std::vector<LightDistance2> sClosestLights;
    sClosestLights.clear();

    mLightData.clear();
    const std::vector<Light3D*>& lights = world->GetLights();
    std::vector<FadingLight>& fadingLights = world->GetFadingLights();

    if (mEnableLightFade)
    {
        float deltaTime = GetEngineState()->mGameDeltaTime;
        uint32_t lightLimit = glm::min<uint32_t>(mLightFadeLimit, MAX_LIGHTS_PER_DRAW);
        Camera3D* camera = world->GetActiveCamera();
        glm::vec3 camPos = camera ? camera->GetWorldPosition() : glm::vec3(0.0f, 0.0f, 0.0f);

        // Step 1 - Determine the closest N lights
        for (uint32_t i = 0; i < lights.size(); ++i)
        {
            if (!lights[i]->IsVisible()
#if !EDITOR
                || lights[i]->GetLightingDomain() == LightingDomain::Static
#endif
                || !PassesTargetScreenFilter(lights[i], world))
            {
                continue;
            }

            glm::vec3 lightPos = lights[i]->GetWorldPosition();
            bool directional = lights[i]->IsDirectionalLight3D();

            float dist2 = directional ? 0.0f : glm::distance2(lightPos, camPos);

            if (sClosestLights.size() < lightLimit)
            {
                sClosestLights.push_back({ lights[i], dist2 });
            }
            else
            {
                // We need to evict the farthest light (if it is farther than this cur light)
                int32_t farthestIdx = -1;
                float farthestDist = 0.0f;

                for (uint32_t j = 0; j < sClosestLights.size(); ++j)
                {
                    if (sClosestLights[j].mDistance2 > dist2 &&
                        sClosestLights[j].mDistance2 > farthestDist)
                    {
                        farthestIdx = (int32_t)j;
                        farthestDist = sClosestLights[j].mDistance2;
                    }
                }

                // We found a light to evict.
                if (farthestIdx >= 0)
                {
                    sClosestLights[farthestIdx] = { lights[i], dist2 };
                }
            }
        }

        // Step 2 - If there is space, add the closest lights to the fading light list (if not already in it).
        std::sort(sClosestLights.begin(),
            sClosestLights.end(),
            [](const LightDistance2& l, const LightDistance2& r)
            {
                return l.mDistance2 < r.mDistance2;
            });

        for (uint32_t i = 0; i < sClosestLights.size(); ++i)
        {
            if (fadingLights.size() < lightLimit)
            {
                bool alreadyFading = false;
                for (uint32_t j = 0; j < fadingLights.size(); ++j)
                {
                    if (fadingLights[j].mComponent == sClosestLights[i].mComponent)
                    {
                        alreadyFading = true;
                        break;
                    }
                }

                if (!alreadyFading)
                {
                    fadingLights.push_back(FadingLight(sClosestLights[i].mComponent));
                }
            }
            else
            {
                // FadingLights vector is full.
                break;
            }
        }

        for (int32_t i = int32_t(fadingLights.size()) - 1; i >= 0; --i)
        {
            // Step 3 - Determine which of the persistent N lights need to be faded out.
            bool active = false;
            FadingLight& fadingLight = fadingLights[i];

            for (uint32_t j = 0; j < sClosestLights.size(); ++j)
            {
                if (fadingLight.mComponent == sClosestLights[j].mComponent)
                {
                    Light3D* light = sClosestLights[j].mComponent;

                    // Ok, this light is still in the closest N lights.
                    active = true;
                    SetLightData(fadingLight.mData, light);
                    fadingLight.mColor = fadingLight.mData.mColor;
                    break;
                }
            }

            // Step 4 - Fade in/out lights. Adjust alpha and update light color based on alpha.
            if (active)
            {
                fadingLight.mAlpha += mLightFadeSpeed * deltaTime;
                fadingLight.mAlpha = glm::min(fadingLight.mAlpha, 1.0f);
            }
            else
            {
                fadingLight.mAlpha -= mLightFadeSpeed * deltaTime;
                fadingLight.mAlpha = glm::max(fadingLight.mAlpha, 0.0f);
            }

            fadingLight.mData.mColor = glm::mix(glm::vec4(0.0f, 0.0f, 0.0f, 0.0f), fadingLight.mColor, fadingLight.mAlpha);

            // Step 5 - Copy persistent light data to mLightData if alpha > 0, otherwise remove it from fading light vector
            if (fadingLight.mAlpha <= 0.0f)
            {
                fadingLights.erase(fadingLights.begin() + i);
            }
            else
            {
                mLightData.push_back(fadingLight.mData);
            }
        }
    }
    else
    {
        for (uint32_t i = 0; i < lights.size(); ++i)
        {
            if (lights[i]->IsVisible()
#if !EDITOR
                && lights[i]->GetLightingDomain() != LightingDomain::Static
#endif
                && PassesTargetScreenFilter(lights[i], world))
            {
                LightData lightData;
                SetLightData(lightData, lights[i]);
                mLightData.push_back(lightData);
            }
        }
    }

#if EDITOR
    // When the project targets a retro console (or the Game Preview panel is set
    // to a console resolution), render lighting the way that console will: no
    // synthetic preview light, and light colors clamped to the fixed-function
    // headroom (color * intensity caps at colorScale on GX/C3D/PSP/PS2, while
    // desktop shaders are unclamped HDR).
    bool consolePreview = GetEditorState()->ShouldPreviewConsoleLighting();

    if (consolePreview)
    {
        float lightCap = glm::max(GetColorScale(), 1.0f);

        for (uint32_t i = 0; i < mLightData.size(); ++i)
        {
            LightData& light = mLightData[i];
            glm::vec4 combined = light.mColor * light.mIntensity;
            combined = glm::min(combined, glm::vec4(lightCap));
            combined.a = light.mColor.a;
            light.mColor = combined;
            light.mIntensity = 1.0f;
        }
    }

    // If preview lighting is enabled, and there is no directional light in the scene, add a preview dir light.
    if (GetEditorState()->mPreviewLighting && !IsPlayingInEditor() && !consolePreview)
    {
        bool hasDirLight = false;
        for (uint32_t i = 0; i < mLightData.size(); ++i)
        {
            if (mLightData[i].mType == LightType::Directional)
            {
                hasDirLight = true;
                break;
            }
        }

        if (!hasDirLight)
        {
            LightData previewLight;
            previewLight.mColor = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
            previewLight.mDirection = glm::vec3(0.57735f, -0.57735, -0.57735);
            previewLight.mDomain = LightingDomain::Dynamic;
            previewLight.mLightingChannels = 0x01;
            previewLight.mPosition = glm::vec3(0.0f, 0.0f, 0.0f);
            previewLight.mRadius = 0.0f;
            previewLight.mIntensity = 1.0f;
            previewLight.mInnerConeAngle = 0.0f;
            previewLight.mOuterConeAngle = 0.0f;
            previewLight.mType = LightType::Directional;
            mLightData.push_back(previewLight);
        }
    }
#endif
}

void Renderer::RenderDraws(const std::vector<DrawData>& drawData)
{
    for (uint32_t i = 0; i < drawData.size(); ++i)
    {
        drawData[i].mNode->Render();
    }
}

void Renderer::RenderDraws(const std::vector<DrawData>& drawData, PipelineConfig pipelineConfig)
{
    for (uint32_t i = 0; i < drawData.size(); ++i)
    {
        GFX_SetPipelineState(pipelineConfig);
        drawData[i].mNode->Render();
    }
}

void Renderer::RenderDebugDraws(const std::vector<DebugDraw>& draws, PipelineConfig pipelineConfig)
{
#if DEBUG_DRAW_ENABLED
    for (uint32_t i = 0; i < draws.size(); ++i)
    {
        bool drawMaterials = (pipelineConfig == PipelineConfig::Count);

        if ((!drawMaterials && draws[i].mMaterial == nullptr) ||
            (drawMaterials && draws[i].mMaterial != nullptr))
        {
            if (!drawMaterials)
            {
                GFX_SetPipelineState(pipelineConfig);
            }

            GFX_DrawStaticMesh(draws[i].mMesh, draws[i].mMaterial, draws[i].mTransform, draws[i].mColor);
        }
    }
#endif
}

void Renderer::BuildCameraFrustum(Camera3D* camera, CameraFrustum& frustum)
{
    frustum.SetPosition(camera->GetWorldPosition());
    frustum.SetBasis(
        camera->GetForwardVector(),
        camera->GetUpVector(),
        camera->GetRightVector());
    frustum.SetViewProjection(camera->GetViewProjectionMatrix());

    float nearZ = camera->GetNearZ();
    float farZ = camera->GetFarZ();

    ProjectionMode projMode = camera->GetProjectionMode();
    if (projMode == ProjectionMode::PERSPECTIVE)
    {
        float fovY = camera->GetFieldOfViewY();
        float aspectRatio = camera->GetAspectRatio();

        frustum.SetPerspective(
            fovY,
            aspectRatio,
            nearZ,
            farZ);
    }
    else
    {
        float orthoWidth = camera->GetOrthoWidth();
        float orthoHeight = camera->GetOrthoHeight();

        frustum.SetOrthographic(orthoWidth,
            orthoHeight,
            nearZ,
            farZ);
    }
}

void Renderer::FrustumCull(Camera3D* camera)
{
    if (camera == nullptr)
        return;

    CameraFrustum frustum;
    BuildCameraFrustum(camera, frustum);

    int32_t drawsCulled = 0;
    drawsCulled += FrustumCullDraws(frustum, mOpaqueDraws);
    drawsCulled += FrustumCullDraws(frustum, mSimpleShadowDraws);
    drawsCulled += FrustumCullDraws(frustum, mPostShadowOpaqueDraws);
    drawsCulled += FrustumCullDraws(frustum, mTranslucentDraws);
    drawsCulled += FrustumCullDraws(frustum, mWireframeDraws);
    mNumFrustumCulled += drawsCulled;
    //LogDebug("Draws culled: %d", drawsCulled);

    int32_t lightsCulled = 0;
    if (GFX_ShouldCullLights())
    {
        lightsCulled += FrustumCullLights(frustum, mLightData);
    }
    //LogDebug("Lights culled: %d", lightsCulled);

#if DEBUG_DRAW_ENABLED
    drawsCulled = 0;
    drawsCulled += FrustumCullDraws(frustum, mDebugDraws);
    drawsCulled += FrustumCullDraws(frustum, mCollisionDraws);
    //LogDebug("DebugDraws culled: %d", drawsCulled);

    if (mBoundsDebugMode != BoundsDebugMode::Off)
    {
        Gizmos::SetColor({ 1.0f, 0.75f, 0.0f, 1.0f });
        Gizmos::DrawFrustum(camera->GetViewProjectionMatrix());
        Gizmos::ResetState();
    }
#endif
}

static inline void HandleCullResult(DrawData& drawData, bool inFrustum);

void Renderer::OcclusionCull(World* world, Camera3D* camera)
{
    if (world == nullptr || camera == nullptr || !mOcclusionCulling)
        return;

    if (!world->IsOcclusionCullingEnabled())
        return;

    const OcclusionData* data = world->GetOcclusionData();

#if EDITOR
    if (camera->IsEditorCamera())
    {
        // The editor viewport never drops draws. With the preview toggle on
        // it shows what the game camera (the one the Game Preview panel
        // renders with) would cull from its current cell.
        if (mOcclusionPreview)
        {
            Camera3D* gameCamera = world->GetMainCamera();
            if (gameCamera != nullptr && gameCamera->GetProjectionMode() != ProjectionMode::ORTHOGRAPHIC)
            {
                int32_t previewCell = data->FindCell(gameCamera->GetWorldPosition());
                DrawOcclusionDebug(world, data, previewCell, data->GetSet(previewCell));
            }
        }
        return;
    }
#endif

    if (camera->GetProjectionMode() == ProjectionMode::ORTHOGRAPHIC)
        return;

    int32_t cell = data->FindCell(camera->GetWorldPosition());
    if (cell < 0)
        return;

    const uint32_t* visibleSet = data->GetSet(cell);
    if (visibleSet == nullptr && !data->HasDynamicTable())
        return;

    // mShadowDraws is intentionally left alone: hidden casters still shadow.
    // Culled draws get the same HandleCullResult(false) treatment as draws
    // outside the frustum, so hidden skeletal meshes / particles follow their
    // "always update" settings instead of animating for nothing.
    int32_t drawsCulled = 0;
    drawsCulled += OcclusionCullDraws(*data, cell, visibleSet, mOpaqueDraws);
    drawsCulled += OcclusionCullDraws(*data, cell, visibleSet, mSimpleShadowDraws);
    drawsCulled += OcclusionCullDraws(*data, cell, visibleSet, mPostShadowOpaqueDraws);
    drawsCulled += OcclusionCullDraws(*data, cell, visibleSet, mTranslucentDraws);
    drawsCulled += OcclusionCullDraws(*data, cell, visibleSet, mWireframeDraws);
    mNumOcclusionCulled += drawsCulled;
}

bool Renderer::IsDrawOcclusionVisible(const OcclusionData& data, int32_t cell, const uint32_t* visibleSet, const DrawData& draw) const
{
    if (draw.mOcclusionSlot == 0 || draw.mDepthless || cell < 0)
        return true;

    if (draw.mOcclusionSlot == DrawData::kDynamicOccludee)
    {
        if (data.HasDynamicTable() && draw.mNode->IsPrimitive3D())
        {
            return data.IsBoxVisibleDynamic(cell, static_cast<Primitive3D*>(draw.mNode)->GetAABB());
        }
        return true;
    }

    return (visibleSet == nullptr) || data.IsVisible(visibleSet, draw.mOcclusionSlot - 1);
}

int32_t Renderer::OcclusionCullDraws(const OcclusionData& data, int32_t cell, const uint32_t* visibleSet, std::vector<DrawData>& drawData)
{
    int32_t drawsCulled = 0;

    for (int32_t i = int32_t(drawData.size()) - 1; i >= 0; --i)
    {
        DrawData& draw = drawData[i];
        if (!IsDrawOcclusionVisible(data, cell, visibleSet, draw))
        {
            HandleCullResult(draw, false);
            drawData.erase(drawData.begin() + i);
            drawsCulled++;
        }
    }

    return drawsCulled;
}

void Renderer::DrawOcclusionDebug(World* world, const OcclusionData* data, int32_t cell, const uint32_t* visibleSet)
{
#if DEBUG_DRAW_ENABLED && EDITOR
    if (data == nullptr || mBoundsDebugMode == BoundsDebugMode::Off)
        return;

    AABB volume = data->GetVolumeAABB();
    Gizmos::SetColor({ 0.2f, 0.8f, 1.0f, 1.0f });
    Gizmos::DrawWireCube(volume.GetCenter(), volume.GetSize());

    if (cell < 0)
    {
        Gizmos::ResetState();
        return;
    }

    AABB cellBox = data->GetCellAABB(cell);
    Gizmos::SetColor({ 0.2f, 1.0f, 0.2f, 1.0f });
    Gizmos::DrawWireCube(cellBox.GetCenter(), cellBox.GetSize());

    // Every occludee in the frame: green = visible from the cell, red = culled.
    const std::vector<DrawData>* lists[] = { &mOpaqueDraws, &mSimpleShadowDraws, &mPostShadowOpaqueDraws, &mTranslucentDraws, &mWireframeDraws };
    for (const std::vector<DrawData>* list : lists)
    {
        for (const DrawData& draw : *list)
        {
            if (draw.mOcclusionSlot == 0 || !draw.mNode->IsPrimitive3D())
                continue;

            bool visible = IsDrawOcclusionVisible(*data, cell, visibleSet, draw);
            AABB box = static_cast<Primitive3D*>(draw.mNode)->GetAABB();
            Gizmos::SetColor(visible ? glm::vec4(0.2f, 1.0f, 0.2f, 0.6f) : glm::vec4(1.0f, 0.2f, 0.2f, 1.0f));
            Gizmos::DrawWireCube(box.GetCenter(), box.GetSize());
        }
    }

    // "Why is this visible": a line from the cell to every selected occludee,
    // coloured by the result for this cell.
    const std::vector<Node*>& selected = GetEditorState()->GetSelectedNodes();
    for (Node* node : selected)
    {
        if (node == nullptr || !node->IsPrimitive3D())
            continue;

        Primitive3D* prim = static_cast<Primitive3D*>(node);
        if (!prim->IsOccludee())
            continue;

        bool visible = true;
        uint32_t slot = prim->GetOcclusionSlot();
        if (slot != 0 && glm::distance2(prim->GetBounds().mCenter, prim->GetOcclusionBakedCenter()) <= world->GetOcclusionMoveEpsilon2())
        {
            visible = data->IsVisible(visibleSet, slot - 1);
        }
        else
        {
            visible = data->IsBoxVisibleDynamic(cell, prim->GetAABB());
        }

        Gizmos::SetColor(visible ? glm::vec4(0.2f, 1.0f, 0.2f, 1.0f) : glm::vec4(1.0f, 0.2f, 0.2f, 1.0f));
        Gizmos::DrawLine(cellBox.GetCenter(), prim->GetBounds().mCenter);
    }
    Gizmos::ResetState();
#else
    (void)world; (void)data; (void)cell; (void)visibleSet;
#endif
}

static inline void HandleCullResult(DrawData& drawData, bool inFrustum)
{
    if (drawData.mNodeType == SkeletalMesh3D::GetStaticType())
    {
        SkeletalMesh3D* skNode = static_cast<SkeletalMesh3D*>(drawData.mNode);

        if (inFrustum)
        {
            skNode->UpdateAnimation(GetEngineState()->mGameDeltaTime, true);
        }
        else
        {
            AnimationUpdateMode animMode = skNode->GetAnimationUpdateMode();
            if (animMode == AnimationUpdateMode::AlwaysUpdateTimeAndBones)
            {
                skNode->UpdateAnimation(GetEngineState()->mGameDeltaTime, true);
            }
            else if (animMode == AnimationUpdateMode::AlwaysUpdateTime)
            {
                skNode->UpdateAnimation(GetEngineState()->mGameDeltaTime, false);
            }
        }
    }
    else if (drawData.mNodeType == Particle3D::GetStaticType())
    {
        Particle3D* pNode = static_cast<Particle3D*>(drawData.mNode);

        if (inFrustum)
        {
            pNode->Simulate(GetEngineState()->mGameDeltaTime);
            pNode->UpdateVertexBuffer();
        }
        else if (pNode->ShouldAlwaysSimulate())
        {
            pNode->Simulate(GetEngineState()->mGameDeltaTime);
        }
    }
}

int32_t Renderer::FrustumCullDraws(const CameraFrustum& frustum, std::vector<DrawData>& drawData)
{
    int32_t drawsCulled = 0;

    // Some code duplication below, but I'm doing this to make sure the branching on ortho doesn't impact performance so much.
    if (frustum.mOrtho)
    {
        for (int32_t i = int32_t(drawData.size()) - 1; i >= 0; --i)
        {
#if PLATFORM_3DS || PLATFORM_WII || PLATFORM_DOLPHIN || PLATFORM_N64
            bool inFrustum = frustum.IsSphereInFrustumOrtho(drawData[i].mBounds.mCenter, drawData[i].mBounds.mRadius);
#else
            bool inFrustum = frustum.IsSphereInsidePlanes(drawData[i].mBounds.mCenter, drawData[i].mBounds.mRadius);
#endif
            HandleCullResult(drawData[i], inFrustum);

            if (!inFrustum)
            {
                drawData.erase(drawData.begin() + i);
                drawsCulled++;
            }
        }
    }
    else
    {
        for (int32_t i = int32_t(drawData.size()) - 1; i >= 0; --i)
        {
#if PLATFORM_3DS || PLATFORM_WII || PLATFORM_DOLPHIN || PLATFORM_N64
            bool inFrustum = frustum.IsSphereInFrustum(drawData[i].mBounds.mCenter, drawData[i].mBounds.mRadius);
#else
            bool inFrustum = frustum.IsSphereInsidePlanes(drawData[i].mBounds.mCenter, drawData[i].mBounds.mRadius);
#endif
            HandleCullResult(drawData[i], inFrustum);

            if (!inFrustum)
            {
                drawData.erase(drawData.begin() + i);
                drawsCulled++;
            }
        }
    }

    return drawsCulled;
}

int32_t Renderer::FrustumCullDraws(const CameraFrustum& frustum, std::vector<DebugDraw>& drawData)
{
    int32_t drawsCulled = 0;

    for (int32_t i = int32_t(drawData.size()) - 1; i >= 0; --i)
    {
        Bounds meshBounds = drawData[i].mMesh->GetBounds();
        Bounds worldBounds;
        worldBounds.mCenter = drawData[i].mTransform * glm::vec4(meshBounds.mCenter, 1.0f);

        glm::vec3 absScale = Maths::ExtractScale(drawData[i].mTransform);
        float maxScale = glm::max(glm::max(absScale.x, absScale.y), absScale.z);
        worldBounds.mRadius = maxScale * meshBounds.mRadius;

        bool cull = false;

#if PLATFORM_3DS || PLATFORM_WII || PLATFORM_DOLPHIN || PLATFORM_N64
        if (frustum.mOrtho)
        {
            cull = !frustum.IsSphereInFrustumOrtho(worldBounds.mCenter, worldBounds.mRadius);
        }
        else
        {
            cull = !frustum.IsSphereInFrustum(worldBounds.mCenter, worldBounds.mRadius);
        }
#else
        cull = !frustum.IsSphereInsidePlanes(worldBounds.mCenter, worldBounds.mRadius);
#endif

        if (cull)
        {
            drawData.erase(drawData.begin() + i);
            drawsCulled++;
        }
    }

    return drawsCulled;
}

int32_t Renderer::FrustumCullLights(const CameraFrustum& frustum, std::vector<LightData>& lightData)
{
    int32_t lightsCulled = 0;

    // Some code duplication below, but I'm doing this to make sure the branching on ortho doesn't impact performance so much.
    if (frustum.mOrtho)
    {
        for (int32_t i = int32_t(lightData.size()) - 1; i >= 0; --i)
        {
            bool directional = (lightData[i].mType == LightType::Directional);
#if PLATFORM_3DS || PLATFORM_WII || PLATFORM_DOLPHIN || PLATFORM_N64
            bool inFrustum = directional || frustum.IsSphereInFrustumOrtho(lightData[i].mPosition, lightData[i].mRadius);
#else
            bool inFrustum = directional || frustum.IsSphereInsidePlanes(lightData[i].mPosition, lightData[i].mRadius);
#endif

            if (!inFrustum)
            {
                lightData.erase(lightData.begin() + i);
                lightsCulled++;
            }
        }
    }
    else
    {
        for (int32_t i = int32_t(lightData.size()) - 1; i >= 0; --i)
        {
            bool directional = (lightData[i].mType == LightType::Directional);
#if PLATFORM_3DS || PLATFORM_WII || PLATFORM_DOLPHIN || PLATFORM_N64
            bool inFrustum = directional || frustum.IsSphereInFrustum(lightData[i].mPosition, lightData[i].mRadius);
#else
            bool inFrustum = directional || frustum.IsSphereInsidePlanes(lightData[i].mPosition, lightData[i].mRadius);
#endif

            if (!inFrustum)
            {
                lightData.erase(lightData.begin() + i);
                lightsCulled++;
            }
        }
    }

    return lightsCulled;
}

void Renderer::Render(World* world, int32_t screenIndex)
{
    if (world == nullptr ||
        GetEngineState()->mConsoleMode)
    {
        // Cannot record command buffers yet.
        return;
    }

    mCurrentWorld = world;
    mScreenIndex = screenIndex;

    if (screenIndex == 0 && world == GetWorld(0))
    {
        mNumFrustumCulled = 0;
        mNumOcclusionCulled = 0;
    }

    mTargetScreenFilter = -1;

#if SUPPORTS_SECOND_SCREEN && !EDITOR
    // One world per screen is the primary mechanism, but a scene authored in the
    // editor with per-node Target Screen lives entirely in world 0. When the game
    // hasn't populated the second world, Engine.cpp hands us world 0 again for
    // screen 1, and this filter prunes each scene-root subtree to the screen it
    // was assigned. Harmless when the worlds really are separate -- an authored
    // single-screen scene keeps the default Target Screen of 0.
    mTargetScreenFilter = screenIndex;
#endif

    // When world 0 is being rendered for both screens, the world's single active
    // camera can only serve one of them. Point it at the camera inside the
    // subtree we're about to draw for the duration of this screen -- the C3D
    // backend reads World::GetActiveCamera() directly, so overriding on the world
    // is what keeps the projection matrices in sync with the filtered draw list.
    Camera3D* prevCameraOverride = world->GetCameraOverride();
    bool restoreCameraOverride = false;

    if (mTargetScreenFilter > 0 && prevCameraOverride == nullptr)
    {
        Camera3D* screenCamera = world->FindCameraForScreen((uint8_t)mTargetScreenFilter);

        if (screenCamera != nullptr)
        {
            world->SetCameraOverride(screenCamera);
            restoreCameraOverride = true;
        }
    }

    bool inGame = IsGameTickEnabled();
    float gameDeltaTime = GetEngineState()->mGameDeltaTime;
    float realDeltatime = GetEngineState()->mRealDeltaTime;
    bool enable3D = mEnable3dRendering;

#if EDITOR
    if (GetEditorState()->GetEditorMode() == EditorMode::Scene2D)
    {
        enable3D = false;
    }

    if (!IsPlayingInEditor() && GetEditorState()->mSceneScreenFilter >= 0)
    {
        mTargetScreenFilter = GetEditorState()->mSceneScreenFilter;
    }
#endif

    // Update Renderer's overlay widgets (not widgets in the world.)
    if (mScreenIndex == 0)
    {
        SCOPED_FRAME_STAT("Overlay");

        static std::vector<NodePtrWeak> sTickNodes;
        sTickNodes.clear();

        if (mStatsWidget != nullptr && mStatsWidget->IsVisible()) { mStatsWidget->PrepareTick(sTickNodes, inGame, true); }
        if (mConsoleWidget != nullptr && mConsoleWidget->IsVisible()) { mConsoleWidget->PrepareTick(sTickNodes, inGame, true); }

        for (uint32_t i = 0; i < sTickNodes.size(); ++i)
        {
            Node* node = sTickNodes[i].Get();

            if (node)
            {
                if (inGame)
                {
                    node->Tick(gameDeltaTime);
                }
                else
                {
                    node->EditorTick(realDeltatime);
                }
            }
        }
    }

    Camera3D* activeCamera = world->GetActiveCamera();

    // On 3DS especially, we want to cull before syncing with the GPU
    // otherwise it increases GPU idle time.
    {
        SCOPED_FRAME_STAT("Culling");

        Gizmos::BeginFrame();
        GatherDrawData(world);

        if (enable3D)
        {
            if (activeCamera != nullptr)
            {
                activeCamera->ComputeMatrices();
            }

            GatherLightData(world);

            // Occlusion first: it is a bit test per draw, so the frustum
            // math is only spent on draws that survive it.
            OcclusionCull(world, activeCamera);

            if (mFrustumCulling)
            {
                FrustumCull(activeCamera);
            }
        }
    }


    // Still update UI and cull when minimized (to update animation and particle simulation)
    if (!GetEngineState()->mWindowMinimized)
    {
        {
#if !SYNC_ON_END_FRAME
            SCOPED_FRAME_STAT("Vsync");
#endif
            BeginFrame();
        }

        BEGIN_FRAME_STAT("Render");

        if (GFX_IsLightBakeInProgress())
        {
            GFX_UpdateLightBake();
        }

        GFX_BeginScreen(mScreenIndex);

        uint32_t numViews = GFX_GetNumViews();

        for (uint32_t view = 0; view < numViews; ++view)
        {
            GFX_BeginView(view);

            uint32_t windowWidth = (mScreenIndex == 0) ? GetEngineState()->mWindowWidth : GetEngineState()->mSecondWindowWidth;
            uint32_t windowHeight = (mScreenIndex == 0) ? GetEngineState()->mWindowHeight : GetEngineState()->mSecondWindowHeight;

            glm::uvec4 vp = GetViewport();
            glm::uvec4 svp = GetSceneViewport();

            // The scene viewport is adjusted for render resolution. Matches scene color image / depth image.
            uint32_t sceneViewportX = svp.x;
            uint32_t sceneViewportY = svp.y;
            uint32_t sceneViewportWidth = svp.z;
            uint32_t sceneViewportHeight = svp.w;

            // The regular viewport matches the swapchain image. Used in UI rendering.
            uint32_t viewportX = vp.x;
            uint32_t viewportY = vp.y;
            uint32_t viewportWidth = vp.z;
            uint32_t viewportHeight = vp.w;

            if (enable3D && activeCamera != nullptr)
            {
                if (mEnablePathTracing)
                {
                    GFX_SetViewport(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                    GFX_SetScissor(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                    GFX_BeginRenderPass(RenderPassId::Forward);
                    GFX_EndRenderPass();

                    GFX_PathTrace();
                }
                else
                {
                    // ***************
                    //  Shadow Depths
                    // ***************
                    // TODO: Multi-light shadow casters. For now we only render the depth
                    // pass for the first DirectionalLight3D the scene exposes. Receivers
                    // sample `shadowSampler` (set=0, binding=1) using `mShadowViewProj`
                    // which is populated alongside the camera view-proj in
                    // VulkanContext::UpdateGlobalUniformData.
                    GFX_SetViewport(0, 0, SHADOW_MAP_RESOLUTION, SHADOW_MAP_RESOLUTION, false);
                    GFX_SetScissor(0, 0, SHADOW_MAP_RESOLUTION, SHADOW_MAP_RESOLUTION, false);

                    GFX_BeginRenderPass(RenderPassId::Shadows);

                    DirectionalLight3D* dirLight = nullptr;
                    {
                        const std::vector<Light3D*>& lights = world->GetLights();
                        for (Light3D* light : lights)
                        {
                            if (light != nullptr && light->IsDirectionalLight3D())
                            {
                                dirLight = static_cast<DirectionalLight3D*>(light);
                                break;
                            }
                        }
                    }

                    if (dirLight && dirLight->ShouldCastShadows())
                    {
                        RenderDraws(mShadowDraws, PipelineConfig::Shadow);
                    }

                    GFX_EndRenderPass();

                    GFX_SetViewport(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                    GFX_SetScissor(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);

                    // ******************
                    //  Forward Pass
                    // ******************
                    GFX_BeginRenderPass(RenderPassId::Forward);

                    // One eye everywhere except Vulkan with stereo switched on.
                    const uint32_t numEyes = GFX_GetNumEyes();
                    for (uint32_t eye = 0; eye < numEyes; ++eye)
                    {
                        GFX_BeginEye(eye, false);

                        if (GetDebugMode() != DEBUG_WIREFRAME)
                        {
                            GFX_EnableMaterials(true);

                            GFX_SetPipelineState(PipelineConfig::Forward);
                            RenderDraws(mOpaqueDraws);
                            RenderDraws(mSimpleShadowDraws);
                            // Reset state that was altered by shadow mesh draws.
                            GFX_SetPipelineState(PipelineConfig::Forward);
                            RenderDraws(mPostShadowOpaqueDraws);

                            RenderDraws(mTranslucentDraws);

                            RenderDebugDraws(mDebugDraws);
                            RenderDebugDraws(Gizmos::GetSolidDraws());

                            GFX_EnableMaterials(false);
                        }

                        RenderDraws(mWireframeDraws, PipelineConfig::Wireframe);
                        RenderDebugDraws(mDebugDraws, PipelineConfig::Wireframe);
                        RenderDebugDraws(Gizmos::GetWireDraws(), PipelineConfig::Wireframe);

                        if (GetDebugMode() == DEBUG_COLLISION)
                        {
                            RenderDebugDraws(mCollisionDraws, PipelineConfig::Collision);
                        }

                        // Native-addon custom render passes. Runs after opaque +
                        // translucent + debug + gizmo draws so addons (e.g. the
                        // Gaussian Splat addon) can alpha-composite over the
                        // rendered scene, and before the world's line buffer so
                        // debug overlays still draw on top. See
                        // Renderer::RegisterCustomRenderPass.
                        RunCustomRenderPasses();

                        GFX_DrawLines(world->GetLines());
                        GFX_DrawLines(Gizmos::GetLines());
                    }
                    GFX_EndEyes(false);

                    GFX_EndRenderPass();
                }

                // ******************
                //  Post Process
                // ******************

                GFX_SetViewport(0, 0, windowWidth, windowHeight);
                GFX_SetScissor(0, 0, windowWidth, windowHeight);

                GFX_RenderPostProcessPasses();

#if EDITOR
                GFX_BeginRenderPass(RenderPassId::Selected);

                GFX_SetViewport(viewportX, viewportY, viewportWidth, viewportHeight);
                GFX_SetScissor(viewportX, viewportY, viewportWidth, viewportHeight);

                RenderSelectedGeometry(world);

                GFX_EndRenderPass();
#endif
                GFX_SetViewport(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                GFX_SetScissor(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
            }
            else
            {
                GFX_SetViewport(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                GFX_SetScissor(sceneViewportX, sceneViewportY, sceneViewportWidth, sceneViewportHeight);
                GFX_BeginRenderPass(RenderPassId::Clear);
                GFX_EndRenderPass();
            }

            // ******************
            //  UI
            // ******************
            // Set the scissor as well as the viewport. Both branches above leave
            // the scissor at the SCENE viewport, which is the window viewport
            // scaled by Resolution Scale (GetSceneViewport) -- with a scale below
            // 1.0 the UI would be clipped to that smaller rect until the first
            // drawable widget happened to set its own scissor in Widget::Render.
            // Widgets that are laid out but non-drawable (Canvas, plain Widget)
            // never set one at all.
            GFX_SetViewport(viewportX, viewportY, viewportWidth, viewportHeight);
            GFX_SetScissor(viewportX, viewportY, viewportWidth, viewportHeight);
            GFX_BeginRenderPass(RenderPassId::Ui);
            {
                const uint32_t numEyes = GFX_GetNumEyes();
                for (uint32_t eye = 0; eye < numEyes; ++eye)
                {
                    GFX_BeginEye(eye, true);
                    RenderDraws(mWidgetDraws);
                }
                GFX_EndEyes(true);
            }
            GFX_EndRenderPass();
        }

        END_FRAME_STAT("Render");

#if EDITOR
        if (GetSecondScreenPreview()->IsEnabled())
        {
            GetSecondScreenPreview()->Render();
        }

        if (GetGamePreview()->IsEnabled())
        {
            GetGamePreview()->Render();
        }

        if (GetAnimationBrowser()->IsEnabled())
        {
            GetAnimationBrowser()->Render();
        }

        EditorExtras::RenderOffscreen();

        if (GetBoneMaskEditor()->IsEnabled())
        {
            GetBoneMaskEditor()->Render();
        }

        // After secondary screen rendering, widget rects contain screen 1 coordinates.
        // Recompute them for screen 0 so that Draw2dSelections (which runs before the
        // next Render call) reads correct editor-viewport rects.
        if (GetSecondScreenPreview()->IsEnabled() || GetGamePreview()->IsEnabled())
        {
            World* w = GetWorld(0);
            if (w != nullptr && w->GetRootNode() != nullptr)
            {
                w->GetRootNode()->Traverse([](Node* node) -> bool {
                    if (node->IsWidget())
                    {
                        static_cast<Widget*>(node)->MarkDirty();
                        static_cast<Widget*>(node)->UpdateRect();
                    }
                    return true;
                });
            }
        }
#endif

#if EDITOR
        ProcessPendingEditorScreenshots();
#endif

        {
#if SYNC_ON_END_FRAME
            SCOPED_FRAME_STAT("Vsync");
#endif
            EndFrame();
        }
    }

    UpdateDebugDraws();

    if (restoreCameraOverride)
    {
        world->SetCameraOverride(prevCameraOverride);
    }

    mTargetScreenFilter = -1;
    mCurrentWorld = nullptr;
}

void Renderer::RenderShadowCasters(World* world)
{
//    if (Renderer::Get()->GetShadowCaster() != nullptr)
//    {
//        for (Actor* actor : mActors)
//        {
//            actor->RenderWithPipeline(Renderer::Get()->GetShadowCaster()->GetPipeline());
//        }
//    }
}

void Renderer::RenderSelectedGeometry(World* world)
{
#if EDITOR
    // Don't render selected geometry when in paint mode
    // We still want to make editing selection easy, so if Ctrl is down
    // then render selected geometry still.
    if (GetEditorState()->GetPaintMode() != PaintMode::None && 
        !IsControlDown())
        return;

    // Rendering selected geometry while playing looks bad,
    // so just skip rendering selected unless we find a good use-case.
    if (!GetEditorState()->mPlayInEditor ||
        GetEditorState()->mEjected ||
        GetEditorState()->mPlayInGameWindow)
    {
        std::vector<Node*> selectedNodes = GetEditorState()->GetSelectedNodes();

        for (uint32_t i = 0; i < selectedNodes.size(); ++i)
        {
            if (selectedNodes[i]->GetWorld() == world)
            {
                const bool renderChildren = selectedNodes[i]->IsSceneLinked();
                selectedNodes[i]->RenderSelected(renderChildren);
            }
        }
    }
#endif
}

#if EDITOR
void Renderer::RenderSecondScreen(World* world, Image* colorTarget, Image* depthTarget,
                                   uint32_t width, uint32_t height, Camera3D* cameraOverride,
                                   int32_t targetScreen, bool drawAccumulatedDebugDraws)
{
    if (world == nullptr || colorTarget == nullptr || depthTarget == nullptr)
        return;
    if (world->GetRootNode() == nullptr)
        return;

    // Save current state
    World* prevWorld = mCurrentWorld;
    uint32_t prevScreenIndex = mScreenIndex;
    uint32_t prevSecondW = GetEngineState()->mSecondWindowWidth;
    uint32_t prevSecondH = GetEngineState()->mSecondWindowHeight;

    mCurrentWorld = world;
    mScreenIndex = 1;
    mTargetScreenFilter = targetScreen;

    // Override second screen dimensions so GetScreenResolution(1) and
    // GetViewportWidth/Height(1) return the render target size, not the monitor size.
    GetEngineState()->mSecondWindowWidth = width;
    GetEngineState()->mSecondWindowHeight = height;

    // Use the provided camera override, or find the scene's own camera.
    // Prefer the one marked "Main Camera", fall back to the first Camera3D found.
    Camera3D* camera = cameraOverride;
    if (camera == nullptr)
    {
        std::vector<Camera3D*> cameras;
        world->FindNodes(cameras);
        Camera3D* firstCam = nullptr;
        for (Camera3D* cam : cameras)
        {
            if (firstCam == nullptr)
                firstCam = cam;
            if (cam->GetIsMainCamera())
            {
                camera = cam;
                break;
            }
        }
        if (camera == nullptr)
            camera = firstCam;
    }

    // Set camera override so GetActiveCamera() returns this camera
    // instead of the editor camera. This ensures global uniforms use the right VP matrices.
    world->SetCameraOverride(camera);

    // Force widgets dirty so they recompute rects/vertices for this screen's resolution.
    // They were already marked clean during the main Render() pass for screen 0.
    // Redirect widget MultiBuffer writes to secondary slots so the main render's
    // vertex data (in slots 0..MAX_FRAMES-1) is not overwritten.
    GetVulkanContext()->SetMultiBufferFrameOffset(MAX_FRAMES);
    world->GetRootNode()->Traverse([](Node* node) -> bool {
        if (node->IsWidget())
        {
            static_cast<Widget*>(node)->MarkDirty();
        }
        return true;
    });

    // Gather draw data and lighting.
    // The offset is active so widget PreRender() writes vertex data to secondary
    // slots. 3D mesh nodes don't write to MultiBuffer during GatherDrawData, so
    // they are unaffected.
    GatherDrawData(world);

    // Clear offset before the forward pass — 3D mesh Render() calls need to read
    // their vertex data from the primary slots.
    GetVulkanContext()->SetMultiBufferFrameOffset(0);

    // With no camera in the scene the pass falls back to the active (editor) camera.
    // Its matrices were built for the editor viewport's aspect ratio, so they must be
    // rebuilt for this target too or the image comes out stretched.
    Camera3D* matrixCamera = (camera != nullptr) ? camera : world->GetActiveCamera();
    if (matrixCamera != nullptr)
    {
        matrixCamera->ComputeMatrices();
    }

    GatherLightData(world);

    OcclusionCull(world, camera);

    if (mFrustumCulling && camera != nullptr)
    {
        FrustumCull(camera);
    }

    GFX_SetFog(world->GetFogSettings());

    // Update global uniforms with the preview camera's VP matrices and lighting
    GetVulkanContext()->UpdateGlobalUniformData();
    GetVulkanContext()->UpdateGlobalDescriptorSet();

    GFX_SetViewport(0, 0, width, height, false);
    GFX_SetScissor(0, 0, width, height, false);

    // Forward pass targeting offscreen images
    {
        RenderPassSetup rpSetup;
        rpSetup.mColorImages[0] = colorTarget;
        rpSetup.mDepthImage = depthTarget;
        rpSetup.mLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        rpSetup.mStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        rpSetup.mDepthLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        rpSetup.mDepthStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        rpSetup.mPreLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        rpSetup.mPostLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        rpSetup.mDebugName = "3DS Preview Forward";

        // Force alpha = 1.0 so the offscreen target is fully opaque when
        // displayed via ImGui::Image (which alpha-blends against its background).
        glm::vec4 clearColor = GetClearColor();
        clearColor.a = 1.0f;
        GetVulkanContext()->BeginVkRenderPass(rpSetup, true, clearColor);

        // Only record draws if the pass actually began — BeginVkRenderPass skips
        // (leaving no active pass) when its render pass/framebuffer can't be
        // created, e.g. a Game Preview resolution that exhausts VRAM. Issuing
        // draws outside a render pass would crash the driver.
        if (GetVulkanContext()->IsVkRenderPassActive())
        {
            if (GetDebugMode() != DEBUG_WIREFRAME)
            {
                GFX_EnableMaterials(true);

                GFX_SetPipelineState(PipelineConfig::Forward);
                RenderDraws(mOpaqueDraws);
                RenderDraws(mSimpleShadowDraws);
                GFX_SetPipelineState(PipelineConfig::Forward);
                RenderDraws(mPostShadowOpaqueDraws);
                RenderDraws(mTranslucentDraws);
                if (drawAccumulatedDebugDraws)
                {
                    RenderDebugDraws(mDebugDraws);
                    RenderDebugDraws(Gizmos::GetSolidDraws());
                }

                GFX_EnableMaterials(false);
            }

            RenderDraws(mWireframeDraws, PipelineConfig::Wireframe);
            if (drawAccumulatedDebugDraws)
            {
                RenderDebugDraws(mDebugDraws, PipelineConfig::Wireframe);
                RenderDebugDraws(Gizmos::GetWireDraws(), PipelineConfig::Wireframe);
            }

            // Native-addon custom render passes — same hook as in the main
            // Render() path, so addons (the Gaussian Splat renderer in particular)
            // appear in the Game Preview / Second Screen panel using THAT panel's
            // camera, not just the editor viewport.
            RunCustomRenderPasses();

            GFX_DrawLines(world->GetLines());
            GFX_DrawLines(Gizmos::GetLines());
        }

        // End render pass directly — GFX_EndRenderPass() requires mCurrentRenderPassId
        // to be set via BeginRenderPass(RenderPassId), but we used BeginVkRenderPass().
        // No-ops if the pass above was skipped.
        GetVulkanContext()->EndVkRenderPass();
    }

    // UI pass for widgets — re-enable secondary buffer offset so widget draw calls
    // bind the secondary vertex buffers (written during GatherDrawData above).
    {
        GetVulkanContext()->SetMultiBufferFrameOffset(MAX_FRAMES);

        RenderPassSetup rpSetup;
        rpSetup.mColorImages[0] = colorTarget;
        rpSetup.mLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        rpSetup.mStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        rpSetup.mPreLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        rpSetup.mPostLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        rpSetup.mDebugName = "3DS Preview UI";

        GetVulkanContext()->BeginVkRenderPass(rpSetup, true);

        if (GetVulkanContext()->IsVkRenderPassActive())
        {
            GFX_SetViewport(0, 0, width, height, false);
            GFX_SetScissor(0, 0, width, height, false);
            RenderDraws(mWidgetDraws);
        }

        GetVulkanContext()->EndVkRenderPass();

        GetVulkanContext()->SetMultiBufferFrameOffset(0);
    }

    // Clear the camera override
    world->SetCameraOverride(nullptr);

    // Restore state BEFORE recomputing widget rects, so GetViewport() returns
    // screen 0's editor viewport rather than the secondary screen's viewport.
    mTargetScreenFilter = -1;
    mCurrentWorld = prevWorld;
    mScreenIndex = prevScreenIndex;
    GetEngineState()->mSecondWindowWidth = prevSecondW;
    GetEngineState()->mSecondWindowHeight = prevSecondH;

    // Restore global uniforms and fog for main world
    if (mCurrentWorld != nullptr)
    {
        GFX_SetFog(mCurrentWorld->GetFogSettings());
        GetVulkanContext()->UpdateGlobalUniformData();
        GetVulkanContext()->UpdateGlobalDescriptorSet();
    }

    // Mark widgets dirty so the next main Render() frame
    // recomputes rects for screen 0's resolution.
    world->GetRootNode()->Traverse([](Node* node) -> bool {
        if (node->IsWidget())
        {
            static_cast<Widget*>(node)->MarkDirty();
        }
        return true;
    });
}
#endif

void Renderer::UpdateDebugDraws()
{
#if DEBUG_DRAW_ENABLED
    float deltaTime = GetAppClock()->DeltaTime();
    for (int32_t i = int32_t(mDebugDraws.size()) - 1; i >= 0; --i)
    {
        mDebugDraws[i].mLife -= deltaTime;

        if (mDebugDraws[i].mLife <= 0.0f)
        {
            mDebugDraws.erase(mDebugDraws.begin() + i);
        }
    }
#endif
}

const std::vector<LightData>& Renderer::GetLightData() const
{
    return mLightData;
}

void Renderer::SetClearColor(const glm::vec4& color)
{
    mClearColor = color;
}

glm::vec4 Renderer::GetClearColor() const
{
    return mClearColor;
}

void Renderer::SetSelectedColor(const glm::vec4& color)
{
    mSelectedColor = color;
}

glm::vec4 Renderer::GetSelectedColor() const
{
    return mSelectedColor;
}

void Renderer::SetSelectedCheckerSize(float size)
{
    mSelectedCheckerSize = size;
}

float Renderer::GetSelectedCheckerSize() const
{
    return mSelectedCheckerSize;
}

void Renderer::BeginLightBake()
{
    GFX_BeginLightBake();
}

void Renderer::EndLightBake()
{
    GFX_EndLightBake();
}

bool Renderer::IsLightBakeInProgress() const
{
    return GFX_IsLightBakeInProgress();
}

float Renderer::GetLightBakeProgress() const
{
    return GFX_GetLightBakeProgress();
}

bool Renderer::IsLightFadeEnabled() const
{
    return mEnableLightFade;
}

void Renderer::EnableLightFade(bool enable)
{
    mEnableLightFade = enable;
}

void Renderer::SetLightFadeLimit(uint32_t limit)
{
    mLightFadeLimit = limit;
}

uint32_t Renderer::GetLightFadeLimit() const
{
    return mLightFadeLimit;
}

void Renderer::SetLightFadeSpeed(float speed)
{
    mLightFadeSpeed = speed;
}

float Renderer::GetLightFadeSpeed() const
{
    return mLightFadeSpeed;
}

void Renderer::SetColorScale(float colorScale)
{
    int32_t intColorScale = uint32_t(colorScale + 0.5f);

    // Only 1, 2, 4 are supported.
    if (intColorScale == 4)
    {
        mColorScale = 4.0f;
    }
    else if (intColorScale == 2)
    {
        mColorScale = 2.0f;
    }
    else
    {
        mColorScale = 1.0f;
    }
}

float Renderer::GetColorScale() const
{
    OCT_ASSERT(mColorScale == 1.0f || mColorScale == 2.0f || mColorScale == 4.0f);
    return mColorScale;
}

float Renderer::GetColorScaleInverse() const
{
    if (mColorScale == 2.0f)
        return 0.5f;
    else if (mColorScale == 4.0f)
        return 0.25f;

    return 1.0f;
}

bool Renderer::IsPostProcessPassEnabled(PostProcessPassId passId) const
{
    bool enabled = false;
    uint32_t iPass = uint32_t(passId);

    // Required post process passes.
    if (passId == PostProcessPassId::Tonemap)
        return true;

    if (iPass >= 0 &&
        iPass < uint32_t(PostProcessPassId::Count))
    {
        enabled = mPostProcessEnables[iPass];
    }

    return enabled;
}

void Renderer::EnablePostProcessPass(PostProcessPassId passId, bool enable)
{
    uint32_t iPass = uint32_t(passId);

    if (iPass >= 0 &&
        iPass < uint32_t(PostProcessPassId::Count))
    {
        mPostProcessEnables[iPass] = enable;
    }
}

void Renderer::SetResolutionScale(float scale)
{
    scale = glm::clamp(scale, 0.1f, 2.0f);
    GetEngineState()->mGraphics.mResolutionScale = scale;
}

float Renderer::GetResolutionScale() const
{
    return GetEngineState()->mGraphics.mResolutionScale;
}

uint32_t Renderer::GetRaysPerPixel() const
{
    return mRaysPerPixel;
}

uint32_t Renderer::GetMaxBounces() const
{
    return mMaxBounces;
}

bool Renderer::IsPathTraceAccumulationEnabled() const
{
    return mPathTraceAccumulate;
}

uint32_t Renderer::GetBakeRaysPerVertex() const
{
    return mBakeRaysPerVertex;
}

uint32_t Renderer::GetBakeMaxBounces() const
{
    return mBakeMaxBounces;
}

float Renderer::GetBakeShadowBias() const
{
    return mBakeShadowBias;
}

uint32_t Renderer::GetBakeIndirectIterations() const
{
    return mBakeIndirectIterations;
}

uint32_t Renderer::GetBakeDiffuseDirectPasses() const
{
    return mBakeDiffuseDirectPasses;
}

uint32_t Renderer::GetBakeDiffuseIndirectPasses() const
{
    return mBakeDiffuseIndirectPasses;
}

glm::vec4 Renderer::GetSkyZenithColor() const
{
    return mSkyZenithColor;
}

glm::vec4 Renderer::GetSkyHorizonColor() const
{
    return mSkyHorizonColor;
}

glm::vec4 Renderer::GetGroundColor() const
{
    return mGroundColor;
}

// TODO: Might have to adjust these to handle 3DS (two screens) and split-screen
uint32_t Renderer::GetViewportX(int32_t screenIdx)
{
    if (screenIdx == -1)
    {
        screenIdx = mScreenIndex;
    }

    // Non-primary screens render to standalone offscreen targets at origin (0,0).
    if (screenIdx != 0)
    {
        return 0;
    }

#if EDITOR
    return (IsPlayingInEditor() && !GetEditorState()->mEjected && !GetEditorState()->mPlayInGameWindow) ? 0 : GetEditorState()->mViewportX;
#else
    return uint32_t(0);
#endif
}

uint32_t Renderer::GetViewportY(int32_t screenIdx)
{
    if (screenIdx == -1)
    {
        screenIdx = mScreenIndex;
    }

    // Non-primary screens render to standalone offscreen targets at origin (0,0).
    if (screenIdx != 0)
    {
        return 0;
    }

#if EDITOR
    return (IsPlayingInEditor() && !GetEditorState()->mEjected && !GetEditorState()->mPlayInGameWindow) ? 0 : GetEditorState()->mViewportY;
#else
    return uint32_t(0);
#endif
}

uint32_t Renderer::GetViewportWidth(int32_t screenIdx)
{
    if (screenIdx == -1)
    {
        screenIdx = mScreenIndex;
    }

    // Non-primary screens render to standalone offscreen targets at their own resolution.
    if (screenIdx != 0)
    {
        return glm::max<uint32_t>(GetEngineState()->mSecondWindowWidth, 1);
    }

    uint32_t windowWidth = GetEngineState()->mWindowWidth;

#if EDITOR
    windowWidth = (IsPlayingInEditor() && !GetEditorState()->mEjected && !GetEditorState()->mPlayInGameWindow) ? windowWidth : GetEditorState()->mViewportWidth;
#endif

    windowWidth = glm::max<uint32_t>(windowWidth, 1);
    return windowWidth;
}

uint32_t Renderer::GetViewportHeight(int32_t screenIdx)
{
    if (screenIdx == -1)
    {
        screenIdx = mScreenIndex;
    }

    // Non-primary screens render to standalone offscreen targets at their own resolution.
    if (screenIdx != 0)
    {
        return glm::max<uint32_t>(GetEngineState()->mSecondWindowHeight, 1);
    }

    uint32_t windowHeight = GetEngineState()->mWindowHeight;

#if EDITOR
    windowHeight = (IsPlayingInEditor() && !GetEditorState()->mEjected && !GetEditorState()->mPlayInGameWindow) ? windowHeight : GetEditorState()->mViewportHeight;
#endif

    windowHeight = glm::max<uint32_t>(windowHeight, 1);
    return windowHeight;
}

glm::uvec4 Renderer::GetViewport(int32_t screenIdx)
{
    return glm::uvec4(GetViewportX(screenIdx), GetViewportY(screenIdx), GetViewportWidth(screenIdx), GetViewportHeight(screenIdx));
}

glm::uvec4 Renderer::GetSceneViewport(int32_t screenIdx)
{
    float resScale = GetEngineState()->mGraphics.mResolutionScale;
    int32_t vx = GetViewportX(screenIdx);
    int32_t vy = GetViewportY(screenIdx);
    int32_t vw = GetViewportWidth(screenIdx);
    int32_t vh = GetViewportHeight(screenIdx);

    vx = uint32_t(vx * resScale + 0.5f);
    vy = uint32_t(vy * resScale + 0.5f);
    vw = uint32_t(vw * resScale + 0.5f);
    vh = uint32_t(vh * resScale + 0.5f);

    return glm::uvec4(vx, vy, vw, vh);
}
