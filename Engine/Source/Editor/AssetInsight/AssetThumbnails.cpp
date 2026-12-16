#if EDITOR

#include "AssetThumbnails.h"

#include "EditorImageCache.h"
#include "EditorState.h"

#include "AssetManager.h"
#include "Asset.h"
#include "Assets/Material.h"
#include "Assets/StaticMesh.h"
#include "Assets/Texture.h"
#include "Nodes/3D/Camera3d.h"
#include "Nodes/3D/DirectionalLight3d.h"
#include "Nodes/3D/StaticMesh3d.h"
#include "Renderer.h"
#include "World.h"
#include "Engine.h"
#include "Log.h"

#if API_VULKAN
#include "Graphics/GraphicsTypes.h"
#include "Graphics/Vulkan/Image.h"
#include "Graphics/Vulkan/DestroyQueue.h"
#include "Graphics/Vulkan/VulkanUtils.h"
#include "backends/imgui_impl_vulkan.h"
#endif

#include <algorithm>
#include <cstring>
#include <deque>
#include <unordered_map>

namespace AssetThumbnails
{

#if API_VULKAN

static const uint32_t kSize = 128;
static const size_t kMaxEntries = 400;

enum class State { Queued, Ready, Failed };

struct Entry
{
    State mState = State::Queued;
    ImTextureID mId = 0;
    Image* mImage = nullptr;       // Owned render target; null for textures, which show their own image.
    uint32_t mGeneration = 0;      // Texture resource generation the id was made for.
    uint32_t mLastUsedFrame = 0;
};

static std::unordered_map<AssetStub*, Entry> sEntries;
static std::deque<AssetStub*> sQueue;

static World* sWorld = nullptr;
static Camera3D* sCamera = nullptr;
static StaticMesh3D* sMeshNode = nullptr;
static Image* sDepth = nullptr;

static bool IsType(AssetStub* stub, TypeId type)
{
    return stub != nullptr && stub->mType == type;
}

static bool IsMaterial(AssetStub* stub)
{
    // Material is a base class; a stub carries the concrete type, so ask a loaded
    // instance, or fall back to the type name for one that isn't loaded yet.
    if (stub == nullptr)
        return false;
    if (stub->mAsset != nullptr)
        return stub->mAsset->As<Material>() != nullptr;
    for (Factory* factory : Asset::GetFactoryList())
    {
        if (factory->GetType() == stub->mType)
            return strstr(factory->GetClassName(), "Material") != nullptr;
    }
    return false;
}

bool IsSupported(AssetStub* stub)
{
    return IsType(stub, Texture::GetStaticType()) || IsType(stub, StaticMesh::GetStaticType()) || IsMaterial(stub);
}

static void Release(Entry& entry)
{
    // The id may be in this frame's draw list, so it is freed at the top of the next frame.
    if (entry.mId != 0)
        EditorImageCache::RetireTexture(entry.mId);
    if (entry.mImage != nullptr)
        GetDestroyQueue()->Destroy(entry.mImage);
    entry.mId = 0;
    entry.mImage = nullptr;
}

void Clear()
{
    for (auto& pair : sEntries)
        Release(pair.second);
    sEntries.clear();
    sQueue.clear();
}

static void EvictOld()
{
    if (sEntries.size() <= kMaxEntries)
        return;

    const uint32_t frame = GetEngineState()->mFrameNumber;
    for (auto it = sEntries.begin(); it != sEntries.end() && sEntries.size() > kMaxEntries * 3 / 4;)
    {
        // Anything shown in the last couple of seconds stays.
        if (it->second.mState != State::Queued && frame - it->second.mLastUsedFrame > 120)
        {
            Release(it->second);
            it = sEntries.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

ImTextureID Get(AssetStub* stub)
{
    if (!IsSupported(stub))
        return 0;

    auto it = sEntries.find(stub);
    if (it == sEntries.end())
    {
        sEntries[stub] = Entry();
        sQueue.push_back(stub);
        EvictOld();
        return 0;
    }

    Entry& entry = it->second;
    entry.mLastUsedFrame = GetEngineState()->mFrameNumber;

    // Changing a texture's filter or wrap mode rebuilds its image behind the same
    // pointer; the old view must not be drawn again.
    if (entry.mState == State::Ready && entry.mImage == nullptr)
    {
        Texture* texture = stub->mAsset ? stub->mAsset->As<Texture>() : nullptr;
        if (texture == nullptr || texture->GetResourceGeneration() != entry.mGeneration)
        {
            Release(entry);
            entry.mState = State::Queued;
            sQueue.push_back(stub);
            return 0;
        }
    }

    return entry.mState == State::Ready ? entry.mId : (ImTextureID)0;
}

static void EnsureWorld()
{
    if (sWorld != nullptr)
        return;

    sWorld = new World();
    sWorld->SpawnDefaultRoot();

    sCamera = sWorld->SpawnNode<Camera3D>();
    if (sCamera != nullptr)
    {
        sCamera->SetName("ThumbnailCamera");
        sWorld->SetActiveCamera(sCamera);
    }

    DirectionalLight3D* light = sWorld->SpawnNode<DirectionalLight3D>();
    if (light != nullptr)
    {
        light->SetName("ThumbnailLight");
        light->SetRotation(glm::vec3(-45.0f, 35.0f, 0.0f));
    }

    sMeshNode = sWorld->SpawnNode<StaticMesh3D>();
    if (sMeshNode != nullptr)
        sMeshNode->SetName("ThumbnailMesh");

    sWorld->SetAmbientLightColor(glm::vec4(0.45f, 0.45f, 0.5f, 1.0f));

    ImageDesc desc;
    desc.mWidth = kSize;
    desc.mHeight = kSize;
    desc.mFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
    desc.mUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    sDepth = new Image(desc, SamplerDesc(), "Thumbnail Depth");
    sDepth->Transition(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
}

static bool RenderMesh(StaticMesh* mesh, Material* material, Entry& entry)
{
    EnsureWorld();
    if (sCamera == nullptr || sMeshNode == nullptr || sDepth == nullptr || mesh == nullptr)
        return false;

    sMeshNode->SetStaticMesh(mesh);
    sMeshNode->SetMaterialOverride(material);

    const Bounds bounds = mesh->GetBounds();
    const float radius = glm::max(bounds.mRadius, 0.05f);
    const float distance = radius * 2.6f;
    const glm::vec3 direction = glm::normalize(glm::vec3(0.55f, 0.4f, 0.75f));
    sCamera->SetNearZ(glm::max(distance * 0.02f, 0.01f));
    sCamera->SetFarZ(distance * 10.0f);
    sCamera->SetWorldPosition(bounds.mCenter + direction * distance);
    sCamera->LookAt(bounds.mCenter, glm::vec3(0.0f, 1.0f, 0.0f));

    ImageDesc desc;
    desc.mWidth = kSize;
    desc.mHeight = kSize;
    desc.mFormat = VK_FORMAT_B8G8R8A8_UNORM;
    desc.mUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    SamplerDesc sampler;
    sampler.mAddressMode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    Image* color = new Image(desc, sampler, "Thumbnail Color");
    color->Transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    sWorld->Update(0.0f);

    // The camera takes its aspect ratio from the editor viewport size; lend it ours.
    EditorState* es = GetEditorState();
    const uint32_t prevX = es->mViewportX, prevY = es->mViewportY;
    const uint32_t prevW = es->mViewportWidth, prevH = es->mViewportHeight;
    es->mViewportX = 0;
    es->mViewportY = 0;
    es->mViewportWidth = kSize;
    es->mViewportHeight = kSize;

    const bool prevProxy = Renderer::Get()->IsProxyRenderingEnabled();
    Renderer::Get()->EnableProxyRendering(false);
    Renderer::Get()->RenderSecondScreen(sWorld, color, sDepth, kSize, kSize, sCamera, -1, false);
    Renderer::Get()->EnableProxyRendering(prevProxy);

    es->mViewportX = prevX;
    es->mViewportY = prevY;
    es->mViewportWidth = prevW;
    es->mViewportHeight = prevH;

    // Don't keep the asset alive through the preview node.
    sMeshNode->SetStaticMesh(nullptr);
    sMeshNode->SetMaterialOverride(nullptr);

    entry.mImage = color;
    entry.mId = (ImTextureID)ImGui_ImplVulkan_AddTexture(color->GetSampler(), color->GetView(),
                                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return entry.mId != 0;
}

void Render()
{
    if (sQueue.empty())
        return;

    AssetStub* stub = sQueue.front();
    sQueue.pop_front();

    auto it = sEntries.find(stub);
    if (it == sEntries.end())
        return;
    Entry& entry = it->second;

    if (stub->mAsset == nullptr)
        AssetManager::Get()->LoadAsset(*stub);
    Asset* asset = stub->mAsset;

    bool ok = false;
    if (asset != nullptr)
    {
        if (Texture* texture = asset->As<Texture>())
        {
            TextureResource* resource = texture->GetResource();
            if (resource != nullptr && resource->mImage != nullptr)
            {
                entry.mId = (ImTextureID)ImGui_ImplVulkan_AddTexture(resource->mImage->GetSampler(),
                    resource->mImage->GetView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                entry.mGeneration = texture->GetResourceGeneration();
                ok = entry.mId != 0;
            }
        }
        else if (StaticMesh* mesh = asset->As<StaticMesh>())
        {
            ok = RenderMesh(mesh, nullptr, entry);
        }
        else if (Material* material = asset->As<Material>())
        {
            StaticMesh* sphere = LoadAsset<StaticMesh>("SM_Sphere");
            ok = RenderMesh(sphere, material, entry);
        }
    }

    entry.mState = ok ? State::Ready : State::Failed;
}

#else

bool IsSupported(AssetStub*) { return false; }
ImTextureID Get(AssetStub*) { return 0; }
void Render() {}
void Clear() {}

#endif

}

#endif
