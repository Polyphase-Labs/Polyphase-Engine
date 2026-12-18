#if EDITOR

#include "ActionManager.h"
#include "EditorWidgets.h"
#include "BuildCache.h"

#if PLATFORM_WINDOWS
#include <Windows.h>
#include <ShlObj.h>
#endif

#if PLATFORM_LINUX || PLATFORM_MAC
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>   // getpid for addon-recovery sentinel.
#endif

#include <stdint.h>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <sys/stat.h>

#include <vector>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <functional>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <ctime>

#include "Log.h"
#include "EditorConstants.h"
#include "Constants.h"
#include "World.h"

// stb headers — implementations live in Engine/Source/Engine/stb_implementation.cpp.
// Here we only need the declarations to call stbi_load + stbir_resize +
// stbi_write_png from the Android-icon generation step.
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#include "Engine.h"
#include "AssetManager.h"
#include "EditorState.h"
#include "EditorUtils.h"
#include "CSharp/CSharpManager.h"
#include "TextureImportFixup/TextureImportFixupModal.h"
#include "SoundWaveImportFixup/SoundWaveImportFixupModal.h"
#include "Input/PlayerInputSystem.h"
#include "Assets/Scene.h"
#include "Assets/Texture.h"
#include "Assets/Timeline.h"
#include "Assets/StaticMesh.h"
#include "Assets/SkeletalMesh.h"
#include "Assets/SkeletalAnimationAsset.h"
#include "Assets/HumanoidAvatarAsset.h"
#include "Assets/SoundWave.h"
#include "Assets/MaterialLite.h"
#include "Assets/MaterialBase.h"
#include "Assets/MaterialInstance.h"
#include "Assets/Font.h"
#include "Assets/TinyLLMAsset.h"
#include "Assets/TinyLLMTokenizerAsset.h"
#include "AssetDir.h"
#include "EmbeddedFile.h"
#include "Utilities.h"
#include "EditorUtils.h"
#include "EditorImgui.h"
#include "ScriptEditor/ScriptEditorWindow.h"
#include "NodePath.h"
#include "SceneTools/SubSceneOverrides.h"
#include "SceneTools/Autosave.h"
#include "Timeline/TimelineActions.h"
#include "Log.h"

#include "Nodes/3D/Voxel3d.h"
#include "Nodes/3D/Terrain3d.h"
#include "Nodes/3D/TileMap2d.h"
#include "Assets/TileMap.h"
#include "TilePaint/TilePaintManager.h"
#include "TerrainSculpt/TerrainSculptManager.h"
#include "Nodes/3D/Mesh3d.h"
#include "VoxelSculpt/VoxelSculptManager.h"
#include "Nodes/3D/StaticMesh3d.h"
#include "Nodes/3D/Skybox3D.h"
#include "Nodes/3D/PointLight3d.h"
#include "Nodes/3D/SpotLight3d.h"
#include "Nodes/3D/DirectionalLight3d.h"
#include "Nodes/3D/Node3d.h"
#include "Nodes/3D/SkeletalMesh3d.h"
#include "Nodes/3D/Box3d.h"
#include "Nodes/3D/NavMesh3d.h"
#include "Nodes/3D/Spline3d.h"
#include "Nodes/3D/Sphere3d.h"
#include "Nodes/3D/Capsule3d.h"
#include "Nodes/3D/Particle3d.h"
#include "Nodes/3D/Audio3d.h"
#include "Nodes/3D/ShadowMesh3d.h"
#include "Nodes/3D/InstancedMesh3d.h"
#include "Nodes/3D/TextMesh3d.h"
#include "Nodes/3D/Camera3d.h"
#include "Nodes/Widgets/Widget.h"
#include "Nodes/Widgets/Canvas.h"
#include "Nodes/Widgets/Quad.h"
#include "Script.h"
#include "Datum.h"
#include "GamePreview/GamePreview.h"

#include "System/System.h"
#include "Packaging/PackagingSettings.h"
#include "Addons/NativeAddonManager.h"
#include "Addons/AddonManager.h"
#include "EditorUIHookManager.h"
#include "Packaging/BuildTargetRegistry.h"
#include "Packaging/BuiltInBuildTargets.h"
#include "Packaging/CiaPackager.h"
#include "Plugins/PolyphaseBuildTargetAPI.h"
#include "Packaging/PackagingWindow.h"
#include "Preferences/PreferencesManager.h"
#include "Preferences/External/LaunchersModule.h"

#include "Stream.h"
#include "ContentObfuscation.h"
#include "ContentPak.h"
#include "document.h"
#include "imgui.h"

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/pbrmaterial.h>    // AI_MATKEY_GLTF_ALPHAMODE / GLTF_ALPHACUTOFF (vendored Assimp uses the old header name)

#define SUB_SCENE_HIER_WARN_TEXT "Cannot modify sub-scene hierarchy. Must unlink scene first."

ActionManager* ActionManager::sInstance = nullptr;

static bool IsMeshImportExtension(const std::string& ext)
{
    return ext == ".glb" || ext == ".gltf" || ext == ".fbx"
        || ext == ".dae" || ext == ".obj";
}

static void GatherMeshImportTypes(const char* path, std::vector<TypeId>& outImportTypes, std::vector<int32_t>& meshIndices)
{
    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFile(path, aiProcess_FlipUVs);
    
    bool hasCollisionMeshes = false;

    for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
    {
        if (IsAiCollisionMesh(scene->mMeshes[m]))
        {
            hasCollisionMeshes = true;
        }
        else
        {
            TypeId typeId = scene->mMeshes[m]->HasBones() ? SkeletalMesh::GetStaticType() : StaticMesh::GetStaticType();
            outImportTypes.push_back(typeId);
            meshIndices.push_back(int32_t(m));
        }
    }

    if (outImportTypes.size() > 1 && hasCollisionMeshes)
    {
        LogWarning("File has collision meshes but more than one non-collision mesh. Simple collision importing will be ignored.");
    }
}

// Inputs for ImportSceneMaterials / ImportOrFetchMaterialTexture, decoupling the
// helper from SceneImportOptions vs MeshImportOptions. mIsReimport / mReimportTextures
// are scene-import-only knobs; mesh-asset import always passes them as false.
struct MaterialImportContext
{
    AssetDir*       mTargetDir = nullptr;          // where M_/T_ assets land
    std::string     mImportDir;                    // source-file dir (trailing slash)
    std::string     mAssetNameStem;                // sceneName or mesh-file basename
    std::string     mUserPrefix;                   // user's prefix, may be empty
    ShadingModel    mDefaultShadingModel = ShadingModel::Lit;
    VertexColorMode mDefaultVertexColorMode = VertexColorMode::None;
    bool            mImportMaterials = true;
    bool            mImportTextures = true;
    bool            mIsReimport = false;
    bool            mReimportTextures = false;
    // When true, M_/T_ assets are named without the per-scene stem and an existing
    // asset of that name is reused (not duplicated). mTargetDir is the shared folder.
    bool            mShareAssets = false;
};

// glTF's baseColorFactor, as MaterialLite wants it. glTF stores it linear; a project in the
// default gamma pipeline shades in display space, so the colour converts unless the project
// is linear. Other formats keep the material default: they have no equivalent key that means
// the same thing, and a textured FBX's diffuse is usually a leftover grey.
static bool GetGltfBaseColor(const aiMaterial* material, glm::vec4& outColor)
{
    aiString alphaMode;
    aiColor4D factor;
    if (material->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) != aiReturn_SUCCESS ||
        material->Get(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_BASE_COLOR_FACTOR, factor) != aiReturn_SUCCESS)
    {
        return false;
    }

    outColor = glm::vec4(factor.r, factor.g, factor.b, factor.a);
    if (!GetEngineConfig()->mLinearColorSpace)
    {
        for (int32_t c = 0; c < 3; ++c)
        {
            const float v = glm::clamp(outColor[c], 0.0f, 1.0f);
            outColor[c] = (v <= 0.0031308f) ? 12.92f * v : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
        }
    }
    return true;
}

// The asset name of an embedded texture in share mode. Every source file numbers its embedded
// images from zero, so the number can't be the identity: the bytes are. Two files embedding the
// same image still share one asset, and two different images never meet.
static std::string SharedEmbeddedTextureName(const aiScene* scene, const std::string& texturePath)
{
    const int32_t index = std::atoi(texturePath.c_str() + 1);
    if (index < 0 || uint32_t(index) >= scene->mNumTextures)
    {
        return "Texture" + texturePath.substr(1);
    }

    const aiTexture* texture = scene->mTextures[index];
    const size_t size = texture->mHeight == 0 ? size_t(texture->mWidth)
                                              : size_t(texture->mWidth) * texture->mHeight * sizeof(aiTexel);
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(texture->pcData);
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i)
    {
        hash = (hash ^ bytes[i]) * 16777619u;
    }

    char suffix[16];
    snprintf(suffix, sizeof(suffix), "_%08x", hash);
    std::string base = texture->mFilename.length > 0 ? EditorGetAssetNameFromPath(texture->mFilename.C_Str()) : std::string("Texture");
    return base + suffix;
}

// The same for a texture beside the model. Kits name their files alike, colormap.png in every
// one, so the name can't be the identity either. A file that can't be read keeps its plain name,
// and the import reports it the usual way.
static std::string SharedExternalTextureName(const std::string& texturePath, const std::string& importDir)
{
    std::string base = EditorGetAssetNameFromPath(texturePath);
    if (base.size() >= 2 && strncmp(base.c_str(), "T_", 2) == 0)
    {
        base = base.substr(2);
    }

    std::ifstream file(importDir + texturePath, std::ios::binary);
    if (!file)
    {
        return base;
    }

    uint32_t hash = 2166136261u;
    char buffer[4096];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0)
    {
        const std::streamsize count = file.gcount();
        for (std::streamsize i = 0; i < count; ++i)
        {
            hash = (hash ^ uint8_t(buffer[i])) * 16777619u;
        }
    }

    char suffix[16];
    snprintf(suffix, sizeof(suffix), "_%08x", hash);
    return base + suffix;
}

// Resolve a single aiTextureType_DIFFUSE slot reference (embedded "*N" or external
// path) to a registered Texture asset. Caches via textureMap so repeated GLB slots
// share assets. Returns nullptr when import disabled or the lookup fails.
static Texture* ImportOrFetchMaterialTexture(
    const aiScene* scene,
    const std::string& texturePath,
    const MaterialImportContext& ctx,
    std::unordered_map<std::string, Texture*>& textureMap)
{
    auto cached = textureMap.find(texturePath);
    if (cached != textureMap.end())
    {
        return cached->second;
    }

    if (!ctx.mImportTextures)
    {
        return nullptr;
    }

    std::string assetName;
    if (texturePath.size() > 1 && texturePath[0] == '*')
    {
        assetName = ctx.mShareAssets ? SharedEmbeddedTextureName(scene, texturePath)
                                     : "Texture" + texturePath.substr(1);
    }
    else if (ctx.mShareAssets)
    {
        assetName = SharedExternalTextureName(texturePath, ctx.mImportDir);
    }
    else
    {
        assetName = EditorGetAssetNameFromPath(texturePath);
        if (assetName.size() >= 2 && (strncmp(assetName.c_str(), "T_", 2) == 0))
        {
            assetName = assetName.substr(2);
        }
    }
    assetName = ctx.mUserPrefix + assetName;
    if (ctx.mShareAssets)
    {
        // Shared: scene-independent name so every scene resolves to the same asset.
        assetName = std::string("T_") + assetName;
    }
    else
    {
        assetName = std::string("T_") + ctx.mAssetNameStem + std::string("_") + assetName;
    }

    Texture* textureToAssign = nullptr;

    // Reuse an already-registered texture of this name: always across directories,
    // and in share mode even within the target dir (so the first scene creates it
    // and every later scene reuses it instead of re-importing a duplicate).
    AssetStub* existingStub = AssetManager::Get()->GetAssetStub(assetName);
    if (existingStub && (ctx.mShareAssets || existingStub->mDirectory != ctx.mTargetDir))
    {
        textureToAssign = LoadAsset<Texture>(assetName);
    }

    if (ctx.mIsReimport && textureToAssign == nullptr)
    {
        if (ctx.mReimportTextures)
        {
            if (existingStub)
            {
                AssetManager::Get()->PurgeAsset(assetName.c_str());
                existingStub = nullptr;
            }
        }
        else
        {
            textureToAssign = LoadAsset<Texture>(assetName);
        }
    }

    bool embeddedTexturePath = (texturePath.size() > 1 && texturePath[0] == '*');
    std::string resolvedTexturePath;
    bool tempFileCreated = false;

    if (textureToAssign == nullptr && embeddedTexturePath)
    {
        // GLB embedded texture — extract to a temp file alongside the source.
        int embIndex = std::atoi(texturePath.c_str() + 1);
        if (embIndex >= 0 && (uint32_t)embIndex < scene->mNumTextures)
        {
            aiTexture* embTex = scene->mTextures[embIndex];
            if (embTex->mHeight == 0)
            {
                std::string ext = ".";
                ext += embTex->achFormatHint;
                resolvedTexturePath = ctx.mImportDir + "__octave_emb_" + std::to_string(embIndex) + ext;

                std::ofstream tmpFile(resolvedTexturePath, std::ios::binary);
                if (tmpFile)
                {
                    tmpFile.write(reinterpret_cast<const char*>(embTex->pcData), embTex->mWidth);
                    tmpFile.close();
                    tempFileCreated = true;
                }
            }
        }
    }
    else if (textureToAssign == nullptr)
    {
        resolvedTexturePath = ctx.mImportDir + texturePath;
    }

    if (textureToAssign == nullptr && !resolvedTexturePath.empty())
    {
        // Straight to the final name. Every file's first embedded image extracts to the same
        // temp name, and importing under that name replaced the previous file's texture.
        Asset* importedAsset = ActionManager::Get()->ImportAsset(resolvedTexturePath, assetName);
        OCT_ASSERT(importedAsset == nullptr || importedAsset->GetType() == Texture::GetStaticType());

        if (importedAsset == nullptr || importedAsset->GetType() == Texture::GetStaticType())
        {
            textureToAssign = (Texture*)importedAsset;
        }

        if (importedAsset != nullptr)
        {
            AssetManager::Get()->SaveAsset(assetName);
        }
    }

    if (tempFileCreated)
    {
        std::remove(resolvedTexturePath.c_str());
    }

    if (textureToAssign != nullptr)
    {
        textureMap.insert({ texturePath, textureToAssign });
    }

    return textureToAssign;
}

// Share mode reuses a material by name, which is only right when it looks the same. Two
// files can use one name for different things, and the second must not take the first's look.
static bool SharedMaterialMatches(const aiScene* scene, const aiMaterial* source, MaterialLite* existing, const MaterialImportContext& ctx)
{
    aiString path;
    if (aiMaterial* m = const_cast<aiMaterial*>(source);
        m->GetTexture(aiTextureType::aiTextureType_DIFFUSE, 0, &path) == aiReturn_SUCCESS &&
        path.length > 1)
    {
        const std::string name = path.data[0] == '*' ? SharedEmbeddedTextureName(scene, path.C_Str())
                                                     : SharedExternalTextureName(path.C_Str(), ctx.mImportDir);
        const std::string wanted = std::string("T_") + ctx.mUserPrefix + name;
        Texture* texture = existing->GetTexture(0);
        if (texture == nullptr || texture->GetName() != wanted)
        {
            return false;
        }
    }

    glm::vec4 color;
    if (GetGltfBaseColor(source, color) &&
        glm::length(color - existing->GetColor()) > 0.01f)
    {
        return false;
    }
    return true;
}

// Walks scene->mMaterials and emits one MaterialLite asset per "needed" aiMaterial,
// wiring up to 4 aiTextureType_DIFFUSE slots through ImportOrFetchMaterialTexture.
// Returns a vector sized exactly to scene->mNumMaterials -- entries are nullptr
// for indices NOT in neededIndices (pass an empty set to mean "all"), and also
// nullptr when ctx.mImportMaterials is false. Saves+restores the editor's current
// asset directory around the inner ImportAsset(...) calls so recursive texture
// imports land in mTargetDir.
static std::vector<MaterialLite*> ImportSceneMaterials(
    const aiScene* scene,
    const std::set<uint32_t>& neededIndices,
    const MaterialImportContext& ctx,
    std::unordered_map<std::string, Texture*>& textureMap)
{
    std::vector<MaterialLite*> materialList;

    AssetDir* prevDir = nullptr;
    if (ctx.mTargetDir != nullptr)
    {
        AssetDir* cur = GetEditorState()->GetAssetDirectory();
        if (cur != ctx.mTargetDir)
        {
            prevDir = cur;
            GetEditorState()->SetAssetDirectory(ctx.mTargetDir, false);
        }
    }

    uint32_t numMaterials = scene->mNumMaterials;
    for (uint32_t i = 0; i < numMaterials; ++i)
    {
        bool needed = neededIndices.empty() || neededIndices.find(i) != neededIndices.end();
        if (!needed)
        {
            materialList.push_back(nullptr);
            continue;
        }

        aiMaterial* aMaterial = scene->mMaterials[i];
        std::string materialName = ctx.mUserPrefix + aMaterial->GetName().C_Str();

        if (materialName.size() < 2 || (materialName.substr(0, 2) != "M_"))
        {
            if (ctx.mShareAssets)
            {
                // Shared: scene-independent name so every scene resolves to the same material.
                materialName = std::string("M_") + materialName;
            }
            else
            {
                materialName = std::string("M_") + ctx.mAssetNameStem + std::string("_") + materialName;
            }
        }

        AssetStub* materialStub = nullptr;
        MaterialLite* newMaterial = nullptr;
        bool reusedShared = false;
        if (ctx.mImportMaterials)
        {
            // Reuse an existing material of this name on reimport, or in share mode
            // (where a prior scene already created the shared material).
            if (ctx.mIsReimport || ctx.mShareAssets)
            {
                AssetStub* existingStub = AssetManager::Get()->GetAssetStub(materialName);
                if (ctx.mShareAssets && existingStub && existingStub->mType == MaterialLite::GetStaticType())
                {
                    if (!existingStub->mAsset) AssetManager::Get()->LoadAsset(*existingStub);
                    if (!SharedMaterialMatches(scene, aMaterial, static_cast<MaterialLite*>(existingStub->mAsset), ctx))
                    {
                        materialName = std::string("M_") + ctx.mAssetNameStem + std::string("_") + materialName.substr(2);
                        existingStub = AssetManager::Get()->GetAssetStub(materialName);
                    }
                }
                if (existingStub && existingStub->mType == MaterialLite::GetStaticType())
                {
                    materialStub = existingStub;
                    if (!existingStub->mAsset) AssetManager::Get()->LoadAsset(*existingStub);
                    newMaterial = static_cast<MaterialLite*>(existingStub->mAsset);
                    // In share mode reuse the shared material as-is (don't re-author
                    // or re-import its textures, and don't clobber any edits).
                    reusedShared = ctx.mShareAssets;
                }
            }
            if (materialStub == nullptr)
            {
                materialStub = EditorAddUniqueAsset(materialName.c_str(), ctx.mTargetDir, MaterialLite::GetStaticType(), true);
                newMaterial = static_cast<MaterialLite*>(materialStub->mAsset);
            }
        }

        if (ctx.mImportMaterials && !reusedShared)
        {
            newMaterial->SetShadingModel(ctx.mDefaultShadingModel);
            newMaterial->SetVertexColorMode(ctx.mDefaultVertexColorMode);

            // glTF alphaMode / alphaCutoff / doubleSided -> BlendMode + MaskCutoff + CullMode.
            // For non-glTF formats Assimp may also set $mat.twosided via AI_MATKEY_TWOSIDED.
            aiString alphaMode;
            if (aMaterial->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == aiReturn_SUCCESS)
            {
                const char* mode = alphaMode.C_Str();
                if (strcmp(mode, "MASK") == 0)        newMaterial->SetBlendMode(BlendMode::Masked);
                else if (strcmp(mode, "BLEND") == 0)  newMaterial->SetBlendMode(BlendMode::Translucent);
                else                                   newMaterial->SetBlendMode(BlendMode::Opaque); // "OPAQUE" or unknown
            }

            float alphaCutoff = 0.5f;
            if (aMaterial->Get(AI_MATKEY_GLTF_ALPHACUTOFF, alphaCutoff) == aiReturn_SUCCESS)
            {
                newMaterial->SetMaskCutoff(alphaCutoff);
            }

            int twoSided = 0;
            if (aMaterial->Get(AI_MATKEY_TWOSIDED, twoSided) == aiReturn_SUCCESS && twoSided != 0)
            {
                newMaterial->SetCullMode(CullMode::None);
            }

            glm::vec4 baseColor;
            if (GetGltfBaseColor(aMaterial, baseColor))
            {
                newMaterial->SetColor(baseColor);
                newMaterial->SetOpacity(baseColor.a);
            }
        }

        // Skip texture import/assignment for a reused shared material -- it already
        // has its textures wired up from when the first scene created it.
        if (!reusedShared)
        {
            uint32_t numBaseTextures = aMaterial->GetTextureCount(aiTextureType_DIFFUSE);
            numBaseTextures = glm::clamp(numBaseTextures, 0u, 4u);

            for (uint32_t t = 0; t < numBaseTextures; ++t)
            {
                aiString path;
                aiReturn ret = aMaterial->GetTexture(aiTextureType::aiTextureType_DIFFUSE, t, &path);

                if (ret == aiReturn_SUCCESS)
                {
                    std::string texturePath = path.C_Str();
                    LogDebug("Scene Texture: %s", texturePath.c_str());

                    Texture* textureToAssign = ImportOrFetchMaterialTexture(scene, texturePath, ctx, textureMap);

                    if (newMaterial != nullptr && textureToAssign != nullptr)
                    {
                        newMaterial->SetTexture(t, textureToAssign);
                    }
                }
            }
        }

        if (materialStub != nullptr)
        {
            // Reused shared material is unchanged -- no need to rewrite its .oct.
            if (!reusedShared)
            {
                AssetManager::Get()->SaveAsset(*materialStub);
            }
            materialList.push_back(newMaterial);
        }
        else
        {
            materialList.push_back(nullptr);
        }
    }

    if (prevDir != nullptr)
    {
        GetEditorState()->SetAssetDirectory(prevDir, false);
    }

    return materialList;
}

static std::string DescribeStaleRuntime(const std::string& runtimePath);
static bool PadDolSections(const std::string& path);

void ActionManager::Create()
{
    Destroy();
    sInstance = new ActionManager();
}

void ActionManager::Destroy()
{
    if (sInstance != nullptr)
    {
        delete sInstance;
        sInstance = nullptr;
    }
}

ActionManager* ActionManager::Get()
{
    return sInstance;
}

ActionManager::ActionManager()
{

}

ActionManager::~ActionManager()
{

}

void ActionManager::Update()
{
    if (mBuildPending)
    {
        mBuildPending = false;
        BuildPhase1();
    }
}

void ReplaceAllStrings(std::string& str, const std::string& from, const std::string& to)
{
    if (from.empty())
        return;

    size_t startPos = 0;
    while ((startPos = str.find(from, startPos)) != std::string::npos)
    {
        str.replace(startPos, from.length(), to);
        startPos += to.length();
    }
}

// Sanitize an addon id into a valid C identifier (for the generated per-addon entry-point
// symbol name). Replaces anything not alphanumeric/underscore with underscore.
static std::string SanitizeAddonIdForSymbol(const std::string& id)
{
    std::string out;
    out.reserve(id.size());
    for (char c : id)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_')
        {
            out.push_back(c);
        }
        else
        {
            out.push_back('_');
        }
    }
    return out;
}

// Writes a source file that registers every EngineAndEditor-targeted addon with the
// RuntimePluginManager via POLYPHASE_REGISTER_PLUGIN. The file is compiled into the
// shipped game binary; its static initializers queue each plugin's descriptor before
// RuntimePluginManager::Initialize processes them.
static void GenerateAddonPluginsRegistrar(
    const std::string& outCppPath,
    const std::vector<NativeAddonState>& addons)
{
    std::string content;
    content += "// AUTO-GENERATED by ActionManager.cpp::GenerateAddonPluginsRegistrar.\n";
    content += "// Do not edit; regenerated on every shipped build.\n\n";
    // The shipped game compiles each addon's sources directly, so the per-addon\n
    // PolyphasePlugin_GetDesc_<id> symbol exists. The editor binary does NOT compile\n
    // those sources (it dlopens the addon .so/.dll instead), so the symbol is missing.\n
    // Both targets share Standalone/Generated/, so guard the body with #if !EDITOR to\n
    // keep this file a no-op when picked up by the editor build.\n
    content += "#if !EDITOR\n";
    content += "#include \"Plugins/PolyphasePluginAPI.h\"\n";
    content += "#include \"Plugins/RuntimePluginManager.h\"\n\n";
    for (const NativeAddonState& addon : addons)
    {
        const std::string sym = "PolyphasePlugin_GetDesc_" + SanitizeAddonIdForSymbol(addon.mAddonId);
        content += "extern \"C\" int " + sym + "(PolyphasePluginDesc*);\n";
        content += "POLYPHASE_REGISTER_PLUGIN(" + SanitizeAddonIdForSymbol(addon.mAddonId) + ", " + sym + ")\n\n";
    }
    content += "#endif // !EDITOR\n";
    Stream s(content.c_str(), (uint32_t)content.size());
    s.WriteFile(outCppPath.c_str());
}

// Recursively gather every .cpp / .c file under `dir`.
static void GatherAddonSourceFiles(const std::string& dir, std::vector<std::string>& outFiles)
{
    DirEntry entry;
    SYS_OpenDirectory(dir, entry);
    while (entry.mValid)
    {
        if (strcmp(entry.mFilename, ".") != 0 && strcmp(entry.mFilename, "..") != 0)
        {
            std::string path = dir + entry.mFilename;
            if (entry.mDirectory)
            {
                GatherAddonSourceFiles(path + "/", outFiles);
            }
            else
            {
                std::string fn = entry.mFilename;
                size_t dot = fn.find_last_of('.');
                if (dot != std::string::npos)
                {
                    std::string ext = fn.substr(dot);
                    if (ext == ".cpp" || ext == ".c")
                    {
                        outFiles.push_back(path);
                    }
                }
            }
        }
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);
}

// Inject addon sources / extras into Standalone.vcxproj for the Windows shipped build.
// Uses simple string-based insertion rather than full XML parsing; relies on well-known
// markers in the Standalone.vcxproj template.
static void InjectNativeAddonsIntoVcxproj(
    const std::string& vcxprojPath,
    const std::vector<NativeAddonState>& addons,
    const std::string& generatedRegistrarRelPath /* relative to vcxproj */)
{
    // Idempotent injection: restore the .vcxproj from a .orig backup on every call so we
    // don't accumulate duplicate ClCompile / AdditionalIncludeDirectories / etc. entries
    // on repeated builds. First build creates the backup; subsequent builds restore then
    // re-inject the current addon set. Restore happens BEFORE the empty-addons early-out
    // so switching from a project-with-addons to a project-without-addons doesn't leave
    // stale FFmpeg/avformat references that break the link with missing-DLL errors.
    const std::string backupPath = vcxprojPath + ".orig";
    if (SYS_DoesFileExist(backupPath.c_str(), false))
    {
        Stream restore;
        if (restore.ReadFile(backupPath.c_str(), false))
        {
            Stream writeBack(restore.GetData(), restore.GetSize());
            writeBack.WriteFile(vcxprojPath.c_str());
        }
    }
    else
    {
        SYS_CopyFile(vcxprojPath.c_str(), backupPath.c_str());
    }

    // No addons → vcxproj is now pristine, nothing to inject.
    if (addons.empty()) return;

    Stream inStream;
    if (!inStream.ReadFile(vcxprojPath.c_str(), false))
    {
        LogWarning("InjectNativeAddonsIntoVcxproj: failed to read %s", vcxprojPath.c_str());
        return;
    }
    std::string content(inStream.GetData(), inStream.GetSize());

    // Find the Main.cpp item group entry; inject new <ClCompile> items right before it.
    const std::string kAnchor = "<ClCompile Include=\"Source\\Main.cpp\" />";
    size_t anchorPos = content.find(kAnchor);
    if (anchorPos == std::string::npos)
    {
        LogWarning("InjectNativeAddonsIntoVcxproj: could not find Main.cpp anchor in %s", vcxprojPath.c_str());
        return;
    }

    // Collect all addon cpp files + extras.
    std::vector<std::string> sourceFiles;
    std::vector<std::string> extraIncludeDirs;   // absolute or relative; vcxproj consumes literally
    std::vector<std::string> extraLibDirs;
    std::vector<std::string> extraLibs;
    std::vector<std::string> extraDefines;
    // Per-addon package roots we need as additional include dirs (so `#include "Nodes/Foo.h"`
    // resolves with an addon's own `Source` dir as the root — same as in the editor build).
    std::vector<std::string> addonSourceRoots;

    for (const NativeAddonState& addon : addons)
    {
        std::string sourceDir = addon.mSourcePath + addon.mNativeMetadata.mSourceDir + "/";
        if (!DoesDirExist(sourceDir.c_str())) continue;

        addonSourceRoots.push_back(sourceDir);
        GatherAddonSourceFiles(sourceDir, sourceFiles);

        // This injection is for the Windows shipped (.vcxproj) build, so resolve
        // per-platform extras with platform="Windows". An addon putting FFmpeg
        // libs under nativePerPlatform.Windows lands them in this build; one
        // putting them under .GameCube does not.
        const auto extras = addon.mNativeMetadata.ResolveExtras("Windows");
        for (const std::string& d : extras.mExtraDefines)     extraDefines.push_back(d);
        for (const std::string& inc : extras.mExtraIncludeDirs) extraIncludeDirs.push_back(addon.mSourcePath + inc);
        for (const std::string& ld : extras.mExtraLibDirs)     extraLibDirs.push_back(addon.mSourcePath + ld);
        for (const std::string& lb : extras.mExtraLibs)        extraLibs.push_back(lb);
    }

    // Inject ClCompile entries (generated registrar + every addon .cpp).
    //
    // Addon sources are compiled *into* the game exe only for shipped configs (EDITOR=0).
    // The editor configs (DebugEditor / ReleaseEditor, EDITOR=1) load the addon dynamically
    // as a DLL via NativeAddonManager, so compiling the sources into the editor exe would
    //   (a) double-link the same symbols (DLL + static), and
    //   (b) fail with C2491 on PolyphasePlugin_GetDesc because OCTAVE_PLUGIN_EXPORT isn't
    //       defined for the editor's Standalone.vcxproj.
    // Hence the ExcludedFromBuild guards per editor config.
    {
        const char* kExcludedEditorConfigs[] = {
            "DebugEditor|Win32",
            "DebugEditor|x64",
            "ReleaseEditor|Win32",
            "ReleaseEditor|x64",
        };
        auto makeExcludedItem = [&](const std::string& include) {
            std::string s = "<ClCompile Include=\"" + include + "\">\n";
            for (const char* cfg : kExcludedEditorConfigs)
            {
                s += "      <ExcludedFromBuild Condition=\"'$(Configuration)|$(Platform)'=='";
                s += cfg;
                s += "'\">true</ExcludedFromBuild>\n";
            }
            s += "    </ClCompile>\n    ";
            return s;
        };

        std::string inject;
        inject += makeExcludedItem(generatedRegistrarRelPath);
        for (const std::string& src : sourceFiles)
        {
            std::string path = src;
            // vcxproj prefers backslashes.
            std::replace(path.begin(), path.end(), '/', '\\');
            inject += makeExcludedItem(path);
        }
        content.insert(anchorPos, inject);
        anchorPos += inject.size();
    }

    // Build the prefix strings for include dirs / lib dirs / libs / defines.
    auto buildSemiList = [](const std::vector<std::string>& items, const std::string& separator) {
        std::string s;
        for (const std::string& it : items)
        {
            std::string e = it;
            std::replace(e.begin(), e.end(), '/', '\\');
            s += e + separator;
        }
        return s;
    };

    // addonSourceRoots are added as include dirs too.
    std::vector<std::string> allIncludeDirs = addonSourceRoots;
    for (const std::string& d : extraIncludeDirs) allIncludeDirs.push_back(d);

    const std::string includeDirsPrefix = buildSemiList(allIncludeDirs, ";");
    const std::string libDirsPrefix     = buildSemiList(extraLibDirs, ";");
    const std::string libsPrefix        = [&]() {
        std::string s;
        for (const std::string& lb : extraLibs) s += lb + ";";
        return s;
    }();
    const std::string definesPrefix     = [&]() {
        std::string s;
        for (const std::string& d : extraDefines) s += d + ";";
        return s;
    }();

    // Inject into every <AdditionalIncludeDirectories>, <AdditionalDependencies>,
    // <AdditionalLibraryDirectories>, <PreprocessorDefinitions> occurrence so that Release
    // and ReleaseSteam configs all get them.
    auto prependToElement = [&](const char* openTag, const std::string& prepend) {
        if (prepend.empty()) return;
        const std::string open = std::string("<") + openTag + ">";
        size_t pos = 0;
        while ((pos = content.find(open, pos)) != std::string::npos)
        {
            const size_t insertAt = pos + open.size();
            content.insert(insertAt, prepend);
            pos = insertAt + prepend.size();
        }
    };
    prependToElement("AdditionalIncludeDirectories", includeDirsPrefix);
    prependToElement("AdditionalLibraryDirectories", libDirsPrefix);
    prependToElement("AdditionalDependencies",       libsPrefix);
    prependToElement("PreprocessorDefinitions",      definesPrefix);

    Stream outStream(content.c_str(), (uint32_t)content.size());
    outStream.WriteFile(vcxprojPath.c_str());
    LogDebug("InjectNativeAddonsIntoVcxproj: injected %zu addon(s), %zu source file(s), %zu extra libs into %s",
             addons.size(), sourceFiles.size(), extraLibs.size(), vcxprojPath.c_str());
}

// Produces Windows .ico bytes for the project icon: a real .ico is passed through, anything
// stb_image can read (PNG, JPG, BMP, TGA, ...) is converted, so a project can keep one PNG
// icon for every platform. Converted entries are 16..256 px uncompressed 32-bit BGRA DIBs
// (alpha in the image, all-zero AND mask): the classic layout rc.exe and LoadImage accept.
// Fields are written little-endian byte by byte.
static bool BuildIcoBytes(const std::string& srcPath, std::vector<uint8_t>& out)
{
    out.clear();
    {
        Stream file;
        if (file.ReadFile(srcPath.c_str(), false) && file.GetSize() >= 6)
        {
            const uint8_t* data = (const uint8_t*)file.GetData();
            if (data[0] == 0x00 && data[1] == 0x00 && data[2] == 0x01 && data[3] == 0x00)
            {
                out.assign(data, data + file.GetSize());
                return true;
            }
        }
    }

    int srcW = 0, srcH = 0, srcComps = 0;
    unsigned char* src = stbi_load(srcPath.c_str(), &srcW, &srcH, &srcComps, 4);
    if (src == nullptr)
    {
        return false;
    }

    const int sizes[] = { 16, 24, 32, 48, 64, 128, 256 };
    const int count = int(sizeof(sizes) / sizeof(sizes[0]));

    auto put16 = [&](uint32_t v) { out.push_back(uint8_t(v)); out.push_back(uint8_t(v >> 8)); };
    auto put32 = [&](uint32_t v) { put16(v & 0xFFFF); put16(v >> 16); };

    put16(0);       // reserved
    put16(1);       // type: icon
    put16(count);

    std::vector<std::vector<uint8_t>> rgba(count);
    uint32_t offset = 6 + 16 * count;
    for (int i = 0; i < count; ++i)
    {
        const int s = sizes[i];
        rgba[i].resize(size_t(s) * s * 4);
        stbir_resize_uint8_srgb(src, srcW, srcH, 0, rgba[i].data(), s, s, 0, STBIR_RGBA);

        const uint32_t maskBytes = uint32_t(((s + 31) / 32) * 4 * s);
        const uint32_t bytes = 40 + uint32_t(s) * s * 4 + maskBytes;
        out.push_back(uint8_t(s == 256 ? 0 : s)); // width (0 = 256)
        out.push_back(uint8_t(s == 256 ? 0 : s)); // height
        out.push_back(0);                          // palette colors
        out.push_back(0);                          // reserved
        put16(1);                                  // planes
        put16(32);                                 // bits per pixel
        put32(bytes);
        put32(offset);
        offset += bytes;
    }
    stbi_image_free(src);

    for (int i = 0; i < count; ++i)
    {
        const int s = sizes[i];
        const uint32_t maskBytes = uint32_t(((s + 31) / 32) * 4 * s);

        // BITMAPINFOHEADER; the height counts the XOR image and the AND mask together.
        put32(40);
        put32(s);
        put32(s * 2);
        put16(1);
        put16(32);
        put32(0);   // BI_RGB
        put32(uint32_t(s) * s * 4 + maskBytes);
        put32(0);
        put32(0);
        put32(0);
        put32(0);

        // Rows bottom-up, BGRA.
        for (int y = s - 1; y >= 0; --y)
        {
            const uint8_t* row = rgba[i].data() + size_t(y) * s * 4;
            for (int x = 0; x < s; ++x)
            {
                out.push_back(row[x * 4 + 2]);
                out.push_back(row[x * 4 + 1]);
                out.push_back(row[x * 4 + 0]);
                out.push_back(row[x * 4 + 3]);
            }
        }
        out.insert(out.end(), maskBytes, 0);
    }
    return true;
}

#if PLATFORM_WINDOWS
struct IconResRef { bool isId; ULONG_PTR id; std::string name; WORD lang; };

static BOOL CALLBACK CollectIconResLang(HMODULE, LPCSTR, LPCSTR name, WORD lang, LONG_PTR param)
{
    IconResRef ref;
    ref.isId = IS_INTRESOURCE(name);
    ref.id = ref.isId ? (ULONG_PTR)name : 0;
    if (!ref.isId) ref.name = name;
    ref.lang = lang;
    ((std::vector<IconResRef>*)param)->push_back(ref);
    return TRUE;
}

static BOOL CALLBACK CollectIconResName(HMODULE module, LPCSTR type, LPSTR name, LONG_PTR param)
{
    EnumResourceLanguagesA(module, type, name, CollectIconResLang, param);
    return TRUE;
}

// Replaces the icon of an already-built .exe with the images in `ico` (a whole .ico file).
// Works on the prebuilt Polyphase.exe an installed editor ships as well as on a freshly
// compiled one, needs no rc.exe/VS toolchain, and only writes the packaged copy -- never
// the engine install, which may be read-only. Every existing RT_GROUP_ICON / RT_ICON is
// removed first: UpdateResource only replaces an entry with the same id AND language, so
// a mismatched language would leave the engine icon in place beside the new one.
static bool StampIconIntoExe(const std::vector<uint8_t>& ico, const std::string& exePath, std::string& outError)
{
    auto rd16 = [&](size_t o) { return uint16_t(ico[o] | (ico[o + 1] << 8)); };
    auto rd32 = [&](size_t o) { return uint32_t(rd16(o) | (uint32_t(rd16(o + 2)) << 16)); };

    if (ico.size() < 6 || rd16(2) != 1 || rd16(4) == 0)
    {
        outError = "not a valid .ico";
        return false;
    }
    const uint16_t count = rd16(4);
    if (ico.size() < 6 + size_t(count) * 16)
    {
        outError = "truncated .ico directory";
        return false;
    }

    std::vector<IconResRef> groups, icons;
    HMODULE module = LoadLibraryExA(exePath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (module != nullptr)
    {
        EnumResourceNamesA(module, RT_GROUP_ICON, CollectIconResName, (LONG_PTR)&groups);
        EnumResourceNamesA(module, RT_ICON, CollectIconResName, (LONG_PTR)&icons);
        FreeLibrary(module);
    }

    // Keep the exe's own group id and language so the shell still finds "the" icon.
    ULONG_PTR groupId = 101;
    WORD lang = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
    if (!groups.empty() && groups[0].isId)
    {
        groupId = groups[0].id;
        lang = groups[0].lang;
    }

    HANDLE update = BeginUpdateResourceA(exePath.c_str(), FALSE);
    if (update == nullptr)
    {
        outError = "BeginUpdateResource failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }

    auto refName = [](const IconResRef& r) { return r.isId ? MAKEINTRESOURCEA(r.id) : (LPSTR)r.name.c_str(); };
    for (const IconResRef& r : groups) UpdateResourceA(update, RT_GROUP_ICON, refName(r), r.lang, nullptr, 0);
    for (const IconResRef& r : icons)  UpdateResourceA(update, RT_ICON, refName(r), r.lang, nullptr, 0);

    // GRPICONDIR: the .ico directory with each 4-byte file offset replaced by a 2-byte RT_ICON id.
    std::vector<uint8_t> group;
    auto put16 = [&](uint16_t v) { group.push_back(uint8_t(v)); group.push_back(uint8_t(v >> 8)); };
    put16(0);
    put16(1);
    put16(count);

    bool ok = true;
    for (uint16_t i = 0; i < count && ok; ++i)
    {
        const size_t e = 6 + size_t(i) * 16;
        const uint32_t bytes = rd32(e + 8);
        const uint32_t offset = rd32(e + 12);
        if (size_t(offset) + bytes > ico.size())
        {
            outError = "image " + std::to_string(i) + " lies outside the .ico";
            ok = false;
            break;
        }
        const uint16_t iconId = uint16_t(i + 1);
        ok = UpdateResourceA(update, RT_ICON, MAKEINTRESOURCEA(iconId), lang,
                             (LPVOID)(ico.data() + offset), bytes) != FALSE;

        group.insert(group.end(), ico.begin() + e, ico.begin() + e + 12); // size, colors, planes, bpp, bytes
        put16(iconId);
    }

    if (ok)
    {
        ok = UpdateResourceA(update, RT_GROUP_ICON, MAKEINTRESOURCEA(groupId), lang,
                             group.data(), (DWORD)group.size()) != FALSE;
    }
    if (!ok && outError.empty())
    {
        outError = "UpdateResource failed (error " + std::to_string(GetLastError()) + ")";
    }
    if (!EndUpdateResourceA(update, ok ? FALSE : TRUE) && ok)
    {
        outError = "EndUpdateResource failed (error " + std::to_string(GetLastError()) + ")";
        ok = false;
    }
    return ok;
}
#endif

// After the shipped game's exe has been copied to the Packaged directory, copy each addon's
// `copyBinaries` directories (e.g. FFmpeg DLLs) next to the exe so runtime DLL loading works.
// platform selects which nativePerPlatform.<P>.copyBinaries entries also apply on top of the
// common native.copyBinaries — e.g. an addon may bundle Windows-only FFmpeg DLLs under
// nativePerPlatform.Windows.copyBinaries that should NOT be copied on a GameCube package.
static void CopyAddonBinariesToPackaged(const std::string& packagedDir, Platform platform)
{
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr) return;
    const std::vector<NativeAddonState> engineAddons = nam->GetEngineAddons();
    const std::string platformName = GetPlatformString(platform);
    for (const NativeAddonState& addon : engineAddons)
    {
        const auto extras = addon.mNativeMetadata.ResolveExtras(platformName);
        for (const std::string& binDir : extras.mCopyBinaries)
        {
            std::string src = addon.mSourcePath + binDir;
            if (DoesDirExist(src.c_str()))
            {
                LogDebug("CopyAddonBinariesToPackaged[%s]: %s -> %s", platformName.c_str(), src.c_str(), packagedDir.c_str());
                SYS_CopyDirectory(src.c_str(), packagedDir.c_str());
            }
        }
    }
}

// GNU make splits SOURCES/VPATH/INCLUDES on spaces, so an addon living under a path
// with spaces (e.g. a project folder named "My Game") silently drops out of Makefile
// builds ("cannot find Foo.o" at link time). Such addons get a space-free alias in the
// build directory instead: a directory junction on Windows (no admin rights needed), a
// symlink elsewhere. Relative includes inside the addon (#include "../Lib/x.h") keep
// working through the alias. Returns the root to use, with a trailing slash.
static std::string SpaceFreeAddonRoot(const NativeAddonState& addon, const std::string& buildProjDir)
{
    const std::string& root = addon.mSourcePath;
    if (root.find(' ') == std::string::npos)
    {
        return root;
    }

    const std::string linkDir = buildProjDir + "Intermediate/AddonLinks";
    std::string alias = linkDir + "/" + addon.mAddonId;
    if (alias.find(' ') != std::string::npos)
    {
        LogWarning("[INJ] %s: build directory has spaces too; addon may not compile", addon.mAddonId.c_str());
        return root;
    }

    std::string target = root;
    while (!target.empty() && (target.back() == '/' || target.back() == '\\'))
    {
        target.pop_back();
    }

    std::error_code ec;
    std::filesystem::create_directories(linkDir, ec);

#if PLATFORM_WINDOWS
    std::string aliasWin = alias;
    std::string targetWin = target;
    std::replace(aliasWin.begin(), aliasWin.end(), '/', '\\');
    std::replace(targetWin.begin(), targetWin.end(), '/', '\\');

    // A stale junction (addon moved) is replaced; RemoveDirectory deletes the
    // junction itself, never the target's contents.
    RemoveDirectoryA(aliasWin.c_str());

    // cmd.exe by full path: devkitPro puts a `cmd` shim on PATH.
    char sysRoot[MAX_PATH] = {};
    GetEnvironmentVariableA("SystemRoot", sysRoot, MAX_PATH);
    std::string cmdExe = std::string(sysRoot[0] ? sysRoot : "C:\\Windows") + "\\System32\\cmd.exe";
    std::string cmdLine = "\"" + cmdExe + "\" /c mklink /J \"" + aliasWin + "\" \"" + targetWin + "\"";

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    std::vector<char> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(0);
    if (CreateProcessA(cmdExe.c_str(), buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#else
    std::filesystem::remove(alias, ec);
    std::filesystem::create_directory_symlink(target, alias, ec);
#endif

    if (!DoesDirExist(alias.c_str()))
    {
        LogWarning("[INJ] %s: could not create a space-free alias for %s", addon.mAddonId.c_str(), root.c_str());
        return root;
    }
    LogDebug("[INJ] %s: path has spaces, building through %s", addon.mAddonId.c_str(), alias.c_str());
    return alias + "/";
}

static void InjectNativeAddonSources(const std::string& makefilePath, const std::string& buildProjDir, Platform platform)
{
    LogWarning("[INJ] Start inject");
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        LogWarning("[INJ] NAM is null!");
        return;
    }

    // Discover native addons if not already done
    nam->DiscoverNativeAddons();

    // Get addons with engine target (not editor-only)
    std::vector<NativeAddonState> engineAddons = nam->GetEngineAddons();
    LogWarning("[INJ] Engine addons: %zu", engineAddons.size());

    if (engineAddons.empty())
    {
        LogWarning("[INJ] No addons to inject");

        // Even with no addons, we MUST overwrite Generated/AddonPlugins.cpp.
        // The Standalone Makefile pulls in everything under Generated/ via its
        // SOURCES list, so a stale AddonPlugins.cpp left behind by a previous
        // build (one that DID have addons) will be compiled in and trigger
        // `undefined reference to PolyphasePlugin_GetDesc_<addon>` at link
        // time on every subsequent build of any addon-less project.
        std::string generatedDir = buildProjDir + "Generated/";
        SYS_CreateDirectory(generatedDir.c_str());
        GenerateAddonPluginsRegistrar(generatedDir + "AddonPlugins.cpp", engineAddons);
        return;
    }

    LogWarning("[INJ] Injecting %zu addon(s)", engineAddons.size());

    // Read existing makefile
    Stream stream;
    if (!stream.ReadFile(makefilePath.c_str(), false))
    {
        LogError("Failed to read makefile for native addon injection: %s", makefilePath.c_str());
        return;
    }

    std::string makefileContent(stream.GetData(), stream.GetSize());

    // Build source directories list for Makefile-based builds
    std::string additionalSourceDirs;
    std::vector<std::string> sourceDirs;
    // Basenames of every .cpp/.c file the addons contribute. Injected directly
    // into the Makefile's CPPFILES/CFILES variables so we don't depend on
    // GNU make's $(wildcard ...) expanding against absolute Windows-drive paths
    // — under MSYS make (devkitPro for 3DS/Wii/GameCube), $(wildcard M:/...)
    // returns nothing and the addon objects silently drop out of the build.
    std::vector<std::string> addonCppBasenames;
    std::vector<std::string> addonCBasenames;

    // Convert Windows-drive paths (e.g. "M:/foo") to MSYS form ("/m/foo") so
    // GNU make under MSYS can resolve VPATH entries cleanly. No-op for paths
    // that don't start with a drive letter.
    auto toMsysPath = [](const std::string& in) -> std::string
    {
        if (in.size() >= 3 &&
            ((in[0] >= 'A' && in[0] <= 'Z') || (in[0] >= 'a' && in[0] <= 'z')) &&
            in[1] == ':' &&
            (in[2] == '/' || in[2] == '\\'))
        {
            std::string out = "/";
            out += char(in[0] | 0x20); // lowercase drive letter
            out += in.substr(2);
            std::replace(out.begin(), out.end(), '\\', '/');
            return out;
        }
        std::string out = in;
        std::replace(out.begin(), out.end(), '\\', '/');
        return out;
    };

    // Addon roots as make will see them (space-free; see SpaceFreeAddonRoot).
    std::unordered_map<std::string, std::string> addonRoots;
    for (const NativeAddonState& addon : engineAddons)
    {
        addonRoots[addon.mAddonId] = SpaceFreeAddonRoot(addon, buildProjDir);
    }

    for (const NativeAddonState& addon : engineAddons)
    {
        std::string sourceDir = addonRoots[addon.mAddonId] + addon.mNativeMetadata.mSourceDir + "/";
        LogWarning("[INJ] Addon: %s", addon.mAddonId.c_str());
        LogWarning("[INJ] SrcDir: %s", sourceDir.c_str());

        if (!DoesDirExist(sourceDir.c_str()))
        {
            LogWarning("[INJ] Dir NOT found!");
            continue;
        }
        LogWarning("[INJ] Dir exists");

        // Recursively walk the addon source tree, collecting both directories
        // (for VPATH) and explicit .cpp/.c basenames (for direct CPPFILES injection).
        std::function<void(const std::string&)> gatherSourceDirs;
        gatherSourceDirs = [&](const std::string& dir)
        {
            bool hasSourceFiles = false;
            DirEntry dirEntry;
            SYS_OpenDirectory(dir, dirEntry);

            while (dirEntry.mValid)
            {
                if (strcmp(dirEntry.mFilename, ".") != 0 && strcmp(dirEntry.mFilename, "..") != 0)
                {
                    std::string path = dir + dirEntry.mFilename;

                    if (dirEntry.mDirectory)
                    {
                        gatherSourceDirs(path + "/");
                    }
                    else
                    {
                        std::string filename = dirEntry.mFilename;
                        size_t dotPos = filename.find_last_of('.');
                        if (dotPos != std::string::npos)
                        {
                            std::string ext = filename.substr(dotPos);
                            if (ext == ".cpp")
                            {
                                hasSourceFiles = true;
                                addonCppBasenames.push_back(filename);
                                LogDebug("  Found source: %s", path.c_str());
                            }
                            else if (ext == ".c")
                            {
                                hasSourceFiles = true;
                                addonCBasenames.push_back(filename);
                                LogDebug("  Found source: %s", path.c_str());
                            }
                        }
                    }
                }

                SYS_IterateDirectory(dirEntry);
            }
            SYS_CloseDirectory(dirEntry);

            if (hasSourceFiles)
            {
                sourceDirs.push_back(dir);
            }
        };

        gatherSourceDirs(sourceDir);
        LogDebug("Injected native addon: %s", addon.mAddonId.c_str());
    }

    // Build the SOURCES (VPATH) extension. Convert each dir to MSYS form so
    // make under devkitPro (3DS/Wii/GameCube cross-compiles on Windows host)
    // sees a path it can stat. Under non-MSYS make (Linux host) the conversion
    // is a no-op since paths don't have drive letters.
    LogWarning("[INJ] Total dirs: %zu", sourceDirs.size());
    for (const std::string& dir : sourceDirs)
    {
        LogWarning("[INJ] +Dir: %s", dir.c_str());

        std::string normalizedDir = toMsysPath(dir);
        additionalSourceDirs += " \\\n\t\t\t\t" + normalizedDir;
    }

    // Inject into makefile
    // Look for common patterns in makefiles to inject our additions
    // This is a simple approach - we append to INCLUDES and SOURCES variables

    if (!sourceDirs.empty())
    {
        // Build include directories string (just directories, no -I flags - Makefile adds those)
        std::string additionalIncludeDirs;
        for (const std::string& dir : sourceDirs)
        {
            additionalIncludeDirs += " " + toMsysPath(dir);
        }

        // Try to find INCLUDES := (the actual variable, not comments)
        size_t includesPos = makefileContent.find("INCLUDES\t:=");
        if (includesPos == std::string::npos)
        {
            includesPos = makefileContent.find("INCLUDES :=");
        }
        if (includesPos == std::string::npos)
        {
            includesPos = makefileContent.find("INCLUDES:=");
        }

        if (includesPos != std::string::npos)
        {
            // Find the end of this line and append our includes
            size_t lineEnd = makefileContent.find('\n', includesPos);
            if (lineEnd != std::string::npos)
            {
                makefileContent.insert(lineEnd, additionalIncludeDirs);
            }
        }
        else
        {
            // Try CXXFLAGS as fallback (needs -I flags)
            size_t cxxflagsPos = makefileContent.find("CXXFLAGS");
            if (cxxflagsPos != std::string::npos)
            {
                std::string includesWithFlags;
                for (const std::string& dir : sourceDirs)
                {
                    includesWithFlags += " -I" + toMsysPath(dir);
                }
                size_t lineEnd = makefileContent.find('\n', cxxflagsPos);
                if (lineEnd != std::string::npos)
                {
                    makefileContent.insert(lineEnd, includesWithFlags);
                }
            }
        }
    }

    if (!additionalSourceDirs.empty())
    {
        // Try to find SOURCES := (the actual variable, not comments)
        size_t sourcesPos = makefileContent.find("SOURCES\t\t:=");
        if (sourcesPos == std::string::npos)
        {
            sourcesPos = makefileContent.find("SOURCES :=");
        }
        if (sourcesPos == std::string::npos)
        {
            sourcesPos = makefileContent.find("SOURCES:=");
        }

        if (sourcesPos != std::string::npos)
        {
            // Find the end of the SOURCES definition (may span multiple lines with backslash)
            size_t pos = sourcesPos;
            size_t lineEnd = pos;
            while (pos < makefileContent.size())
            {
                lineEnd = makefileContent.find('\n', pos);
                if (lineEnd == std::string::npos)
                {
                    lineEnd = makefileContent.size();
                    break;
                }
                // Check if line continues (ends with backslash)
                if (lineEnd > 0 && makefileContent[lineEnd - 1] == '\\')
                {
                    pos = lineEnd + 1;
                }
                else
                {
                    break;
                }
            }
            // Insert after the SOURCES definition
            makefileContent.insert(lineEnd, additionalSourceDirs);
        }
        else
        {
            // Add a new ADDON_SOURCES line at the beginning
            makefileContent = "ADDON_SOURCES :=" + additionalSourceDirs + "\n" + makefileContent;
        }
    }

    // --- Explicit CPPFILES / CFILES injection ---
    // The devkitPro Makefiles compute CPPFILES via $(wildcard $(dir)/*.cpp) over
    // each SOURCES entry. Under MSYS make on a Windows host, $(wildcard) often
    // fails to expand against absolute drive-letter paths even after they're
    // converted to /m/... form, so addon objects silently drop out of the build.
    //
    // Belt-and-braces fix: enumerate the .cpp/.c basenames here at injection
    // time and append them to CPPFILES/CFILES via a `+=` line placed AFTER the
    // existing wildcard-driven assignment. VPATH (driven by SOURCES) still
    // resolves where each basename lives. Engine source files are unaffected
    // because they live at relative paths that wildcard handles fine.
    if (!addonCppBasenames.empty() || !addonCBasenames.empty())
    {
        auto findCppFilesAssignment = [&](const char* anchor) -> size_t {
            size_t pos = makefileContent.find(anchor);
            if (pos == std::string::npos) return std::string::npos;
            // Walk to end of multi-line assignment (continues on lines ending with `\`).
            size_t lineEnd = pos;
            while (lineEnd < makefileContent.size())
            {
                size_t nl = makefileContent.find('\n', lineEnd);
                if (nl == std::string::npos) return makefileContent.size();
                if (nl > 0 && makefileContent[nl - 1] == '\\')
                    lineEnd = nl + 1;
                else
                    return nl;
            }
            return lineEnd;
        };

        if (!addonCppBasenames.empty())
        {
            size_t cppEnd = findCppFilesAssignment("CPPFILES\t:=");
            if (cppEnd == std::string::npos) cppEnd = findCppFilesAssignment("CPPFILES :=");
            if (cppEnd == std::string::npos) cppEnd = findCppFilesAssignment("CPPFILES:=");

            if (cppEnd != std::string::npos)
            {
                // Append `+=` for the explicit basenames AND a `:= $(sort)` line
                // to dedupe. The wildcard expansion above SOURCES may have
                // already picked up these basenames; without dedupe each addon
                // .cpp gets compiled twice and the linker chokes on duplicate
                // symbols ("multiple definition of X" with same .o on both
                // sides). $(sort) also alphabetizes, but build order doesn't
                // matter and dedupe is the goal.
                std::string cppAdd = "\nCPPFILES +=";
                for (const std::string& f : addonCppBasenames) cppAdd += " " + f;
                cppAdd += "\nCPPFILES := $(sort $(CPPFILES))";
                makefileContent.insert(cppEnd, cppAdd);
            }
        }

        if (!addonCBasenames.empty())
        {
            size_t cEnd = findCppFilesAssignment("CFILES\t\t:=");
            if (cEnd == std::string::npos) cEnd = findCppFilesAssignment("CFILES :=");
            if (cEnd == std::string::npos) cEnd = findCppFilesAssignment("CFILES:=");

            if (cEnd != std::string::npos)
            {
                // Same dedupe pattern as CPPFILES above.
                std::string cAdd = "\nCFILES +=";
                for (const std::string& f : addonCBasenames) cAdd += " " + f;
                cAdd += "\nCFILES := $(sort $(CFILES))";
                makefileContent.insert(cEnd, cAdd);
            }
        }
    }

    // --- Extras from each addon's package.json ---
    // Append extraDefines as -DFOO=1 flags to CFLAGS; extraIncludeDirs as additional paths
    // on INCLUDES (or raw -I if INCLUDES not found); extraLibDirs and extraLibs as -L/-l flags
    // on LIBS. Resolved per target platform so an addon's nativePerPlatform.GameCube
    // (or .Wii / .3DS / .Linux / .Android) overrides land in the right Makefile and
    // PC-only deps under nativePerPlatform.Windows don't bleed into a console build.
    const std::string platformName = GetPlatformString(platform);
    std::vector<std::string> allExtraDefines;
    std::vector<std::string> allExtraIncludeDirs;
    std::vector<std::string> allExtraLibDirs;
    std::vector<std::string> allExtraLibs;
    for (const NativeAddonState& addon : engineAddons)
    {
        const auto extras = addon.mNativeMetadata.ResolveExtras(platformName);
        const std::string& root = addonRoots[addon.mAddonId];
        for (const std::string& d : extras.mExtraDefines)     allExtraDefines.push_back(d);
        for (const std::string& inc : extras.mExtraIncludeDirs) allExtraIncludeDirs.push_back(root + inc);
        for (const std::string& ld : extras.mExtraLibDirs)     allExtraLibDirs.push_back(root + ld);
        for (const std::string& lb : extras.mExtraLibs)        allExtraLibs.push_back(lb);
    }

    auto appendAfterLine = [&](const char* anchor, const std::string& append) {
        if (append.empty()) return;
        size_t pos = makefileContent.find(anchor);
        if (pos == std::string::npos) return;
        size_t lineEnd = makefileContent.find('\n', pos);
        if (lineEnd == std::string::npos) lineEnd = makefileContent.size();
        makefileContent.insert(lineEnd, append);
    };

    if (!allExtraDefines.empty())
    {
        std::string defs;
        for (const std::string& d : allExtraDefines) defs += " -D" + d;
        // CFLAGS line is typically: CFLAGS = ... -DPLATFORM_LINUX=1 -DAPI_VULKAN=1 $(INCLUDE)
        size_t before = makefileContent.size();
        appendAfterLine("CFLAGS\t=", defs);
        // Fallback — some Makefiles may use different spacing.
        if (makefileContent.size() == before) appendAfterLine("CFLAGS =", defs);
    }

    if (!allExtraIncludeDirs.empty())
    {
        std::string incs;
        for (const std::string& i : allExtraIncludeDirs)
        {
            incs += " " + toMsysPath(i);
        }
        appendAfterLine("INCLUDES\t:=", incs);
        if (makefileContent.find(incs) == std::string::npos) appendAfterLine("INCLUDES :=", incs);
    }

    if (!allExtraLibDirs.empty() || !allExtraLibs.empty())
    {
        std::string libs;
        for (const std::string& ld : allExtraLibDirs)
        {
            libs += " -L" + toMsysPath(ld);
        }
        for (const std::string& lb : allExtraLibs)
        {
            // Strip .lib / lib prefix to get the bare name for -l.
            std::string n = lb;
            if (n.size() > 4 && n.substr(n.size() - 4) == ".lib") n = n.substr(0, n.size() - 4);
            if (n.size() > 3 && n.substr(0, 3) == "lib") n = n.substr(3);
            libs += " -l" + n;
        }
        appendAfterLine("LIBS\t:=", libs);
        if (makefileContent.find(libs) == std::string::npos) appendAfterLine("LIBS :=", libs);
    }

    // --- Generated plugin registrar ---
    // Write `Generated/AddonPlugins.cpp` so its static POLYPHASE_REGISTER_PLUGIN calls are
    // compiled into the shipped game binary. The Generated/ dir is already in SOURCES.
    {
        std::string generatedDir = buildProjDir + "Generated/";
        SYS_CreateDirectory(generatedDir.c_str());
        GenerateAddonPluginsRegistrar(generatedDir + "AddonPlugins.cpp", engineAddons);
    }

    // Write modified makefile back
    Stream outStream(makefileContent.c_str(), (uint32_t)makefileContent.size());
    outStream.WriteFile(makefilePath.c_str());

    LogDebug("Native addon sources injected into makefile.");
}

// ── Android (CMake) addon-source injection ───────────────────────────────────
//
// Sibling of InjectNativeAddonSources (Makefile) and InjectNativeAddonsIntoVcxproj
// (Windows MSBuild). Writes a CMake snippet that the Android build's
// CMakeLists.txt include()s — Android's CMake doesn't have an `INCLUDES :=`
// anchor we can splice into, so we emit a fresh, well-known file and consume
// it from the consumer side.
//
// File written: <buildProjDir>/Generated/AddonInject.cmake
//
//   set(POLYPHASE_ADDON_SOURCE_DIRS  "<abs>/Source" "<abs>/Source/Nodes" ...)
//   set(POLYPHASE_ADDON_INCLUDE_DIRS "<abs>/Source" "<abs>/Source/lib/inc" ...)
//   set(POLYPHASE_ADDON_DEFINES      POLYPHASE_FOO=1 POLYPHASE_BAR=2)
//   set(POLYPHASE_ADDON_LIB_DIRS     "<abs>/lib/android-arm64")
//   set(POLYPHASE_ADDON_LIBS         foo bar)
//   set(POLYPHASE_ADDON_REGISTRAR    "<abs>/Generated/AddonPlugins.cpp")
//
// Empty lists when the project has no engine addons — the consumer can
// include() unconditionally, which keeps the CMakeLists simple.
//
// Why we ALWAYS overwrite AddonPlugins.cpp alongside (mirrors line 506-515 of
// InjectNativeAddonSources): a stale AddonPlugins.cpp left behind by a
// previous build (one that DID have addons) compiles its
// POLYPHASE_REGISTER_PLUGIN(...) calls into the current binary, then the link
// fails with `undefined reference to PolyphasePlugin_GetDesc_<addon>` because
// the addon's source dir is no longer in POLYPHASE_ADDON_SOURCE_DIRS.
static void InjectNativeAddonsIntoCmake(const std::string& cmakeIncludePath,
                                        const std::string& buildProjDir,
                                        const std::string& platformName)
{
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        return;
    }

    nam->DiscoverNativeAddons();
    std::vector<NativeAddonState> engineAddons = nam->GetEngineAddons();

    // Always regenerate AddonPlugins.cpp so its POLYPHASE_REGISTER_PLUGIN set
    // matches POLYPHASE_ADDON_SOURCE_DIRS in this same file. Two writers
    // (this helper + InjectNativeAddonSources) emit it on different platforms;
    // both produce identical output for a given addon set, so cross-platform
    // builds don't fight.
    const std::string generatedDir = buildProjDir + "Generated/";
    SYS_CreateDirectory(generatedDir.c_str());
    const std::string registrarPath = generatedDir + "AddonPlugins.cpp";
    GenerateAddonPluginsRegistrar(registrarPath, engineAddons);

    // CMake-friendly absolute path. Always forward-slash; no MSYS conversion
    // because Android Studio's CMake speaks native Windows paths.
    auto normSlash = [](std::string s) -> std::string {
        for (char& c : s) { if (c == '\\') c = '/'; }
        while (!s.empty() && s.back() == '/') { s.pop_back(); }
        return s;
    };

    std::string sourceDirsList;
    std::string includeDirsList;
    std::string definesList;
    std::string libDirsList;
    std::string libsList;

    for (const NativeAddonState& addon : engineAddons)
    {
        const std::string srcRoot = addon.mSourcePath + addon.mNativeMetadata.mSourceDir + "/";
        std::vector<std::string> files;
        GatherAddonSourceFiles(srcRoot, files);

        // Dedupe via std::set so an addon with many .cpp under one dir only
        // gets that dir listed once.
        std::set<std::string> dirs;
        for (const std::string& f : files)
        {
            const auto slash = f.find_last_of('/');
            if (slash != std::string::npos)
            {
                dirs.insert(normSlash(f.substr(0, slash)));
            }
        }

        if (!dirs.empty())
        {
            sourceDirsList += "\n    # addon: " + addon.mAddonId
                            + " (" + std::to_string(files.size()) + " files in "
                            + std::to_string(dirs.size()) + " dirs)";
        }
        for (const std::string& d : dirs)
        {
            sourceDirsList += "\n    \"" + d + "\"";
        }

        // Same convention as vcxproj / Makefile injection — addon's
        // Source/ root is on the include path so its internal
        // `#include "Subdir/Header.h"` style resolves.
        includeDirsList += "\n    \"" + normSlash(srcRoot) + "\"";

        const auto extras = addon.mNativeMetadata.ResolveExtras(platformName);
        for (const std::string& d : extras.mExtraDefines)
            definesList += "\n    " + d;
        for (const std::string& inc : extras.mExtraIncludeDirs)
            includeDirsList += "\n    \"" + normSlash(addon.mSourcePath + inc) + "\"";
        for (const std::string& ld : extras.mExtraLibDirs)
            libDirsList += "\n    \"" + normSlash(addon.mSourcePath + ld) + "\"";
        for (const std::string& lb : extras.mExtraLibs)
            libsList += "\n    " + lb;
    }

    std::string cmake;
    cmake += "# AUTO-GENERATED by ActionManager::InjectNativeAddonsIntoCmake.\n";
    cmake += "# include()'d from Standalone/Android/app/src/main/cpp/CMakeLists.txt\n";
    cmake += "# (and per-project Android/ subdirs that mirror it). Always present;\n";
    cmake += "# lists are empty when the project has no engine addons, so the\n";
    cmake += "# consumer can include() unconditionally.\n\n";
    cmake += "set(POLYPHASE_ADDON_SOURCE_DIRS"  + sourceDirsList  + "\n)\n\n";
    cmake += "set(POLYPHASE_ADDON_INCLUDE_DIRS" + includeDirsList + "\n)\n\n";
    cmake += "set(POLYPHASE_ADDON_DEFINES"      + definesList     + "\n)\n\n";
    cmake += "set(POLYPHASE_ADDON_LIB_DIRS"     + libDirsList     + "\n)\n\n";
    cmake += "set(POLYPHASE_ADDON_LIBS"         + libsList        + "\n)\n\n";
    cmake += "set(POLYPHASE_ADDON_REGISTRAR \"" + normSlash(registrarPath) + "\")\n";

    Stream s(cmake.c_str(), (uint32_t)cmake.size());
    s.WriteFile(cmakeIncludePath.c_str());

    LogDebug("InjectNativeAddonsIntoCmake: %zu engine addon(s), wrote %s",
             engineAddons.size(), cmakeIncludePath.c_str());
}

void ReplaceStringInFile(const std::string& file, const std::string& srcString, const std::string& dstString)
{
    Stream fileStream;
    fileStream.ReadFile(file.c_str(), false);
    std::string fileString = std::string(fileStream.GetData(), fileStream.GetSize());
    ReplaceAllStrings(fileString, srcString, dstString);

    Stream outStream(fileString.c_str(), (uint32_t)fileString.size());
    outStream.WriteFile(file.c_str());
}

namespace
{
    struct ExeIntegrity
    {
        bool exists = false;
        uint64_t size = 0;
        int64_t mtime = 0;
        bool validPE = false;  // starts with "MZ" — only meaningful for Windows .exe
    };

    ExeIntegrity CheckExeIntegrity(const std::string& path)
    {
        ExeIntegrity info;
#if PLATFORM_WINDOWS
        struct _stat64 st;
        if (_stat64(path.c_str(), &st) != 0) return info;
#else
        struct stat st;
        if (stat(path.c_str(), &st) != 0) return info;
#endif
        info.exists = true;
        info.size = (uint64_t)st.st_size;
        info.mtime = (int64_t)st.st_mtime;

        FILE* f = fopen(path.c_str(), "rb");
        if (f != nullptr)
        {
            unsigned char sig[2] = { 0, 0 };
            if (fread(sig, 1, 2, f) == 2 && sig[0] == 'M' && sig[1] == 'Z')
                info.validPE = true;
            fclose(f);
        }
        return info;
    }
}

// ---------------------------------------------------------------------------
// Build-target registry dispatch helpers
// ---------------------------------------------------------------------------
//
// These bridge the registry-driven build flow (BuildData(targetId)) and the
// legacy switch-on-Platform pipeline. Built-in targets carry no callbacks —
// they round-trip through the existing platform path. Addon-provided targets
// supply GetCompileCommand / GetCompiledBinaryPath / CookAsset etc., and the
// dispatcher routes through those when they're non-null.
//
// The actual per-asset cook override is applied inside Phase 1's saveDir
// loop; this section just resolves the active target and routes
// targetId-driven calls to BuildData(Platform, bool).

namespace
{
    // Resolve a registered target by id. Falls back to the built-in matching
    // a Platform enum value if targetId is empty. Returns nullptr if neither
    // resolves — caller should error out.
    const RegisteredBuildTarget* ResolveBuildTarget(const std::string& targetId, Platform platform)
    {
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr == nullptr) return nullptr;

        const BuildTargetRegistry& reg = hookMgr->GetBuildTargets();

        if (!targetId.empty())
        {
            const RegisteredBuildTarget* t = reg.Find(targetId.c_str());
            if (t != nullptr) return t;
        }
        return reg.FindBuiltInByPlatform(platform);
    }
}

namespace
{
    // Profile-option access for addon build-target callbacks. The C-ABI
    // descriptor callbacks take captureless function pointers, so reads are
    // routed through this file-scope pointer, set to the in-flight build's
    // option map immediately before each callback fires. Mirrors the options
    // trampoline PackagingWindow uses for the DrawProfileOptions panel.
    const std::unordered_map<std::string, std::string>* sBuildCtxOptions = nullptr;

    int32_t BuildCtx_GetProfileSetting(const char* key, char* outVal, size_t cap)
    {
        if (outVal == nullptr || cap == 0) return 0;
        outVal[0] = '\0';
        if (sBuildCtxOptions == nullptr || key == nullptr) return 0;
        const auto it = sBuildCtxOptions->find(key);
        if (it == sBuildCtxOptions->end()) return 0;
        std::snprintf(outVal, cap, "%s", it->second.c_str());
        return 1;
    }

    // Same trampoline trick for the build-output log. Set immediately before a
    // callback fires so a packager's progress lands in the PackagingWindow log
    // rather than only in the engine log.
    ActionManager* sBuildCtxOwner = nullptr;

    void BuildCtx_WriteOutputLine(const char* line)
    {
        if (sBuildCtxOwner == nullptr || line == nullptr) return;
        sBuildCtxOwner->AppendBuildOutput(std::string(line) + "\n");
    }

    void BuildCtx_Log(int32_t severity, const char* msg)
    {
        if (msg == nullptr) return;
        switch (severity)
        {
        case POLYPHASE_BT_LOG_ERROR:   LogError("%s", msg);   break;
        case POLYPHASE_BT_LOG_WARNING: LogWarning("%s", msg); break;
        default:                       LogDebug("%s", msg);   break;
        }
    }

    // True only for the one built-in target that "owns" a platform outright
    // (polyphase.linux for Linux, polyphase.windows for Windows, ...). Extra
    // built-ins that share a basePlatform — the RPM and AppImage packagers —
    // are not canonical, and neither is any addon target.
    bool IsCanonicalTargetForPlatform(const RegisteredBuildTarget* target)
    {
        return target != nullptr &&
               target->mIsBuiltIn &&
               strcmp(target->mDesc.targetId,
                      BuiltInBuildTargets::IdForPlatform(target->mDesc.basePlatform)) == 0;
    }

    const RegisteredBuildTarget* FindBuildTarget(const std::string& targetId)
    {
        if (targetId.empty() || EditorUIHookManager::Get() == nullptr)
            return nullptr;
        return EditorUIHookManager::Get()->GetBuildTargets().Find(targetId.c_str());
    }

    // The canonical built-in packages into Packaged/<PlatformName>/; everything
    // else packages into Packaged/<targetId>/ so targets sharing a basePlatform
    // can't overwrite each other's output.
    std::string ResolvePackageSubdir(const std::string& targetId, Platform platform)
    {
        const RegisteredBuildTarget* target = FindBuildTarget(targetId);

        if (target != nullptr && !IsCanonicalTargetForPlatform(target))
        {
            return targetId;
        }

        return GetPlatformString(platform);
    }

    // Manifest identity for the build cache. Empty for the canonical built-in so
    // existing manifest filenames stay byte-identical; otherwise the targetId
    // plus a hash of the target's profile options. Without this, every target
    // sharing a basePlatform (Linux backs RPM, AppImage, PSP, Dreamcast, PS2)
    // reads and writes one BuildManifest_Linux_External.json, so switching
    // targets falsely reports "up to date" and PostPackage never runs. Hashing
    // the options is what makes a changed RPM version force a rebuild.
    std::string ResolveBuildVariantKey(const std::string& targetId,
                                       const std::unordered_map<std::string, std::string>& options)
    {
        const RegisteredBuildTarget* target = FindBuildTarget(targetId);

        const bool canonical = (target == nullptr || IsCanonicalTargetForPlatform(target));

        // A canonical target with no options keeps its historical manifest
        // name. With options set (3DS title/icon, Android app id) the hash
        // below has to participate, otherwise editing them reports "up to
        // date" and the new metadata never reaches the binary.
        if (canonical && options.empty())
        {
            return "";
        }

        std::string key = canonical ? std::string("opts") : targetId;
        for (char& c : key)
        {
            if (c == '.' || c == '/' || c == '\\' || c == ':') c = '-';
        }

        if (!options.empty())
        {
            std::vector<std::string> pairs;
            pairs.reserve(options.size());
            for (const auto& kv : options)
            {
                pairs.push_back(kv.first + "=" + kv.second);
            }
            std::sort(pairs.begin(), pairs.end());

            // FNV-1a. Only needs to detect change, not resist collisions.
            uint64_t hash = 1469598103934665603ull;
            for (const std::string& pair : pairs)
            {
                for (unsigned char c : pair)
                {
                    hash ^= c;
                    hash *= 1099511628211ull;
                }
            }

            char hashBuf[24];
            std::snprintf(hashBuf, sizeof(hashBuf), "%016llx", (unsigned long long)hash);
            key += "_";
            key += hashBuf;
        }

        return key;
    }
}

void ActionManager::BuildData(const std::string& targetId, bool embedded)
{
    if (IsBuildRunning())
    {
        LogError("A build is already in progress.");
        return;
    }

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr == nullptr)
    {
        LogError("BuildData: EditorUIHookManager not available.");
        return;
    }

    const RegisteredBuildTarget* target = hookMgr->GetBuildTargets().Find(targetId.c_str());
    if (target == nullptr)
    {
        LogError("BuildData: unknown build target id '%s' (addon may be uninstalled).", targetId.c_str());
        return;
    }

    // Remember the targetId for the duration of the build so Phase 1's cook
    // loop can apply addon-provided per-asset cook overrides.
    mBuildState.mTargetId = target->mTargetId;

    // Both built-ins and addon targets go through the same legacy pipeline,
    // which is driven by Platform. Addon targets supply basePlatform as the
    // cook-compatibility fallback (e.g. Dreamcast → Linux). The pipeline
    // detects mTargetId during cook + finalize and routes asset cooks /
    // compile / output paths through the descriptor callbacks where
    // applicable.
    BuildData(static_cast<Platform>(target->mDesc.basePlatform), embedded);
}

// Verifies the build can actually create + write files under `dir`. Catches
// permission-denied output locations (e.g. a project under OneDrive-managed
// %USERPROFILE%\Documents, where Controlled Folder Access blocks the editor
// from writing) BEFORE the cook runs — otherwise the pipeline silently produces
// a truncated package with empty embedded assets, which then boots to a black
// screen on consoles (embedded mode, no filesystem fallback). Returns true on
// success; on failure fills outError with an actionable message.
static bool VerifyBuildDirWritable(const std::string& dir, std::string& outError)
{
    if (!DoesDirExist(dir.c_str()))
    {
        CreateDir(dir.c_str());
    }
    if (!DoesDirExist(dir.c_str()))
    {
        outError = "Cannot create directory: " + dir;
        return false;
    }

    std::string probePath = dir;
    if (!probePath.empty() && probePath.back() != '/' && probePath.back() != '\\')
    {
        probePath += "/";
    }
    probePath += ".polyphase_write_test";

    FILE* probe = fopen(probePath.c_str(), "wb");
    if (probe == nullptr)
    {
        outError = "Cannot write to: " + dir + " (" + strerror(errno) + ")";
        return false;
    }
    const char kByte = 'P';
    size_t written = fwrite(&kByte, 1, 1, probe);
    fclose(probe);

    if (written != 1)
    {
        SYS_RemoveFile(probePath.c_str());
        outError = "Write failed in: " + dir;
        return false;
    }

    SYS_RemoveFile(probePath.c_str());
    return true;
}

// Directory the toolchain drops the compiled binary in (trailing slash).
static std::string ResolveCompiledBinaryDir(Platform platform, const std::string& buildProjDir, bool useSteam)
{
    if (platform == Platform::Android)
    {
        return buildProjDir + "Android/app/build/outputs/apk/release/";
    }

    std::string dir = buildProjDir + "/Build/";
    switch (platform)
    {
    case Platform::Windows: dir += (useSteam ? "Windows/x64/ReleaseSteam/" : "Windows/x64/Release/"); break;
    case Platform::Linux: dir += "Linux/"; break;
    case Platform::Mac: dir += "Mac/"; break;
    case Platform::GameCube: dir += "GCN/"; break;
    case Platform::Wii: dir += "Wii/"; break;
    case Platform::N3DS: dir += "3DS/"; break;
    default: OCT_ASSERT(0); break;
    }
    return dir;
}

void ActionManager::BuildData(Platform platform, bool embedded)
{
    if (IsBuildRunning())
    {
        LogError("A build is already in progress.");
        return;
    }

    // Canonical built-in targets that ship real callbacks (macOS: PostPackage
    // wraps the .app) must be reachable by Platform alone — headless
    // `-build Mac`, the Play menu and BuildAndRunWithProfile(Platform) all
    // arrive here with an empty target id. Metadata-only built-ins are
    // unaffected: their callbacks are null and their canonical id maps to the
    // same Packaged/<Platform>/ directory.
    if (mBuildState.mTargetId.empty() && EditorUIHookManager::Get() != nullptr)
    {
        const char* canonicalId = BuiltInBuildTargets::IdForPlatform((int)platform);
        if (canonicalId != nullptr && canonicalId[0] != '\0' &&
            EditorUIHookManager::Get()->GetBuildTargets().Find(canonicalId) != nullptr)
        {
            mBuildState.mTargetId = canonicalId;
        }
    }

    // Check build cache (unless force rebuild is set)
    BuildCache* cache = BuildCache::Get();
    if (cache != nullptr && !mBuildState.mForceRebuild)
    {
        BuildCacheResult cacheResult = cache->CheckRebuildNeeded(
            platform, embedded, mBuildState.mStaticContent, mBuildState.mContentPak,
            ResolveBuildVariantKey(mBuildState.mTargetId, mBuildState.mTargetOptions),
            GetEngineState()->mProjectDirectory + "Packaged/" +
                ResolvePackageSubdir(mBuildState.mTargetId, platform) + "/");

        // The manifest tracks the project's files, not the engine runtime that gets
        // copied in as the game's executable. A runtime rebuilt since the last
        // package has to count as a change, or the package keeps the old engine
        // for as long as the project itself is untouched.
        bool runtimeNewer = false;
        std::string cachedRuntimePath;
        if (cacheResult == BuildCacheResult::UpToDate && GetEngineState()->mStandalone &&
            (platform == Platform::Windows || platform == Platform::Linux || platform == Platform::Mac))
        {
            const std::string runtimeDir = SYS_GetPolyphasePath() + "Standalone/Build/";
            std::string runtimePath;
            std::string packagedExt;
            if (platform == Platform::Windows)
            {
                runtimePath = runtimeDir + "Windows/x64/" + (GetEngineConfig()->mPackageForSteam ? "ReleaseSteam/" : "Release/") + "Polyphase.exe";
                packagedExt = ".exe";
            }
            else if (platform == Platform::Linux)
            {
                runtimePath = runtimeDir + "Linux/Polyphase.elf";
                packagedExt = ".elf";
            }
            else
            {
                runtimePath = runtimeDir + "Mac/Polyphase.macho";
                packagedExt = ".macho";
            }

            const std::string packagedExe = GetEngineState()->mProjectDirectory + "Packaged/" +
                ResolvePackageSubdir(mBuildState.mTargetId, platform) + "/" + GetEngineState()->mProjectName + packagedExt;

            std::error_code runtimeEc;
            std::error_code packagedEc;
            const auto runtimeTime = std::filesystem::last_write_time(std::filesystem::path(runtimePath), runtimeEc);
            const auto packagedTime = std::filesystem::last_write_time(std::filesystem::path(packagedExe), packagedEc);
            runtimeNewer = !runtimeEc && (packagedEc || runtimeTime > packagedTime);
            cachedRuntimePath = runtimePath;
        }

        if (cacheResult == BuildCacheResult::UpToDate && !runtimeNewer)
        {
            LogDebug("Build cache: up to date, skipping rebuild.");

            const EngineState* engineState = GetEngineState();
            std::string projectDir = engineState->mProjectDirectory;
            std::string projectName = engineState->mProjectName;
            std::string packagedDir = projectDir + "Packaged/" +
                                      ResolvePackageSubdir(mBuildState.mTargetId, platform) + "/";

            // Get platform extension
            std::string extension;
            switch (platform)
            {
            case Platform::Windows: extension = ".exe"; break;
            case Platform::Linux: extension = ".elf"; break;
            case Platform::Android: extension = ".apk"; break;
            case Platform::GameCube: extension = ".dol"; break;
            case Platform::Wii: extension = ".dol"; break;
            case Platform::N3DS: extension = ".3dsx"; break;
            case Platform::Mac: extension = ".macho"; break;
            default: extension = ""; break;
            }

            std::string outputPath = packagedDir + projectName + extension;

            // The manifest only tracks assets, scripts and profile options. A
            // packager's other inputs (the CIA RSF template, banner image /
            // audio files, tool versions) are not in it, so re-run the wrap
            // step even when cook + compile are skipped. It is cheap (makerom
            // ~1 s) and keeps "edit banner.png, press Build" working.
            {
                const std::string buildProjDir = engineState->mStandalone
                    ? SYS_GetPolyphasePath() + "Standalone/"
                    : projectDir;
                const std::string compiledBinaryDir =
                    ResolveCompiledBinaryDir(platform, buildProjDir, GetEngineConfig()->mPackageForSteam);

                if (!RunPostPackage(platform, projectName, projectDir, packagedDir, compiledBinaryDir))
                {
                    mBuildState.Reset();
                    return;
                }
            }

            FinishPackagedOutput(packagedDir, platform);

            if (!IsHeadless())
            {
                // Save flags before Reset clears them
                bool runAfterBuild = mBuildState.mRunAfterBuild;
                bool runOnDevice = mBuildState.mRunOnDevice;

                // Handle run-after-build by launching emulator directly (no modal)
                if (runAfterBuild)
                {
                    LogDebug("Build cache: up to date, launching %s", outputPath.c_str());

                    if (runOnDevice && platform == Platform::N3DS)
                    {
                        // 3dslink needs special handling
                        LaunchersModule* launchers = static_cast<LaunchersModule*>(
                            PreferencesManager::Get()->FindModule("External/Launchers"));
                        if (launchers != nullptr && launchers->Is3dsLinkConfigured())
                        {
                            std::string cmd = launchers->Build3dsLinkCommand(outputPath);
                            if (!cmd.empty())
                            {
                                LogDebug("Launching 3dslink: %s", cmd.c_str());
                                SYS_Exec(cmd.c_str());
                            }
                        }
                    }
                    else if (runOnDevice && platform == Platform::Wii)
                    {
                        LaunchersModule* launchers = static_cast<LaunchersModule*>(
                            PreferencesManager::Get()->FindModule("External/Launchers"));
                        if (launchers != nullptr && launchers->IsWiiloadConfigured())
                        {
                            std::string cmd = launchers->BuildWiiloadCommand(outputPath);
                            if (!cmd.empty())
                            {
                                LogDebug("Launching wiiload: %s", cmd.c_str());
                                SYS_Exec(cmd.c_str());
                            }
                        }
                    }
                    else if (runOnDevice && platform == Platform::Android)
                    {
                        LaunchersModule* launchers = static_cast<LaunchersModule*>(
                            PreferencesManager::Get()->FindModule("External/Launchers"));
                        if (launchers != nullptr && launchers->IsAdbConfigured())
                        {
                            std::string installCmd = launchers->BuildAdbInstallCommand(outputPath);
                            if (!installCmd.empty())
                            {
                                LogDebug("adb install: %s", installCmd.c_str());
                                std::string out;
                                SYS_Exec(installCmd.c_str(), &out);
                                if (!out.empty()) LogDebug("%s", out.c_str());
                            }
                            std::string launchCmd = launchers->BuildAdbLaunchCommand();
                            if (!launchCmd.empty())
                            {
                                LogDebug("adb launch: %s", launchCmd.c_str());
                                SYS_Exec(launchCmd.c_str());
                            }
                            // Detached logcat window — doesn't block the editor.
                            if (launchers->mAutoOpenLogcat)
                            {
                                std::string logcatCmd = launchers->BuildAdbLogcatCommand();
                                if (!logcatCmd.empty())
                                {
                                    LogDebug("adb logcat (detached): %s", logcatCmd.c_str());
                                    SYS_ExecDetached(logcatCmd.c_str());
                                }
                            }
                        }
                        else
                        {
                            LogError("adb not configured. Set ADB path in Preferences > External > Launchers.");
                        }
                    }
                    else if (platform == Platform::Windows || platform == Platform::Linux || platform == Platform::Mac)
                    {
                        // Desktop build: no emulator involved, run the packaged
                        // game directly on the host.
                        if (!LaunchDesktopBuild(platform, outputPath))
                        {
                            LogError("Cannot run a %s build on this host.", GetPlatformString(platform));
                        }
                    }
                    else
                    {
                        LaunchersModule* launchers = static_cast<LaunchersModule*>(
                            PreferencesManager::Get()->FindModule("External/Launchers"));
                        if (launchers != nullptr && launchers->IsEmulatorConfigured(platform))
                        {
                            std::string cmd = launchers->BuildLaunchCommand(platform, outputPath);
                            LogDebug("Launching emulator: %s", cmd.c_str());
                            SYS_Exec(cmd.c_str());
                        }
                        else
                        {
                            LogError("The build is up to date, but no emulator is set for %s. Set one in Preferences > External > Launchers.", GetPlatformString(platform));
                        }
                    }
                }
                else
                {
                    // Just "Build" without run - show brief skip message
                    mBuildState.Reset();
                    mBuildState.mPlatform = platform;
                    mBuildState.mEmbedded = embedded;
                    mBuildDisplayOutput.clear();
                    mBuildAutoScroll = true;
                    mShowBuildModal = true;
                    AppendBuildOutput("Build cache: all files unchanged, skipping rebuild.\n");
                    AppendBuildOutput("Output: " + outputPath + "\n");
                    if (!cachedRuntimePath.empty())
                    {
                        const std::string staleWarning = DescribeStaleRuntime(cachedRuntimePath);
                        if (!staleWarning.empty())
                        {
                            AppendBuildOutput(staleWarning);
                        }
                    }
                    mBuildState.mComplete.store(true);
                    mBuildState.mSuccess.store(false); // Prevent auto-finalize
                }
            }
            return;
        }
        else if (runtimeNewer)
        {
            LogDebug("Build cache: the engine runtime is newer than the packaged game, rebuilding.");
        }
        else
        {
            LogDebug("Build cache: %s", cache->GetRebuildReason().c_str());
        }
    }

    // Snapshot the user's force-rebuild request to a local BEFORE any state-mutating
    // step (we clear mForceRebuild here, and the non-headless path also calls Reset()
    // which wipes mForceCompile). After all resets/inits are done, we write the
    // snapshot back to mBuildState.mForceCompile so BuildPhase1's needCompile decision
    // still sees the user's intent when it runs (even a frame later).
    const bool forceRebuildRequested = mBuildState.mForceRebuild;
    mBuildState.mForceRebuild = false;

    // Same snapshot trick for the build-target id: the BuildData(string) overload
    // sets it before delegating here, but the non-headless path's mBuildState.Reset()
    // would otherwise wipe it before the deferred BuildPhase1 sees it — which
    // silently routes addon-provided targets into the legacy switch-on-Platform
    // path of their basePlatform. The fix is the same idiom as mForceCompile:
    // capture, allow Reset to run, re-apply.
    const std::string targetIdRequested = mBuildState.mTargetId;

    // And again for the Static Content flag, which PackagingWindow writes onto
    // the build state before calling us. Miss this and every build silently
    // cooks as Moddable with no error to show for it.
    const bool staticContentRequested = mBuildState.mStaticContent;
    const bool contentPakRequested = mBuildState.mContentPak;

    // And the per-target option map, for the same reason. PackagingWindow
    // happens to re-apply this after BuildData returns, but callers that don't
    // (controller server, CLI) would otherwise reach PostPackage with an empty
    // map — every target option silently falling back to its default, and the
    // build-cache variant key disagreeing between the check and the write.
    const std::unordered_map<std::string, std::string> targetOptionsRequested = mBuildState.mTargetOptions;

    // In headless mode, run the entire build synchronously (original behavior)
    if (IsHeadless())
    {
        // Reset state for synchronous use
        mBuildState.mPlatform = platform;
        mBuildState.mEmbedded = embedded;
        mBuildState.mRunAfterBuild = false;
        mBuildState.mRunOnDevice = false;
        mBuildState.mForceCompile = forceRebuildRequested;
        mBuildState.mTargetId = targetIdRequested;
        mBuildState.mStaticContent = staticContentRequested;
        mBuildState.mContentPak = contentPakRequested;
        BuildPhase1();
        if (mBuildState.mNeedCompile)
        {
            BuildCompileThreadFunc();
        }
        FinalizeLocalBuild();
        return;
    }

    // Non-headless: open modal, defer Phase 1 to next frame
    mBuildState.Reset();
    mBuildState.mPlatform = platform;
    mBuildState.mEmbedded = embedded;
    mBuildState.mForceCompile = forceRebuildRequested; // write AFTER Reset so it survives
    mBuildState.mTargetId    = targetIdRequested;       // same — see snapshot above
    mBuildState.mStaticContent = staticContentRequested; // same — see snapshot above
    mBuildState.mContentPak    = contentPakRequested;    // same — see snapshot above
    mBuildState.mTargetOptions = targetOptionsRequested; // same — see snapshot above
    mBuildDisplayOutput.clear();
    mBuildAutoScroll = true;
    mShowBuildModal = true;
    mBuildPending = true;
    AppendBuildOutput("Preparing build...\n");
}

bool ActionManager::IsBuildRunning() const
{
    return mBuildPending || mBuildState.mRunning.load() || (mShowBuildModal && !mBuildState.mComplete.load());
}

// Recent Dolphin builds refuse to boot a .dol whose section sizes are not multiples
// of 32 bytes ("Failed to init core"), and devkitPro's elf2dol does not round them.
// Rewrites the file with every section zero padded to 32 bytes. The linker script
// starts each section on a 32 byte boundary, so the padding lands in the gap before
// the next section; a section that would run into its neighbour is left alone.
// Returns true when the file was changed.
static bool PadDolSections(const std::string& path)
{
    static const uint32_t kNumSections = 18;   // 7 text + 11 data
    static const uint32_t kHeaderSize = 0x100;

    std::vector<uint8_t> src;
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        src.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (src.size() < kHeaderSize)
        return false;

    auto readBE = [&](size_t at) -> uint32_t
    {
        return (uint32_t(src[at]) << 24) | (uint32_t(src[at + 1]) << 16) | (uint32_t(src[at + 2]) << 8) | uint32_t(src[at + 3]);
    };

    uint32_t offsets[kNumSections];
    uint32_t addresses[kNumSections];
    uint32_t sizes[kNumSections];
    for (uint32_t i = 0; i < kNumSections; ++i)
    {
        offsets[i] = readBE(0x00 + i * 4);
        addresses[i] = readBE(0x48 + i * 4);
        sizes[i] = readBE(0x90 + i * 4);
        if (sizes[i] != 0 && (uint64_t)offsets[i] + sizes[i] > src.size())
            return false;   // not a well formed .dol: leave it for the emulator to report
    }

    std::vector<uint8_t> dst(src.begin(), src.begin() + kHeaderSize);
    bool changed = false;
    for (uint32_t i = 0; i < kNumSections; ++i)
    {
        if (sizes[i] == 0)
            continue;

        uint32_t padded = (sizes[i] + 31u) & ~31u;
        for (uint32_t other = 0; other < kNumSections; ++other)
        {
            const bool startsInsidePadding = other != i && sizes[other] != 0 &&
                addresses[other] >= addresses[i] + sizes[i] && addresses[other] < addresses[i] + padded;
            if (startsInsidePadding)
            {
                padded = sizes[i];
                break;
            }
        }

        const uint32_t newOffset = (uint32_t)dst.size();
        dst.insert(dst.end(), src.begin() + offsets[i], src.begin() + offsets[i] + sizes[i]);
        dst.resize(dst.size() + (padded - sizes[i]), 0);

        changed = changed || padded != sizes[i] || newOffset != offsets[i];
        const uint32_t header[2][2] = { { 0x00 + i * 4, newOffset }, { 0x90 + i * 4, padded } };
        for (const auto& field : header)
        {
            dst[field[0]] = uint8_t(field[1] >> 24);
            dst[field[0] + 1] = uint8_t(field[1] >> 16);
            dst[field[0] + 2] = uint8_t(field[1] >> 8);
            dst[field[0] + 3] = uint8_t(field[1]);
        }
    }

    if (!changed)
        return false;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write((const char*)dst.data(), (std::streamsize)dst.size());
    return out.good();
}

// Packaging copies a prebuilt engine runtime into the game. When that runtime is
// older than the editor doing the packaging, the game runs without the engine
// changes the editor has. Returns the warning to show, or "" when there is none.
static std::string DescribeStaleRuntime(const std::string& runtimePath)
{
    std::error_code ec;
    const std::filesystem::path editorExe(SYS_GetExecutablePath());
    std::filesystem::file_time_type editorTime = std::filesystem::last_write_time(editorExe, ec);
    if (ec)
        return "";

    // A Shared editor is a small launcher; the engine is in the DLL beside it.
    std::error_code dllEc;
    const auto dllTime = std::filesystem::last_write_time(editorExe.parent_path() / "PolyphaseEditor.dll", dllEc);
    if (!dllEc && dllTime > editorTime)
        editorTime = dllTime;

    const auto runtimeTime = std::filesystem::last_write_time(std::filesystem::path(runtimePath), ec);
    if (ec || editorTime - runtimeTime <= std::chrono::hours(1))
        return "";

    const long long days = (std::chrono::duration_cast<std::chrono::hours>(editorTime - runtimeTime).count() + 12) / 24;
    const std::string age = days >= 1 ? (std::to_string(days) + (days == 1 ? " day" : " days")) : std::string("more than an hour");
    LogWarning("[BUILD] Packaging a game runtime %s older than the editor: %s", age.c_str(), runtimePath.c_str());

    return "WARNING: the game runtime in this package is " + age + " older than this editor.\n"
           "  " + runtimePath + "\n"
           "  Engine changes made since it was built are NOT in the game, so it can behave\n"
           "  differently from Play in the editor. Tick Force Rebuild, or build the Release\n"
           "  configuration, to update it.\n";
}

void ActionManager::AppendBuildOutput(const std::string& text)
{
    std::lock_guard<std::mutex> lock(mBuildState.mOutputMutex);
    mBuildState.mOutput += text;
    mBuildState.mOutputDirty = true;

    // In headless mode the build modal isn't shown, so the streamed compile
    // output (make / devenv / shader compiler stdout+stderr) was being silently
    // collected into mOutput and never surfaced. Mirror it to stdout so CI
    // logs and dev `-headless` runs can actually see what the build did when
    // it fails. fputs avoids LogDebug's prefix/newline so multi-line make
    // output lands verbatim.
    if (IsHeadless())
    {
        fputs(text.c_str(), stdout);
        fflush(stdout);
    }
}

void ActionManager::CancelBuild()
{
    mBuildState.mCancelRequested.store(true);

#if PLATFORM_LINUX || PLATFORM_MAC
    if (mBuildState.mProcessId > 0)
    {
        kill(mBuildState.mProcessId, SIGTERM);
    }
#elif PLATFORM_WINDOWS
    if (mBuildState.mProcessHandle != nullptr)
    {
        TerminateProcess(static_cast<HANDLE>(mBuildState.mProcessHandle), 1);
    }
#endif
}

// glslc from the Vulkan SDK: $VULKAN_SDK first, then PATH. Empty when absent.
static std::string FindGlslcExecutable()
{
    const char* sdk = std::getenv("VULKAN_SDK");
    if (sdk != nullptr && *sdk != 0)
    {
#if PLATFORM_WINDOWS
        std::string candidate = std::string(sdk) + "/Bin/glslc.exe";
#else
        std::string candidate = std::string(sdk) + "/bin/glslc";
#endif
        if (SYS_DoesFileExist(candidate.c_str(), false))
        {
            return candidate;
        }
    }

    std::string output;
#if PLATFORM_WINDOWS
    SYS_Exec("where glslc 2>nul", &output);
#else
    SYS_Exec("command -v glslc 2>/dev/null", &output);
#endif
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r' || output.back() == ' '))
    {
        output.pop_back();
    }
    if (!output.empty() && SYS_DoesFileExist(output.c_str(), false))
    {
        return output;
    }
    return std::string();
}

// True when every shader source under <shaderDir>/src has a compiled
// counterpart in <shaderDir>/bin. Installed editors ship bin/ prebuilt, so a
// missing or broken glslc need not block packaging.
static bool HasPrecompiledShaders(const std::string& shaderDir)
{
    std::string srcDir = shaderDir + "src";
    std::string binDir = shaderDir + "bin/";
    if (!DoesDirExist(srcDir.c_str()) || !DoesDirExist(binDir.c_str()))
    {
        return false;
    }

    bool complete = true;
    uint32_t count = 0;
    DirEntry entry;
    SYS_OpenDirectory(srcDir, entry);
    while (entry.mValid)
    {
        if (!entry.mDirectory)
        {
            const char* ext = strrchr(entry.mFilename, '.');
            if (ext != nullptr && strcmp(ext, ".glsl") != 0)
            {
                ++count;
                if (!SYS_DoesFileExist((binDir + entry.mFilename).c_str(), false))
                {
                    complete = false;
                    break;
                }
            }
        }
        SYS_IterateDirectory(entry);
    }
    SYS_CloseDirectory(entry);
    return complete && count > 0;
}

void ActionManager::BuildPhase1()
{
    Platform platform = mBuildState.mPlatform;
    bool embedded = mBuildState.mEmbedded;

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();

    // Fire OnPreBuild hook (can cancel the build)
    if (hookMgr != nullptr)
    {
        if (!hookMgr->FireOnPreBuild((int32_t)platform))
        {
            LogWarning("Build cancelled by addon hook.");
            AppendBuildOutput("Build cancelled by addon hook.\n");
            mBuildState.mComplete.store(true);
            mBuildState.mSuccess.store(false);
            return;
        }
    }

    // Fire OnPackageStarted hook
    if (hookMgr != nullptr)
    {
        hookMgr->FireOnPackageStarted((int32_t)platform);
    }

    AppendBuildOutput("Firing pre-build hooks...\n");
    LogDebug("Begin packaging...");
    std::string polyphaseDirectory = SYS_GetPolyphasePath();

    const EngineState* engineState = GetEngineState();
    bool standalone = engineState->mStandalone;
    const std::string& projectDir = engineState->mProjectDirectory;
    const std::string& projectName = engineState->mProjectName;
    bool useRomfs = (platform == Platform::N3DS) && embedded;

    std::vector<std::pair<AssetStub*, std::string> > embeddedAssets;
    std::vector<ActionManager::EmbeddedRawAssetEntry> embeddedRawAssets;

    if (projectDir == "")
    {
        LogError("Project directory not set?");
        AppendBuildOutput("ERROR: Project directory not set.\n");
        mBuildState.mComplete.store(true);
        mBuildState.mSuccess.store(false);
        return;
    }

    // Store config for later phases
    mBuildState.mProjectDir = projectDir;
    mBuildState.mProjectName = projectName;
    mBuildState.mStandalone = standalone;
    mBuildState.mUseSteam = GetEngineConfig()->mPackageForSteam;

    // Force Rebuild: wipe the cooker's Intermediate/ cache so per-asset cached
    // artifacts (cooked-texture intermediates, build manifests, etc.) regenerate
    // from source. Without this, stale UUID associations from a previous
    // packaging run can leak into the new package's asset chain — symptom is
    // a runtime "Asset UUID not found" warning while the .oct file is sitting
    // right there in the package. The packaged target dir itself is already
    // wiped a few lines down, so this completes the "truly clean build" intent
    // that users expect from the Force Rebuild checkbox.
    if (mBuildState.mForceCompile)
    {
        const std::string intermediateDir = projectDir + "Intermediate/";
        if (DoesDirExist(intermediateDir.c_str()))
        {
            AppendBuildOutput("Force Rebuild: wiping Intermediate/ for fresh cook...\n");
            RemoveDir(intermediateDir.c_str());
        }
    }

    std::string dkpPath = GetDevkitproPath();
    bool dkpInstalled = (dkpPath != "");
    LogDebug("DevkitPro is %s.", dkpInstalled ? "installed" : "not installed");

    // (1) Create a Packaged directory
    AppendBuildOutput("Creating packaged directory...\n");
    std::string packagedDir = projectDir + "Packaged/";

    if (!DoesDirExist(packagedDir.c_str()))
    {
        CreateDir(packagedDir.c_str());
    }

    packagedDir += ResolvePackageSubdir(mBuildState.mTargetId, platform);
    packagedDir += "/";
    if (DoesDirExist(packagedDir.c_str()))
    {
        RemoveDir(packagedDir.c_str());
    }

    CreateDir(packagedDir.c_str());
    mBuildState.mPackagedDir = packagedDir;

    // Writability preflight — abort BEFORE the cook if the output or Intermediate
    // directories can't be written. This is the guard against permission-denied
    // project locations (OneDrive Known-Folder-Move / Windows Controlled Folder
    // Access on %USERPROFILE%\Documents) silently producing a truncated build
    // that boots to a black screen on GameCube/Wii (embedded mode, no filesystem
    // fallback). See VerifyBuildDirWritable above.
    {
        std::string writeError;
        const std::string intermediateDir = projectDir + "Intermediate/";
        if (!VerifyBuildDirWritable(packagedDir, writeError) ||
            !VerifyBuildDirWritable(intermediateDir, writeError))
        {
            std::string msg =
                "Build failed: " + writeError + "\n"
                "This location is not writable. It is often caused by the project living "
                "under OneDrive / Windows Controlled Folder Access (e.g. your Documents "
                "folder). Move the project to a writable drive (for example M:\\), or allow "
                "the Polyphase editor through Controlled Folder Access, then rebuild.\n";
            LogError("%s", msg.c_str());
            AppendBuildOutput(("ERROR: " + msg).c_str());
            mBuildState.mComplete.store(true);
            mBuildState.mSuccess.store(false);
            return;
        }
    }

    // (2) Cook assets
    AppendBuildOutput("Cooking assets...\n");
    // Compute the strip-prefix for engine asset paths. AssetDir::mPath is the
    // full absolute filesystem path (e.g. ".../polyphase-engine/Engine/Assets/
    // Textures/"). We want the cook to mirror that tree relative to
    // packagedDir as "packagedDir/Engine/Assets/Textures/", so we strip
    // everything up to (and including) the slash before the "Engine/"
    // component in the engine asset root's mPath. Without this normalization
    // the original code did `packagedDir + dir->mPath + "/"`, producing an
    // invalid Windows path with two drive letters — every engine .oct cook
    // silently failed, and the embed step's ReadFile returned 0 bytes for
    // every engine asset (F_Roboto32, T_Default*, M_Default, …).
    std::string engineStripPrefix;
    {
        AssetDir* engineRoot = AssetManager::Get()->FindEngineDirectory();
        if (engineRoot != nullptr)
        {
            const std::string& engineRootPath = engineRoot->mPath;
            size_t engineSlash = engineRootPath.rfind("/Engine/");
            if (engineSlash != std::string::npos)
            {
                engineStripPrefix = engineRootPath.substr(0, engineSlash + 1);
            }
        }
    }

    // What each asset weighs once cooked for this target. Written to the project after
    // the cook so the Storage panel can show build sizes even when the loose files are
    // later embedded or packed into Content.pak.
    std::vector<std::pair<std::string, uint64_t>> cookedSizes;

    std::function<void(AssetDir*, bool)> saveDir = [&](AssetDir* dir, bool engine)
    {
        if (dir == nullptr)
        {
            return;
        }

        std::string packDir;
        if (engine)
        {
            std::string relPath = dir->mPath;
            if (!engineStripPrefix.empty() &&
                relPath.compare(0, engineStripPrefix.length(), engineStripPrefix) == 0)
            {
                relPath = relPath.substr(engineStripPrefix.length());
            }
            packDir = packagedDir + relPath;
            if (packDir.empty() || packDir.back() != '/') packDir += "/";
        }
        else
        {
            packDir = dir->mPath;
            packDir = packDir.substr(projectDir.length());
            packDir = packagedDir + projectName + "/" + packDir;
        }

        if (!DoesDirExist(packDir.c_str()))
        {
            CreateDir(packDir.c_str());
        }

        const uint32_t targetPlatformBit = GetPlatformBit(platform);

        for (uint32_t i = 0; i < dir->mAssetStubs.size(); ++i)
        {
            AssetStub* stub = dir->mAssetStubs[i];

            // Skip assets explicitly excluded from this platform via {asset}.oct.meta.
            // Default mPlatformMask is PlatformBit_All, so .meta-less assets always ship.
            if ((stub->mPlatformMask & targetPlatformBit) == 0u)
            {
                LogDebug("Skipping %s — excluded from %s by .meta", stub->mPath.c_str(), GetPlatformString(platform));
                continue;
            }

            bool alreadyLoaded = (stub->mAsset != nullptr);

            if (!alreadyLoaded)
            {
                AssetManager::Get()->LoadAsset(*stub);
            }

            // LoadAsset can fail silently (missing source file, factory missing
            // because its addon DLL didn't load, corrupt .oct). Skip the stub
            // rather than dereferencing null — the build continues for the rest
            // of the project instead of AV'ing in operator+.
            if (stub->mAsset == nullptr)
            {
                LogWarning("Cook: skipping stub '%s' — asset failed to load", stub->mPath.c_str());
                AppendBuildOutput("Warning: skipping asset (load failed): " + stub->mPath + "\n");
                continue;
            }

            std::string packFile = packDir + stub->mAsset->GetName() + ".oct";

            // Addon CookAsset override: if the resolved build target has a
            // CookAsset callback and it claims this asset (returns non-zero),
            // it has written its own cooked bytes into the Stream and we
            // commit that to disk. Otherwise fall through to the default
            // Asset::SaveFile path using the target's basePlatform for
            // cook-format selection.
            bool cookedByAddon = false;
            if (!mBuildState.mTargetId.empty())
            {
                const RegisteredBuildTarget* target =
                    EditorUIHookManager::Get()->GetBuildTargets().Find(mBuildState.mTargetId.c_str());
                if (target != nullptr && target->mDesc.CookAsset != nullptr)
                {
                    PolyphaseBuildContext ctx{};
                    ctx.structVersion     = POLYPHASE_BUILD_TARGET_API_VERSION;
                    ctx.targetId          = target->mDesc.targetId;
                    ctx.projectName       = mBuildState.mProjectName.c_str();
                    ctx.projectDir        = mBuildState.mProjectDir.c_str();
                    ctx.packageOutputDir  = mBuildState.mPackagedDir.c_str();
                    ctx.basePlatform      = target->mDesc.basePlatform;
                    ctx.embedded          = embedded ? 1 : 0;
                    ctx.forceRebuild      = mBuildState.mForceCompile ? 1 : 0;
                    sBuildCtxOptions      = &mBuildState.mTargetOptions;
                    ctx.GetProfileSetting = &BuildCtx_GetProfileSetting;

                    Stream stream;
                    if (target->mDesc.CookAsset(&ctx, stub->mAsset->RuntimeName(),
                                                static_cast<void*>(stub->mAsset),
                                                static_cast<void*>(&stream)) != 0)
                    {
                        stream.WriteFile(packFile.c_str());
                        cookedByAddon = true;
                    }
                }
            }

            if (!cookedByAddon)
            {
                stub->mAsset->SaveFile(packFile.c_str(), platform);
            }

            if (FILE* cookedFile = fopen(packFile.c_str(), "rb"))
            {
                fseek(cookedFile, 0, SEEK_END);
                cookedSizes.push_back({ stub->mAsset->GetName(), (uint64_t)ftell(cookedFile) });
                fclose(cookedFile);
            }

            if (true)
            {
                AssetManager::Get()->SaveAsset(*stub);
            }

            if (embedded && !useRomfs)
            {
                embeddedAssets.push_back({ stub, packFile });
            }

            if (!alreadyLoaded)
            {
                AssetManager::Get()->UnloadAsset(*stub);
            }
        }

        for (uint32_t i = 0; i < dir->mChildDirs.size(); ++i)
        {
            saveDir(dir->mChildDirs[i], engine);
        }
    };

    AssetDir* engineAssetDir = AssetManager::Get()->FindEngineDirectory();
    AssetDir* projectAssetDir = AssetManager::Get()->FindProjectDirectory();

    // Both trees must exist before the cook can mirror them into the package. A null here
    // means asset discovery never ran for that root — dereferencing it took the whole
    // process down with a segfault whose only clue was a build log ending at
    // "Cooking assets...". Fail the build with something readable instead.
    if (engineAssetDir == nullptr || projectAssetDir == nullptr)
    {
        std::string msg =
            std::string("Build failed: the ") +
            (engineAssetDir == nullptr ? "engine" : "project") +
            " asset directory was never discovered - asset discovery did not run before "
            "the cook. Nothing can be packaged in this state.\n";
        LogError("%s", msg.c_str());
        AppendBuildOutput(("ERROR: " + msg).c_str());
        mBuildState.mComplete.store(true);
        mBuildState.mSuccess.store(false);
        return;
    }

    std::string packEngineDir = packagedDir + engineAssetDir->mName + "/";
    std::string packProjectDir = packagedDir + projectAssetDir->mName + "/";
    CreateDir(packEngineDir.c_str());
    CreateDir(packProjectDir.c_str());

    saveDir(engineAssetDir, true);
    saveDir(projectAssetDir, false);

    // Size manifest for the Storage panel: Saves/BuildSizes/<target>.json.
    {
        const std::string& sizeProjDir = GetEngineState()->mProjectDirectory;
        if (!sizeProjDir.empty() && !cookedSizes.empty())
        {
            const std::string label = !mBuildState.mTargetId.empty() ? mBuildState.mTargetId : std::string(GetPlatformString(platform));

            std::string json = "{\n  \"target\": \"" + label + "\",\n  \"assets\": {\n";
            for (size_t i = 0; i < cookedSizes.size(); ++i)
            {
                std::string name;
                for (char c : cookedSizes[i].first)
                {
                    if (c == '"' || c == '\\')
                        name += '\\';
                    name += c;
                }
                json += "    \"" + name + "\": " + std::to_string(cookedSizes[i].second) + (i + 1 < cookedSizes.size() ? ",\n" : "\n");
            }
            json += "  }\n}\n";

            CreateDir((sizeProjDir + "Saves").c_str());
            CreateDir((sizeProjDir + "Saves/BuildSizes").c_str());

            Stream sizeStream(json.c_str(), (uint32_t)json.size());
            sizeStream.WriteFile((sizeProjDir + "Saves/BuildSizes/" + label + ".json").c_str());
        }
    }

    // (2b) Copy raw (non-.oct) assets that AssetManager tracks via mRawAssetEntries.
    // These are .mp4 / .json / .png / .txt etc. — invisible to the runtime asset
    // system but needed at the on-disk path the game opens them by. saveDir above
    // only handles cooked .oct files, so this is the parallel step for raw files.
    //
    // Filtering rules (per-asset .meta sidecar):
    //   - Skip if (mPlatformMask & targetPlatformBit) == 0  -> excluded from this platform
    //   - Skip if mEmbed                                    -> handled by the embed pipeline below
    {
        AppendBuildOutput("Copying raw assets...\n");
        const uint32_t rawTargetBit = GetPlatformBit(platform);
        const std::vector<RawAssetEntry>& rawEntries = AssetManager::Get()->GetRawAssetEntries();

        for (const RawAssetEntry& entry : rawEntries)
        {
            if ((entry.mPlatformMask & rawTargetBit) == 0u)
            {
                continue;
            }
            if (entry.mEmbed && embedded && !useRomfs)
            {
                // Route into the embed pipeline below. The VFS lookup key is
                // the runtime path the game would pass to SYS_AcquireFileData,
                // which is relative to the shipped exe's working directory:
                //   engine    -> "Engine/Assets/<...>"           (path used as-is)
                //   project   -> "Assets/<...>"                  (after stripping projectDir)
                //   addon     -> "Packages/<addon>/Assets/<...>" (after stripping projectDir)
                ActionManager::EmbeddedRawAssetEntry rawEmbed;
                rawEmbed.mAbsolutePath = entry.mAbsolutePath;
                rawEmbed.mEngineAsset  = entry.mEngineAsset;

                if (entry.mEngineAsset)
                {
                    rawEmbed.mLookupKey = entry.mAbsolutePath;
                }
                else
                {
                    std::string rel = entry.mAbsolutePath;
                    if (rel.compare(0, projectDir.length(), projectDir) == 0)
                    {
                        rel = rel.substr(projectDir.length());
                    }
                    rawEmbed.mLookupKey = rel;
                }

                // Normalize to forward slashes — VFS shim canonicalizes the
                // same way at lookup time.
                std::replace(rawEmbed.mLookupKey.begin(), rawEmbed.mLookupKey.end(), '\\', '/');

                embeddedRawAssets.push_back(std::move(rawEmbed));
                continue;
            }
            if (entry.mEmbed)
            {
                // Embed flag set but not in embedded build mode (or romfs path).
                // Treat as loose — fall through to the copy branch.
            }

            // Destination mirrors saveDir's projectDir-prefix-strip rule:
            //   engine asset    -> packagedDir + "Engine/Assets/<...>"   (path used as-is)
            //   project asset   -> packagedDir + projectName + "/Assets/<...>"
            //   addon asset     -> packagedDir + projectName + "/Packages/<addon>/Assets/<...>"
            // Both project and addon strip projectDir from mAbsolutePath; the
            // remainder already contains "Packages/<addon>/Assets/..." for addons.
            std::string destPath;
            if (entry.mEngineAsset)
            {
                destPath = packagedDir + entry.mAbsolutePath;
            }
            else
            {
                std::string rel = entry.mAbsolutePath;
                if (rel.compare(0, projectDir.length(), projectDir) == 0)
                {
                    rel = rel.substr(projectDir.length());
                }
                destPath = packagedDir + projectName + "/" + rel;
            }

            // Ensure parent directory exists. Walk the path and CreateDir each
            // missing ancestor (CreateDir is idempotent).
            {
                size_t slash = 0;
                while ((slash = destPath.find('/', slash + 1)) != std::string::npos)
                {
                    std::string parent = destPath.substr(0, slash);
                    if (!DoesDirExist(parent.c_str()))
                    {
                        CreateDir(parent.c_str());
                    }
                }
            }

            SYS_CopyFile(entry.mAbsolutePath.c_str(), destPath.c_str());
        }
    }

    // (3) Generate embedded files and asset registry
    AppendBuildOutput("Generating asset registry...\n");
    std::unordered_map<std::string, AssetStub*>& assetMap = AssetManager::Get()->GetAssetMap();
    FILE* registryFile = nullptr;

    std::string registryFileName = packagedDir + projectName + "/AssetRegistry.txt";
    registryFile = fopen(registryFileName.c_str(), "w");

    const uint32_t registryPlatformBit = GetPlatformBit(platform);
    for (auto pair : assetMap)
    {
        // Skip assets excluded from this platform — they were not cooked to
        // packagedDir, so listing them in the registry would cause runtime
        // load failures.
        if ((pair.second->mPlatformMask & registryPlatformBit) == 0u)
        {
            continue;
        }

        if (pair.second->mAsset != nullptr &&
            pair.second->mEngineAsset)
        {
            AssetManager::Get()->SaveAsset(*pair.second);
        }

        if (registryFile != nullptr)
        {
            const char* regType = Asset::GetNameFromTypeId(pair.second->mType);

            std::string regPath = pair.second->mPath.c_str();
            if (!pair.second->mEngineAsset &&
                regPath.find(projectDir) != std::string::npos)
            {
                regPath = regPath.substr(projectDir.length());
                regPath = projectName + "/" + regPath;
            }

            // Format: TYPE,PATH,UUID_HEX. The UUID column is what lets
            // non-editor runtimes (PSP/GC/etc.) resolve scene asset refs
            // without re-opening every .oct just to read its header.
            fprintf(registryFile, "%s,%s,%016llx\n",
                regType, regPath.c_str(),
                (unsigned long long)pair.second->mUuid);
        }
    }

    if (registryFile != nullptr)
    {
        fclose(registryFile);
        registryFile = nullptr;
    }

    if (!DoesDirExist((projectDir + "Generated").c_str()))
    {
        CreateDir((projectDir + "Generated").c_str());
    }

    std::string embeddedHeaderPath = projectDir + "Generated/EmbeddedAssets.h";
    std::string embeddedSourcePath = projectDir + "Generated/EmbeddedAssets.cpp";
    GenerateEmbeddedAssetFiles(embeddedAssets, embeddedRawAssets, embeddedHeaderPath.c_str(), embeddedSourcePath.c_str());

    // Transpile C# scripts (if the project uses them) BEFORE any script
    // gathering/copying below — generated .lua land in Scripts/CSharp/ and flow
    // through the embedded and loose-copy paths like hand-written Lua.
    if (GetEngineConfig()->mCSharpScripting && CSharpManager::Get()->ProjectHasCSharpSources())
    {
        AppendBuildOutput("Transpiling C# scripts...\n");
        std::string csharpLog;
        bool csharpOk = CSharpManager::Get()->Transpile(false, &csharpLog);
        if (!csharpLog.empty())
        {
            AppendBuildOutput(csharpLog.c_str());
        }
        if (!csharpOk)
        {
            AppendBuildOutput("ERROR: C# script compilation failed. Build aborted.\n");
            mBuildState.mComplete.store(true);
            mBuildState.mSuccess.store(false);
            return;
        }
    }

    // Generate embedded script source files
    AppendBuildOutput("Copying scripts...\n");
    std::vector<std::string> scriptFiles;

    if (embedded && !useRomfs)
    {
        GatherScriptFiles((polyphaseDirectory + "Engine/Scripts/").c_str(), scriptFiles);
        GatherScriptFiles((projectDir + "/Scripts/").c_str(), scriptFiles);

        std::string packagesDir = projectDir + "Packages/";
        if (DoesDirExist(packagesDir.c_str()))
        {
            DirEntry dirEntry;
            SYS_OpenDirectory(packagesDir, dirEntry);

            while (dirEntry.mValid)
            {
                if (dirEntry.mDirectory &&
                    strcmp(dirEntry.mFilename, ".") != 0 &&
                    strcmp(dirEntry.mFilename, "..") != 0)
                {
                    std::string packageScriptsDir = packagesDir + dirEntry.mFilename + "/Scripts/";
                    if (DoesDirExist(packageScriptsDir.c_str()))
                    {
                        GatherScriptFiles(packageScriptsDir.c_str(), scriptFiles);
                    }
                }
                SYS_IterateDirectory(dirEntry);
            }
            SYS_CloseDirectory(dirEntry);
        }
    }
    else
    {
        SYS_CopyDirectory((polyphaseDirectory + "Engine/Scripts/").c_str(), (packagedDir + "Engine/Scripts/").c_str());
        SYS_CopyDirectory((projectDir + "Scripts/").c_str(), (packagedDir + projectName + "/Scripts/").c_str());

        // Don't ship C# sources or project files — only the generated .lua
        // belongs in the package (mirrors the LuaPanda.lua strip below).
        {
            std::string packagedScripts = packagedDir + projectName + "/Scripts/";
            std::error_code stripEc;
            if (std::filesystem::exists(packagedScripts, stripEc))
            {
                for (auto it = std::filesystem::recursive_directory_iterator(
                         packagedScripts, std::filesystem::directory_options::skip_permission_denied, stripEc);
                     it != std::filesystem::recursive_directory_iterator(); it.increment(stripEc))
                {
                    if (stripEc)
                        break;
                    if (!it->is_regular_file(stripEc))
                        continue;
                    std::string ext = it->path().extension().string();
                    if (ext == ".cs" || ext == ".csproj")
                    {
                        std::filesystem::remove(it->path(), stripEc);
                    }
                }
            }
        }

        std::string packagesDir = projectDir + "Packages/";
        if (DoesDirExist(packagesDir.c_str()))
        {
            DirEntry dirEntry;
            SYS_OpenDirectory(packagesDir, dirEntry);

            while (dirEntry.mValid)
            {
                if (dirEntry.mDirectory &&
                    strcmp(dirEntry.mFilename, ".") != 0 &&
                    strcmp(dirEntry.mFilename, "..") != 0)
                {
                    std::string packageName = dirEntry.mFilename;
                    std::string packageDestDir = packagedDir + projectName + "/Packages/" + packageName + "/";

                    auto ensurePackageDestDir = [&]()
                    {
                        // Ensure intermediate dirs exist — Linux SYS_CopyDirectory uses
                        // `cp -r` which fails silently if the destination's parent
                        // (Packages/<addon>/) hasn't been created yet.
                        size_t slash = 0;
                        while ((slash = packageDestDir.find('/', slash + 1)) != std::string::npos)
                        {
                            std::string parent = packageDestDir.substr(0, slash);
                            if (!DoesDirExist(parent.c_str()))
                            {
                                CreateDir(parent.c_str());
                            }
                        }
                        if (!DoesDirExist(packageDestDir.c_str()))
                        {
                            CreateDir(packageDestDir.c_str());
                        }
                    };

                    std::string packageScriptsDir = packagesDir + packageName + "/Scripts/";
                    if (DoesDirExist(packageScriptsDir.c_str()))
                    {
                        ensurePackageDestDir();
                        SYS_CopyDirectory(packageScriptsDir.c_str(), (packageDestDir + "Scripts/").c_str());
                    }

                    std::string packageShadersDir = packagesDir + packageName + "/Shaders/";
                    if (DoesDirExist(packageShadersDir.c_str()))
                    {
                        ensurePackageDestDir();
                        SYS_CopyDirectory(packageShadersDir.c_str(), (packageDestDir + "Shaders/").c_str());
                    }

                    // Note: Packages/<addon>/Assets/ are NOT bulk-copied here anymore.
                    // Each file is discovered into AssetManager::mRawAssetEntries
                    // (or mAssetStubs for .oct) and copied/embedded by the unified
                    // raw-asset and saveDir steps above, which apply per-platform .meta
                    // filtering. This block intentionally handles Scripts + Shaders.
                }
                SYS_IterateDirectory(dirEntry);
            }
            SYS_CloseDirectory(dirEntry);
        }

        if (platform != Platform::Windows && platform != Platform::Linux)
        {
            SYS_RemoveFile((packagedDir + "Engine/Scripts" + "/LuaPanda.lua").c_str());
        }
    }

    std::string scriptHeaderPath = projectDir + "Generated/EmbeddedScripts.h";
    std::string scriptSourcePath = projectDir + "Generated/EmbeddedScripts.cpp";
    GenerateEmbeddedScriptFiles(scriptFiles, scriptHeaderPath.c_str(), scriptSourcePath.c_str());

    if (standalone)
    {
        // Copy the project's Generated/ contents into the engine's Standalone/Generated/
        // — that's what Standalone.vcxproj's <ClCompile Include="Generated\..."> entries
        // resolve to. Earlier this used "Standalone" (root), which flattened the files
        // and left the .vcxproj's `Generated\EmbeddedAssets.cpp` pointing at stale
        // output from a previous packaging run.
        SYS_CopyDirectory((projectDir + "Generated").c_str(),
                          (polyphaseDirectory + "Standalone/Generated").c_str());
    }

    // Copy .octp and Config.ini.
    //
    // Originally both were copied ONLY to the root of packagedDir. That's enough for
    // the initial CWD-relative `Config.ini` read (which discovers `mProjectName`), but
    // NOT for the subsequent `LoadProject("{projectName}/{projectName}.octp", ...)` at
    // `Engine.cpp:431` — which needs the .octp and its sibling Config.ini living in a
    // subdirectory named after the project. Windows shipped builds were silently failing
    // here with "Failed to open file: {projectName}/{projectName}.octp" etc.
    //
    // Fix: keep the original root copies (additive, so nothing that depended on them
    // breaks) AND add the project-subdirectory copies the loader actually needs.
    {
        // Root-level copies — unchanged from original behaviour. Config.ini here is
        // mandatory for the first read; the .octp is kept for any external tooling
        // that might reference it.
        bool copyOk = true;
        copyOk &= SYS_CopyFile((projectDir + projectName + ".octp").c_str(), (packagedDir + projectName + ".octp").c_str());
        copyOk &= SYS_CopyFile((projectDir + "Config.ini").c_str(), (packagedDir + "Config.ini").c_str());

        // Project-subdirectory copies — what the standalone LoadProject() call at
        // Engine.cpp:431 actually opens. Required for shipped exe to boot its project.
        const std::string projSubdir = packagedDir + projectName + "/";
        if (!DoesDirExist(projSubdir.c_str()))
        {
            CreateDir(projSubdir.c_str());
        }
        copyOk &= SYS_CopyFile((projectDir + projectName + ".octp").c_str(), (projSubdir + projectName + ".octp").c_str());
        copyOk &= SYS_CopyFile((projectDir + "Config.ini").c_str(), (projSubdir + "Config.ini").c_str());

        // These are the files the shipped runtime opens at boot. If any failed to
        // copy the build is unbootable, so abort loudly rather than ship it.
        if (!copyOk)
        {
            std::string msg =
                "Build failed: could not stage Config.ini / " + projectName + ".octp into "
                + packagedDir + " (destination not writable). Move the project off a "
                "OneDrive / Controlled-Folder-Access location and rebuild.\n";
            LogError("%s", msg.c_str());
            AppendBuildOutput(("ERROR: " + msg).c_str());
            mBuildState.mComplete.store(true);
            mBuildState.mSuccess.store(false);
            return;
        }
    }

    // Copy the custom icon file into the package, keeping its project-relative path (e.g.
    // Assets/Icons/game.png). The exe's own icon is stamped in FinalizeLocalBuild, after the
    // exe (prebuilt or compiled) has been copied to Packaged/.
    if (platform == Platform::Windows && !GetEngineConfig()->mIconPath.empty())
    {
        std::string iconSrc = projectDir + GetEngineConfig()->mIconPath;
        if (SYS_DoesFileExist(iconSrc.c_str(), false))
        {
            const std::string iconPackaged = packagedDir + GetEngineConfig()->mIconPath;
            std::error_code iconEc;
            std::filesystem::create_directories(std::filesystem::path(iconPackaged).parent_path(), iconEc);
            SYS_CopyFile(iconSrc.c_str(), iconPackaged.c_str());
        }
    }

    // Handle SpirV shaders on Vulkan platforms
    if (platform == Platform::Windows ||
        platform == Platform::Linux ||
        platform == Platform::Mac ||
        platform == Platform::Android)
    {
        // Shader compilation needs glslc from the Vulkan SDK, which end users
        // of an installed editor rarely have. Engine/Shaders/GLSL/bin ships
        // prebuilt, so without glslc we package those instead of failing.
        const std::string shaderDir = polyphaseDirectory + "Engine/Shaders/GLSL/";
        const std::string glslcPath = FindGlslcExecutable();
        const bool havePrecompiled = HasPrecompiledShaders(shaderDir);
        if (glslcPath.empty() && havePrecompiled)
        {
            AppendBuildOutput("glslc (Vulkan SDK) not found; skipping shader compilation and "
                              "packaging the precompiled shaders in Engine/Shaders/GLSL/bin.\n");
            mBuildState.mShaderCompileCommand.clear();
        }
        else
        {
            if (glslcPath.empty())
            {
                AppendBuildOutput("WARNING: glslc (Vulkan SDK) not found and Engine/Shaders/GLSL/bin "
                                  "has no precompiled shaders. Install the LunarG Vulkan SDK "
                                  "(https://vulkan.lunarg.com/sdk/home) and set VULKAN_SDK.\n");
            }
            AppendBuildOutput("Compiling shaders...\n");
#if PLATFORM_WINDOWS
            // /d: the engine may live on a different drive than the shell's cwd.
            std::string shaderCmd = "cd /d \"" + polyphaseDirectory + "Engine/Shaders/GLSL\" && \"./compile.bat\"";
#else
            std::string shaderCmd = "cd \"" + polyphaseDirectory + "Engine/Shaders/GLSL\" && \"./compile.sh\"";
#endif
            mBuildState.mShaderCompileCommand = shaderCmd;

            // In headless mode, compile shaders synchronously here
            if (IsHeadless())
            {
                SYS_Exec(shaderCmd.c_str());
            }
        }

        CreateDir((packagedDir + "Engine/Shaders/").c_str());
        CreateDir((packagedDir + "Engine/Shaders/GLSL/").c_str());

        SYS_CopyDirectory((polyphaseDirectory+"Engine/Shaders/GLSL/bin/").c_str(), (packagedDir + "Engine/Shaders/GLSL/bin/").c_str());
    }

    // Static Build: obfuscate the shipped loose content.
    //
    // Ordering is load-bearing. This must run AFTER GenerateEmbeddedAssetFiles /
    // GenerateEmbeddedScriptFiles above, because those read the cooked files back
    // through Stream::ReadFile -- which now decodes -- and would otherwise emit
    // plaintext byte arrays. They do their own encoding instead (see
    // ConvertFileToByteString). And it must run BEFORE the romfs copy just below,
    // which clones the whole packagedDir, or 3DS would ship unobfuscated.
    if (mBuildState.mStaticContent)
    {
        if (mBuildState.mContentPak)
        {
            // The pak wraps each entry itself, so running the loose sweep first
            // would just be wasted work -- ContentPak::Build passes through
            // anything already wrapped either way.
            AppendBuildOutput("Building Content Pak...\n");

            // `embedded && !useRomfs` is what actually puts content into byte
            // arrays. On 3DS `embedded` instead routes content through romfs as
            // loose files, so treating it as embedded there would delete the
            // very files romfs is about to bundle.
            if (!PackPackagedContent(packagedDir, projectName, embedded && !useRomfs))
            {
                // Pack failed and pruned nothing, so fall back to obfuscated
                // loose files rather than shipping content in the clear.
                AppendBuildOutput("Falling back to obfuscated loose content.\n");
                ObfuscatePackagedContent(packagedDir);
            }
        }
        else
        {
            AppendBuildOutput("Obfuscating content (Static Build)...\n");
            ObfuscatePackagedContent(packagedDir);
        }
    }

    // Romfs setup for 3DS
    std::string intermediateDir = standalone ? polyphaseDirectory+"Standalone/Intermediate" : (projectDir + "/Intermediate");
    std::string romfsDir = intermediateDir + "/Romfs";
    RemoveDir(romfsDir.c_str());
    CreateDir(intermediateDir.c_str());
    CreateDir(romfsDir.c_str());

    if (useRomfs)
    {
    #if PLATFORM_WINDOWS
        SYS_CopyDirectoryRecursive(packagedDir.c_str(), romfsDir.c_str());
    #else
        SYS_Exec(std::string("cp -R " + packagedDir + "/* " + romfsDir).c_str());
    #endif
    }

    // Determine compilation needs
    bool needCompile = true;

    std::string buildProjName = standalone ? "Standalone" : projectName;
    std::string buildProjDir = standalone ? polyphaseDirectory+"Standalone/" : projectDir;
    std::string buildDstExeName = standalone ? "Polyphase" : projectName;

    bool useSteam = mBuildState.mUseSteam;

    std::string prebuiltExePath;
    if (platform == Platform::Windows)
    {
        prebuiltExePath = buildProjDir + "Build/Windows/x64/"
            + (useSteam ? "ReleaseSteam/" : "Release/")
            + "Polyphase.exe";
    }
    else if (platform == Platform::Linux)
    {
        prebuiltExePath = buildProjDir + "Build/Linux/Polyphase.elf";
    }
    else if (platform == Platform::Mac)
    {
        prebuiltExePath = buildProjDir + "Build/Mac/Polyphase.macho";
    }

    if (standalone && !IsHeadless() &&
        (platform == Platform::Windows || platform == Platform::Linux || platform == Platform::Mac))
    {
        // Force Rebuild must invalidate the prebuilt-exe shortcut too, otherwise
        // BuildData silently reuses a stale Polyphase.exe that predates the user's
        // latest source edit. mForceCompile is the snapshot BuildData took before
        // mForceRebuild was cleared.
        needCompile = mBuildState.mForceCompile
            || !SYS_DoesFileExist(prebuiltExePath.c_str(), false);

        if (!needCompile)
        {
            const std::string staleWarning = DescribeStaleRuntime(prebuiltExePath);
            if (!staleWarning.empty())
            {
                AppendBuildOutput(staleWarning);
            }
        }
    }

    mBuildState.mNeedCompile = needCompile;
    mBuildState.mBuildProjDir = buildProjDir;
    mBuildState.mPrebuiltExePath = prebuiltExePath;

    LogWarning("[BUILD] needCompile=%d plat=%d", needCompile ? 1 : 0, (int)platform);

    if (needCompile)
    {
        AppendBuildOutput("Setting up compilation...\n");

        // Addon-provided build target override: if the active target carries
        // a GetCompileCommand callback, it owns the compile invocation
        // entirely — bypass the built-in MSBuild/Gradle/Makefile selection.
        // The callback returns a single SYS_ExecFull-able shell command.
        // Built-in targets leave GetCompileCommand null and fall through to
        // the legacy switch path below.
        if (!mBuildState.mTargetId.empty())
        {
            const RegisteredBuildTarget* addonTarget =
                EditorUIHookManager::Get()->GetBuildTargets().Find(mBuildState.mTargetId.c_str());
            if (addonTarget != nullptr && !addonTarget->mIsBuiltIn &&
                addonTarget->mDesc.GetCompileCommand != nullptr)
            {
                PolyphaseBuildContext ctx{};
                ctx.structVersion    = POLYPHASE_BUILD_TARGET_API_VERSION;
                ctx.targetId         = addonTarget->mDesc.targetId;
                ctx.projectName      = projectName.c_str();
                ctx.projectDir       = projectDir.c_str();
                ctx.packageOutputDir = mBuildState.mPackagedDir.c_str();
                ctx.engineDir        = polyphaseDirectory.c_str();
                ctx.basePlatform     = addonTarget->mDesc.basePlatform;
                ctx.embedded         = embedded ? 1 : 0;
                ctx.runAfterBuild    = mBuildState.mRunAfterBuild ? 1 : 0;
                ctx.runOnDevice      = mBuildState.mRunOnDevice ? 1 : 0;
                ctx.forceRebuild     = mBuildState.mForceCompile ? 1 : 0;
                sBuildCtxOptions     = &mBuildState.mTargetOptions;
                ctx.GetProfileSetting = &BuildCtx_GetProfileSetting;

                // Variant 2 — bridge-header generation. If the addon supplies
                // a runtime via `platformExtensionDir`, resolve it to an
                // absolute path and write `<projectDir>/Generated/PolyphasePlatform_*.h`
                // files that #include the addon's headers directly. The engine's
                // fork headers (SystemTypes.h, InputTypes.h, …) pick these up
                // via `#if defined(POLYPHASE_PLATFORM_ADDON)`, so the engine
                // source never has to know the new platform's name.
                //
                // Bridge files are regenerated on every build so a hot-reloaded
                // addon's new path takes effect on the next click without leaving
                // stale forwards on disk.
                if (addonTarget->mDesc.platformExtensionDir != nullptr &&
                    addonTarget->mDesc.platformExtensionDir[0] != '\0')
                {
                    NativeAddonManager* nam = NativeAddonManager::Get();
                    const std::string addonRoot = (nam != nullptr)
                        ? nam->FindAddonRootForBuildTarget(addonTarget->mDesc.targetId)
                        : std::string();

                    if (addonRoot.empty())
                    {
                        LogError("Addon target '%s' has platformExtensionDir set but no installed "
                                 "addon advertises this id in native.buildTargets.",
                                 addonTarget->mDesc.targetId);
                        AppendBuildOutput("ERROR: cannot locate addon root for platform extension.\n");
                        mBuildState.mComplete.store(true);
                        mBuildState.mSuccess.store(false);
                        return;
                    }

                    // Absolute path for file-existence probes (engine side).
                    std::string extDirAbs = addonRoot;
                    if (!extDirAbs.empty() && extDirAbs.back() != '/' && extDirAbs.back() != '\\') extDirAbs += '/';
                    extDirAbs += addonTarget->mDesc.platformExtensionDir;
                    if (!extDirAbs.empty() && extDirAbs.back() != '/' && extDirAbs.back() != '\\') extDirAbs += '/';
                    // Forward slashes only — cl/psp-gcc both accept them, avoids
                    // having to think about C-string escape rules in the #include
                    // text.
                    for (char& c : extDirAbs) { if (c == '\\') c = '/'; }

                    // The bridge file lives at <projectDir>/Generated/<bridge>.h
                    // and is compiled by the target toolchain — which may be
                    // running in a different shell/sandbox than the editor
                    // (e.g. psp-gcc inside WSL on a Windows host, where the
                    // engine's Windows-side absolute path is unreachable).
                    //
                    // Workaround: when the addon lives under <projectDir>, emit
                    // the include as a path RELATIVE to the bridge file. The
                    // build then resolves identically in any shell that runs
                    // make from cwd=<projectDir>. Falls back to the absolute
                    // path if the addon is somewhere outside the project tree
                    // (e.g. a global install cache) — in that case the user has
                    // to live with whatever the host's compiler can resolve.
                    std::string projDirNorm = projectDir;
                    for (char& c : projDirNorm) { if (c == '\\') c = '/'; }
                    if (!projDirNorm.empty() && projDirNorm.back() != '/') projDirNorm += '/';

                    std::string extDirInclude;   // path used in the #include directive
                    if (extDirAbs.size() > projDirNorm.size() &&
                        extDirAbs.compare(0, projDirNorm.size(), projDirNorm) == 0)
                    {
                        // Strip projectDir prefix, prepend ".." (the bridge lives in
                        // <projectDir>/Generated/, one level deep).
                        extDirInclude = std::string("../") + extDirAbs.substr(projDirNorm.size());
                    }
                    else
                    {
                        // Addon outside the project — fall back to absolute. Users
                        // building under WSL with a Windows-side addon will need
                        // either to relocate the addon under <projectDir>/Packages/
                        // or to set up a symlink. Document if it bites someone.
                        extDirInclude = extDirAbs;
                    }

                    const std::string genDir = projectDir + "Generated/";
                    if (!DoesDirExist(genDir.c_str())) CreateDir(genDir.c_str());

                    auto writeBridge = [&](const char* fileName,
                                           const char* addonHeaderName,
                                           bool required) -> bool {
                        // Existence probe uses the absolute path; the #include uses
                        // the relative one.
                        const std::string addonHeaderAbs     = extDirAbs     + addonHeaderName;
                        const std::string addonHeaderInclude = extDirInclude + addonHeaderName;
                        const bool hasIt = SYS_DoesFileExist(addonHeaderAbs.c_str(), false);
                        const std::string outPath = genDir + fileName;

                        Stream s;
                        std::string body = "#pragma once\n";
                        body += "// Auto-generated by Polyphase ActionManager for target: ";
                        body += addonTarget->mDesc.targetId;
                        body += "\n// Source addon root: ";
                        body += addonRoot;
                        body += "\n// DO NOT EDIT — regenerated on every build.\n\n";
                        if (hasIt)
                        {
                            body += "#include \"";
                            body += addonHeaderInclude;
                            body += "\"\n";
                        }
                        else if (required)
                        {
                            body += "#error \"Addon ";
                            body += addonTarget->mDesc.targetId;
                            body += " is missing required platform extension header: ";
                            body += addonHeaderName;
                            body += "\"\n";
                        }
                        else
                        {
                            body += "// (Optional header not provided by this addon — engine falls back to its own stub.)\n";
                        }
                        s.WriteBytes((const uint8_t*)body.data(), (uint32_t)body.size());
                        return s.WriteFile(outPath.c_str());
                    };

                    // Required: every addon-runtime target must supply these.
                    bool ok = true;
                    ok &= writeBridge("PolyphasePlatform_SystemTypes.h", "SystemTypes_Platform.h", true);
                    ok &= writeBridge("PolyphasePlatform_InputTypes.h",  "InputTypes_Platform.h",  true);
                    ok &= writeBridge("PolyphasePlatform_AudioTypes.h",  "AudioTypes_Platform.h",  true);
                    // Optional: network is allowed to stub if the platform has no net.
                    writeBridge("PolyphasePlatform_NetworkTypes.h", "NetworkTypes_Platform.h", false);

                    if (!ok)
                    {
                        LogError("Failed to write platform bridge headers under '%s'.", genDir.c_str());
                        mBuildState.mComplete.store(true);
                        mBuildState.mSuccess.store(false);
                        return;
                    }

                    AppendBuildOutput("Wrote Variant 2 platform bridges to Generated/.\n");
                }

                // Optional PreCook step (fires here once, before compile —
                // addons that need per-build setup hook in via this).
                if (addonTarget->mDesc.PreCook != nullptr)
                {
                    if (addonTarget->mDesc.PreCook(&ctx) == 0)
                    {
                        LogError("Addon target '%s' PreCook returned failure.", addonTarget->mDesc.targetId);
                        AppendBuildOutput("ERROR: addon PreCook step failed.\n");
                        mBuildState.mComplete.store(true);
                        mBuildState.mSuccess.store(false);
                        return;
                    }
                }

                // Resolve the addon's compile command up-front so we can
                // decide what path style the AddonInject.mk should emit
                // before writing it. The mk file is `-include`d by the
                // addon's Makefile, so its INCDIR / LIBDIR / SOURCES paths
                // have to match the shell that will actually consume them:
                // a `wsl bash -lc ...` body cannot see `M:/foo`, while a
                // native Windows / MSYS toolchain cannot see `/mnt/m/foo`.
                // GetCompileCommand is contractually pure (just formats a
                // string from ctx + profile settings) so calling it here —
                // before mk gen instead of after — is safe and keeps the
                // addon-visible call count at exactly one per build.
                char cmdBuf[4096] = {0};
                if (addonTarget->mDesc.GetCompileCommand(&ctx, cmdBuf, sizeof(cmdBuf)) == 0 ||
                    cmdBuf[0] == '\0')
                {
                    LogError("Addon target '%s' GetCompileCommand failed.", addonTarget->mDesc.targetId);
                    AppendBuildOutput("ERROR: addon GetCompileCommand failed.\n");
                    mBuildState.mComplete.store(true);
                    mBuildState.mSuccess.store(false);
                    return;
                }
                mBuildState.mCompileCommand = cmdBuf;

                // Path-style detection for AddonInject.mk. Sniff the
                // compile command for a `wsl ` invocation — PSP's
                // GetCompileCommand emits `wsl bash -lc "..."` on Windows,
                // where Windows-drive paths like `M:/foo` are unreachable
                // and the mounted equivalent is `/mnt/m/foo`. Any addon
                // whose toolchain runs natively on Windows (a hypothetical
                // PS2 build using a Win32-hosted ee-gcc, etc.) won't match
                // this prefix and AddonInject.mk falls back to plain
                // forward-slashed `M:/foo` paths — which native make and
                // MSYS make both accept, but which `wsl` rejects. POSIX
                // hosts never produce Windows-drive paths in the first
                // place, so this whole branch is a no-op there.
                bool addonUsesPosixMount = false;
                {
                    const std::string sniff(cmdBuf);
                    if (sniff.compare(0, 4, "wsl ") == 0 ||
                        sniff.find(" wsl ") != std::string::npos)
                    {
                        addonUsesPosixMount = true;
                    }
                }

                // --- Native engine-addon injection for addon-target builds ---
                // Built-in target dispatch (Windows/Linux/Dolphin/3DS) injects
                // engine-target addon sources into the Standalone makefile /
                // vcxproj at the legacy switch path below. Addon-target builds
                // (PSP today, Dreamcast / PS2 / etc. eventually) bypass all of
                // that, so without this step a project's `Packages/<addon>/Source/`
                // tree silently never compiles into the addon-target binary —
                // and the VideoPlayer / etc. addons disappear at runtime even
                // though their .lua/.assets shipped fine.
                //
                // What we write:
                //   <projectDir>/Generated/AddonPlugins.cpp — runtime registrar
                //     (extern decls + POLYPHASE_REGISTER_PLUGIN macros). Same
                //     file the Standalone path generates; the addon target's
                //     Makefile just needs to pull it into CPPFILES.
                //   <projectDir>/Generated/AddonInject.mk — a make snippet the
                //     addon target's Makefile `-include`s. Appends to SOURCES /
                //     INCDIR / CFLAGS / LIBS so addon Source dirs + per-platform
                //     extras land in the right place without the addon-target's
                //     Makefile needing to know what addons exist.
                {
                    NativeAddonManager* nam = NativeAddonManager::Get();
                    if (nam != nullptr)
                    {
                        nam->DiscoverNativeAddons();
                        std::vector<NativeAddonState> engineAddons = nam->GetEngineAddons();

                        // Ensure Generated/ exists even on a fresh project.
                        SYS_CreateDirectory((projectDir + "Generated").c_str());

                        // Registrar — always written so a project with NO
                        // engine addons gets an empty file (avoids a stale
                        // file from a previous build leaking POLYPHASE_REGISTER_PLUGIN
                        // calls for addons that no longer exist).
                        GenerateAddonPluginsRegistrar(
                            projectDir + "Generated/AddonPlugins.cpp", engineAddons);

                        // AddonInject.mk — also always written. Empty when
                        // there are no engine addons; the addon target's
                        // Makefile -includes it unconditionally so a missing
                        // file would silently break the build.
                        const std::string addonInjectPath = projectDir + "Generated/AddonInject.mk";
                        std::string mk;
                        mk += "# AUTO-GENERATED by ActionManager — addon-target inject.\n";
                        mk += "# DEFINES (not appends) ADDON_* variables your platform\n";
                        mk += "# Makefile references at each variable-definition site:\n";
                        mk += "#   SOURCES         = ... $(ADDON_SOURCES)\n";
                        mk += "#   CPPFILES       += $(ADDON_CPPFILES_EXTRA)\n";
                        mk += "#   INCDIR          = ... $(ADDON_INCDIR)\n";
                        mk += "#   DEFINES         = ... $(ADDON_DEFINES)\n";
                        mk += "#   LIBDIR          = ... $(ADDON_LIBDIR)\n";
                        mk += "#   LIBS            = ... $(ADDON_LIBS)\n";
                        mk += "# Variable-PER-line so the file is empty-safe (no append-to-\n";
                        mk += "# undefined-var rules to worry about) and so the Makefile can\n";
                        mk += "# `-include` this BEFORE its own variable definitions without\n";
                        mk += "# anything getting clobbered.\n\n";

                        // Always emit empty defaults so the Makefile's `$(ADDON_*)`
                        // references never expand to nothing-with-trailing-whitespace
                        // problems and so an addon-free project still parses cleanly.
                        std::string addonSources;
                        std::string addonCppExtra;
                        std::string addonIncdir;
                        std::string addonDefines;
                        std::string addonLibdir;
                        std::string addonLibs;

                        if (!engineAddons.empty())
                        {
                            // Path normaliser — forward-slash + (optional)
                            // Windows-drive conversion. The drive→/mnt/<drv>/
                            // step only fires when the addon's compile
                            // command runs under WSL (PSP today). For
                            // addons that drive a native Windows / MSYS
                            // toolchain, we keep `M:/foo` so make can
                            // resolve `$(wildcard $(dir)/*.cpp)` against
                            // the actual filesystem — emitting `/mnt/m/foo`
                            // there would silently drop every addon source
                            // dir from the build and the link would fail
                            // with `undefined reference to
                            // PolyphasePlugin_GetDesc_<addon>`. The legacy
                            // InjectNativeAddonSources has a parallel
                            // helper (`toMsysPath`, line ~538) for the
                            // built-in console targets that use MSYS make.
                            auto normSlash = [addonUsesPosixMount](std::string s) -> std::string {
                                for (char& c : s) { if (c == '\\') c = '/'; }
                                // Windows drive → /mnt/<lowercase-drive>/...
                                // e.g. "M:/foo" → "/mnt/m/foo". Idempotent for
                                // already-MSYS paths. Skipped when the addon's
                                // shell speaks Windows paths natively.
                                if (addonUsesPosixMount &&
                                    s.size() >= 3 &&
                                    ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
                                    s[1] == ':' &&
                                    s[2] == '/')
                                {
                                    std::string out = "/mnt/";
                                    out += char(s[0] | 0x20);  // lowercase drive
                                    out += s.substr(2);        // includes the leading '/'
                                    s = std::move(out);
                                }
                                if (!s.empty() && s.back() == '/') s.pop_back();
                                return s;
                            };

                            // CAREFUL: for addon-target builds the outer
                            // `platform` is the addon's `basePlatform`
                            // (e.g. Platform::Linux for PSP — see BuildAndRun
                            // around line 1006). Using GetPlatformString(platform)
                            // here would pull in the addon's Linux-or-Windows
                            // `nativePerPlatform.<base>` block for PSP — which
                            // happens to ship `POLYPHASE_WITH_FFMPEG=1` etc.,
                            // landing FFmpeg defines on the PSP build line and
                            // breaking compile. Use the addon-target id as the
                            // extras key instead so addon authors opt INTO
                            // target-specific extras via
                            // `nativePerPlatform["homebrew.psp"]` (or whatever
                            // their targetId is), and the basePlatform's
                            // desktop extras stay where they belong.
                            const std::string platformName = addonTarget->mDesc.targetId
                                ? std::string(addonTarget->mDesc.targetId)
                                : std::string();

                            for (const NativeAddonState& addon : engineAddons)
                            {
                                // Gather every .cpp/.c under the addon's source
                                // dir. Engine-target addons may nest sources under
                                // Backends/, Assets/, etc — we walk the tree and
                                // emit each unique parent dir to SOURCES (the
                                // Makefile's wildcard expansion then picks up
                                // basenames automatically).
                                const std::string srcRoot = addon.mSourcePath + addon.mNativeMetadata.mSourceDir + "/";
                                std::vector<std::string> files;
                                GatherAddonSourceFiles(srcRoot, files);

                                std::set<std::string> dirs;
                                for (const std::string& f : files)
                                {
                                    const auto slash = f.find_last_of('/');
                                    if (slash != std::string::npos)
                                    {
                                        dirs.insert(normSlash(f.substr(0, slash)));
                                    }
                                }

                                if (!dirs.empty())
                                {
                                    mk += "# addon: " + addon.mAddonId + " (" +
                                          std::to_string(files.size()) + " files in " +
                                          std::to_string(dirs.size()) + " dirs)\n";
                                }
                                for (const std::string& d : dirs)
                                {
                                    addonSources += " " + d;
                                }

                                // Add the addon's source root as an include
                                // dir. Engine-target addon source files
                                // typically use `#include "Subdir/Header.h"`
                                // form (e.g. VideoPlayer's
                                // `#include "Assets/VideoClip.h"`), which
                                // resolves only if the addon's `Source/` is
                                // on the compiler's -I list. Without this
                                // every multi-folder addon hits "No such
                                // file or directory" on the very first
                                // header include. Mirror the legacy
                                // InjectNativeAddonsIntoVcxproj behaviour
                                // ("addonSourceRoots are added as include
                                // dirs too" — line ~412 in this file).
                                addonIncdir += " " + normSlash(srcRoot);

                                // Per-platform extras: defines / include dirs / lib dirs / libs.
                                // ResolveExtras concatenates `native.*` (always-on) with
                                // `nativePerPlatform.<platformName>.*` (opt-in per platform).
                                // A missing nativePerPlatform entry for our platform is
                                // benign — just no extras for that addon.
                                const auto extras = addon.mNativeMetadata.ResolveExtras(platformName);
                                for (const std::string& d : extras.mExtraDefines)
                                    addonDefines += " -D" + d;
                                for (const std::string& inc : extras.mExtraIncludeDirs)
                                    addonIncdir += " " + normSlash(addon.mSourcePath + inc);
                                for (const std::string& ld : extras.mExtraLibDirs)
                                    addonLibdir += " -L" + normSlash(addon.mSourcePath + ld);
                                for (const std::string& lb : extras.mExtraLibs)
                                    addonLibs += " -l" + lb;
                            }

                            // The registrar Generated/AddonPlugins.cpp is added
                            // as an explicit CPPFILES entry. VPATH already covers
                            // Generated/ in the platform Makefile (it's where
                            // EmbeddedScripts.cpp comes from).
                            addonCppExtra = " AddonPlugins.cpp";
                        }

                        mk += "ADDON_SOURCES        =" + addonSources      + "\n";
                        mk += "ADDON_CPPFILES_EXTRA =" + addonCppExtra     + "\n";
                        mk += "ADDON_INCDIR         =" + addonIncdir       + "\n";
                        mk += "ADDON_DEFINES        =" + addonDefines      + "\n";
                        mk += "ADDON_LIBDIR         =" + addonLibdir       + "\n";
                        mk += "ADDON_LIBS           =" + addonLibs         + "\n";

                        Stream mkStream(mk.c_str(), (uint32_t)mk.size());
                        mkStream.WriteFile(addonInjectPath.c_str());

                        LogDebug("Addon-target inject: %zu engine addon(s), wrote %s",
                                 engineAddons.size(), addonInjectPath.c_str());
                    }
                }

                // (GetCompileCommand was resolved up-front above so we
                // could pick the right path style for AddonInject.mk;
                // mBuildState.mCompileCommand is already populated.)

                // Compute the post-compile exe path from the addon if it
                // provides a GetCompiledBinaryPath callback; otherwise fall
                // back to <compiledBinaryDir>/<projectName><binaryExtension>.
                char binPath[1024] = {0};
                std::string addonBinaryPath;
                if (addonTarget->mDesc.GetCompiledBinaryPath != nullptr &&
                    addonTarget->mDesc.GetCompiledBinaryPath(&ctx, binPath, sizeof(binPath)) != 0 &&
                    binPath[0] != '\0')
                {
                    addonBinaryPath = binPath;
                }
                else
                {
                    std::string ext = addonTarget->mDesc.binaryExtension ? addonTarget->mDesc.binaryExtension : "";
                    addonBinaryPath = buildProjDir + "Build/" + std::string(addonTarget->mDesc.targetId) + "/" +
                                       (standalone ? "Polyphase" : projectName) + ext;
                }
                mBuildState.mExeSrc = addonBinaryPath;
                mBuildState.mExtension = addonTarget->mDesc.binaryExtension ? addonTarget->mDesc.binaryExtension : "";
                mBuildState.mExeMTimeBeforeBuild = CheckExeIntegrity(addonBinaryPath).mtime;

                if (IsHeadless())
                {
                    // Headless path: the caller (above) will run the compile
                    // synchronously and then call FinalizeLocalBuild.
                }
                else
                {
                    mBuildState.mRunning.store(true);
                    mBuildState.mBuildThread = std::thread(&ActionManager::BuildCompileThreadFunc, this);
                }
                return;
            }
        }

        if (platform == Platform::Windows)
        {
            // W1: Default the solution to the absolute path of the engine's
            // Polyphase.sln. Previous behavior was relative "Polyphase.sln",
            // which depended on the editor's current working directory at the
            // moment devenv was invoked. When a test project's .octp lives
            // somewhere far away from the engine and cwd has drifted (e.g. the
            // user opened the .octp via File Explorer), devenv would fail with
            // "Invalid project" because Polyphase.sln wasn't reachable from
            // cwd. An absolute path makes the launch robust to any cwd.
            std::string solutionPath = polyphaseDirectory + "Polyphase.sln";
            if (engineState->mSolutionPath != "")
            {
                solutionPath = engineState->mSolutionPath;
            }

            // --- Native addon injection for Windows shipped build ---
            // Standalone.vcxproj is explicit-list (no wildcards). Inject <ClCompile> items
            // for the generated plugin-registrar + every addon .cpp, plus per-config
            // AdditionalIncludeDirectories / AdditionalDependencies / AdditionalLibraryDirectories
            // / PreprocessorDefinitions entries from each addon's package.json extras.
            {
                NativeAddonManager* nam = NativeAddonManager::Get();
                if (nam != nullptr)
                {
                    nam->DiscoverNativeAddons();
                    std::vector<NativeAddonState> engineAddons = nam->GetEngineAddons();
                    if (!engineAddons.empty())
                    {
                        SYS_CreateDirectory((buildProjDir + "Generated").c_str());
                        const std::string registrarPath = buildProjDir + "Generated/AddonPlugins.cpp";
                        GenerateAddonPluginsRegistrar(registrarPath, engineAddons);

                        const std::string vcxprojPath = buildProjDir + buildProjName + ".vcxproj";
                        InjectNativeAddonsIntoVcxproj(vcxprojPath, engineAddons, "Generated\\AddonPlugins.cpp");
                        // Record for post-build cleanup so the .vcxproj gets restored from .orig
                        // whether the build succeeds, fails, or is cancelled.
                        mBuildState.mInjectedVcxprojPath = vcxprojPath;
                    }
                }
            }

            // If the user asked for a Force Rebuild, wipe MSBuild's incremental state for
            // this config before invoking devenv. MSBuild's own .tlog-driven
            // up-to-date check will otherwise declare "nothing to do" even after we've
            // edited sources, because the injected addon source mtimes match .tlog
            // expectations. Clearing the intermediate dir + the output exe forces a
            // real full compile and link.
            if (mBuildState.mForceCompile)
            {
                const std::string config = useSteam ? "ReleaseSteam" : "Release";
                const std::string intDir = buildProjDir + "Intermediate/Windows/x64/" + config + "/" + buildProjName + "/";
                const std::string buildDir = buildProjDir + "Build/Windows/x64/" + config + "/";

                LogDebug("[BUILD] Force Rebuild: wiping %s and %sPolyphase.exe",
                         intDir.c_str(), buildDir.c_str());
                AppendBuildOutput("Force Rebuild: clearing intermediates for " + config + "\n");

                if (DoesDirExist(intDir.c_str()))
                {
                    RemoveDir(intDir.c_str());
                }
                // Only remove the exe + incremental-link companion files; keep the rest
                // of Build/ in case other artifacts in that folder are wanted (shaders,
                // side-by-side libs). link.exe will regenerate these.
                SYS_RemoveFile((buildDir + "Polyphase.exe").c_str());
                SYS_RemoveFile((buildDir + "Polyphase.ilk").c_str());
                SYS_RemoveFile((buildDir + "Polyphase.pdb").c_str());

                // Engine.lib is what Standalone links against. devenv /Build (not
                // /Rebuild) will only re-lib Engine if its .lib output is missing -
                // otherwise MSBuild's up-to-date check hands the linker a stale
                // Engine.lib whose exports may not match the user's latest edits.
                // Delete it so the dependency check forces a fresh re-lib.
                //
                // Engine.pdb is cl.exe's compile-time PDB. If it's locked when the
                // next build starts (devenv with a debug session of Polyphase.exe
                // attached, leaked mspdbsrv.exe from a killed prior build, AV scan
                // in flight, ...) every cpp file fails with C1033 and the entire
                // Engine compile aborts. Try to delete it; if the delete fails the
                // lock is real, so abort here with a clear message rather than let
                // devenv spin up a doomed compile.
                const std::string engineBuildDir =
                    polyphaseDirectory + "Engine/Build/Windows/x64/" + config + "/";
                const std::string enginePdb = engineBuildDir + "Engine.pdb";
                const std::string engineLib = engineBuildDir + "Engine.lib";

                SYS_RemoveFile(engineLib.c_str());
                SYS_RemoveFile(enginePdb.c_str());

                if (SYS_DoesFileExist(enginePdb.c_str(), false))
                {
                    LogError("[BUILD] Force Rebuild aborted: %s is locked",
                             enginePdb.c_str());
                    AppendBuildOutput(
                        "ERROR: Could not delete " + enginePdb +
                        " (file is locked).\n"
                        "  Visual Studio likely has a debug session of Polyphase.exe\n"
                        "  attached, or a leaked mspdbsrv.exe is holding the PDB.\n"
                        "  Stop debugging (or close devenv.exe) and retry Force Rebuild.\n");
                    mBuildState.mComplete.store(true);
                    mBuildState.mSuccess.store(false);
                    return;
                }
            }

            // W1: popen routes through `cmd /c "<cmd>"`. When the inner cmd
            // has multiple `"` (which ours does — devenv path, solution path,
            // and config name are all quoted), cmd applies rule 2 of its
            // quote-handling and strips the *leading* `"` and *last* `"` of
            // the whole string. That means we have to wrap the entire
            // command in our own outer `"…"` so the stripping consumes our
            // wrapper instead of breaking the first argument.
            //
            // GetDevenvPath() already returns the executable path wrapped in
            // its own quotes, so the wrapper opens with `""` (outer + path's
            // own leading quote) — that's exactly what we want.
            std::string devenvCmd = "\"" + GetDevenvPath()
                                  + " \"" + solutionPath + "\""
                                  + " /Build \"" + (useSteam ? "ReleaseSteam|x64" : "Release|x64") + "\""
                                  + " /Project " + buildProjName + "\"";
            mBuildState.mCompileCommand = devenvCmd;
        }
        else if (platform == Platform::Android)
        {
            std::string androidAppDir = buildProjDir + "Android/app/";
            std::string androidAssetsDir = androidAppDir + "src/main/assets/";

            // Force Rebuild: wipe Gradle's incremental caches before staging
            // assets and invoking gradlew. Without this:
            //   - app/.cxx/         CMake + ninja cache. Edits to CMakeLists
            //                       (new include paths, source globs, JOB_POOLS,
            //                       EmbeddedScripts.cpp wiring) can be ignored
            //                       because the cached configure step thinks
            //                       nothing relevant changed.
            //   - app/build/        Gradle outputs. `mergeReleaseAssets`'s
            //                       incremental cache occasionally skips
            //                       re-staging when only file contents (not
            //                       names) changed, leaving a stale APK with
            //                       last build's assets/.
            //   - app/src/main/assets/  Last build's staged copy. We recreate
            //                       it below from packagedDir, but blowing it
            //                       away first guarantees no stragglers from a
            //                       prior build with a different layout (e.g.
            //                       before the Bomber/Config.ini staging fix).
            //   - .gradle/          Per-project Gradle task-graph cache. Holds
            //                       "task X was UP-TO-DATE last run, its
            //                       outputs are valid" decisions independent
            //                       of app/build/. Skipping this is what caused
            //                       the `dataBindingGenBaseClassesRelease`
            //                       failure ("R-def.txt which doesn't exist")
            //                       — Gradle marked packageReleaseResources
            //                       UP-TO-DATE based on cached state, then the
            //                       downstream task looked for the deleted
            //                       output. Wiping .gradle/ forces a fresh
            //                       task-graph evaluation.
            if (mBuildState.mForceCompile)
            {
                LogDebug("[BUILD] Force Rebuild (Android): wiping %s.cxx, %sbuild, %s, .gradle",
                         androidAppDir.c_str(), androidAppDir.c_str(),
                         androidAssetsDir.c_str());
                AppendBuildOutput("Force Rebuild: clearing Android CMake + Gradle caches\n");

                std::string cxxDir      = androidAppDir + ".cxx";
                std::string buildDir    = androidAppDir + "build";
                std::string gradleCache = buildProjDir + "Android/.gradle";
                if (DoesDirExist(cxxDir.c_str()))           { RemoveDir(cxxDir.c_str()); }
                if (DoesDirExist(buildDir.c_str()))         { RemoveDir(buildDir.c_str()); }
                if (DoesDirExist(gradleCache.c_str()))      { RemoveDir(gradleCache.c_str()); }
                if (DoesDirExist(androidAssetsDir.c_str())) { RemoveDir(androidAssetsDir.c_str()); }
            }

            if (!DoesDirExist(androidAssetsDir.c_str()))
            {
                CreateDir(androidAssetsDir.c_str());
            }
            SYS_CopyDirectory(packagedDir.c_str(), androidAssetsDir.c_str());

            // The packager places Config.ini and <project>.octp at the package
            // root for desktop runtimes (working dir == package root), but the
            // engine constructs project paths as "<projectName>/<file>". On
            // desktop that prefix happens to resolve at boot anyway; on Android
            // AAssetManager only sees what's literally on disk, so the prefixed
            // paths fail. Stage a second copy under <projectName>/ so the
            // runtime's "Bomber/Config.ini" / "Bomber/Bomber.octp" lookups
            // succeed.
            {
                std::string projAssetDir = androidAssetsDir + projectName + "/";
                if (!DoesDirExist(projAssetDir.c_str()))
                {
                    CreateDir(projAssetDir.c_str());
                }
                SYS_CopyFile((androidAssetsDir + "Config.ini").c_str(),
                             (projAssetDir + "Config.ini").c_str());
                SYS_CopyFile((androidAssetsDir + projectName + ".octp").c_str(),
                             (projAssetDir + projectName + ".octp").c_str());
            }

            // Per-profile Android branding overrides — applicationId / app
            // label / icon source. All three default to "use the engine's
            // stock value" so the build still works for a fresh project that
            // never touched the Target Options panel.
            //
            //   appId       = mTargetOptions["android.applicationId"]
            //                   or "com.you.appname"
            //   appLabel    = mTargetOptions["android.appLabel"]
            //                   or EngineConfig::mProjectName
            //   iconSource  = mTargetOptions["android.iconSource"]
            //                   or EngineConfig::mIconPath
            //
            // Rewrites land on the per-build copy of the Android tree
            // (buildProjDir/Android/) and are scoped to this build; the
            // engine's Standalone/Android/ template stays at its stock
            // values so Force Rebuild → fresh CMakeLists isn't an
            // identity-shifting event.
            {
                auto getOpt = [&](const char* k, const std::string& fallback) -> std::string {
                    auto it = mBuildState.mTargetOptions.find(k);
                    if (it == mBuildState.mTargetOptions.end() || it->second.empty()) return fallback;
                    return it->second;
                };

                const std::string kDefaultAppId  = "com.you.appname";
                const std::string appId          = getOpt("android.applicationId", kDefaultAppId);
                const std::string appLabel       = getOpt("android.appLabel", GetEngineConfig()->mProjectName);
                const std::string iconSource     = getOpt("android.iconSource", GetEngineConfig()->mIconPath);

                const std::string androidRoot    = buildProjDir + "Android/";
                const std::string stringsXml     = androidRoot + "app/src/main/res/values/strings.xml";
                const std::string buildGradle    = androidRoot + "app/build.gradle";
                const std::string manifestXml    = androidRoot + "app/src/main/AndroidManifest.xml";

                // strings.xml — single <string name="app_name">...</string>.
                // Use the ReplaceStringInFile helper to swap whichever value
                // is currently there for the new appLabel. Two passes cover
                // both the freshly-copied template state and the case where
                // a prior build wrote a different label.
                if (SYS_DoesFileExist(stringsXml.c_str(), false))
                {
                    Stream s; s.ReadFile(stringsXml.c_str(), false);
                    std::string content(s.GetData(), s.GetSize());
                    // Regex-light: locate <string name="app_name">…</string> and
                    // replace the inner text. Anchor on the opening tag so
                    // nothing else in the file matches.
                    const std::string openTag = "<string name=\"app_name\">";
                    const std::string closeTag = "</string>";
                    size_t openIdx = content.find(openTag);
                    if (openIdx != std::string::npos)
                    {
                        size_t valStart = openIdx + openTag.size();
                        size_t closeIdx = content.find(closeTag, valStart);
                        if (closeIdx != std::string::npos)
                        {
                            content.replace(valStart, closeIdx - valStart, appLabel);
                            Stream out(content.c_str(), (uint32_t)content.size());
                            out.WriteFile(stringsXml.c_str());
                            LogDebug("Android: strings.xml app_name = \"%s\"", appLabel.c_str());
                        }
                    }
                }

                // AndroidManifest.xml — the activity carries its own
                // android:label="Standalone" that shadows the application's
                // @string/app_name. Drop or override it so the launcher
                // shows the project name.
                if (SYS_DoesFileExist(manifestXml.c_str(), false))
                {
                    Stream s; s.ReadFile(manifestXml.c_str(), false);
                    std::string content(s.GetData(), s.GetSize());
                    const std::string oldLabel = "android:label=\"Standalone\"";
                    const std::string newLabel = "android:label=\"@string/app_name\"";
                    size_t idx = content.find(oldLabel);
                    if (idx != std::string::npos)
                    {
                        content.replace(idx, oldLabel.size(), newLabel);
                        Stream out(content.c_str(), (uint32_t)content.size());
                        out.WriteFile(manifestXml.c_str());
                        LogDebug("Android: manifest activity label → @string/app_name");
                    }
                }

                // build.gradle — applicationId + namespace. The stock value
                // appears in three places (namespace, applicationId, archives
                // baseName-ish bits via setProperty). Only the first two need
                // touching for Play-Store-distinct identity; the rest are
                // either ignored by AGP or read at runtime, not packaging.
                if (SYS_DoesFileExist(buildGradle.c_str(), false))
                {
                    Stream s; s.ReadFile(buildGradle.c_str(), false);
                    std::string content(s.GetData(), s.GetSize());

                    // Replace the quoted value after `namespace` and
                    // `applicationId` keywords with the resolved appId.
                    auto replaceIdLine = [&](const std::string& keyword) {
                        size_t kIdx = content.find(keyword);
                        if (kIdx == std::string::npos) return;
                        size_t quoteStart = content.find_first_of("'\"", kIdx + keyword.size());
                        if (quoteStart == std::string::npos) return;
                        char q = content[quoteStart];
                        size_t quoteEnd = content.find(q, quoteStart + 1);
                        if (quoteEnd == std::string::npos) return;
                        content.replace(quoteStart + 1, quoteEnd - quoteStart - 1, appId);
                    };
                    replaceIdLine("namespace ");
                    replaceIdLine("applicationId ");

                    Stream out(content.c_str(), (uint32_t)content.size());
                    out.WriteFile(buildGradle.c_str());
                    LogDebug("Android: build.gradle applicationId/namespace = \"%s\"", appId.c_str());
                }

                // Stash iconSource for the icon-generation step below to
                // pick up — keeps the lambda + path resolution close to
                // where the value was derived.
                mBuildState.mAndroidResolvedIconSource = iconSource;
            }

            // Engine addons → CMake snippet. Pulled in by the Android
            // CMakeLists.txt via include() so addon Source dirs / include
            // paths / defines / libs land in libstandalone.so. Also writes
            // AddonPlugins.cpp (the registrar) into the same Generated/.
            //
            // Without this, libstandalone.so links cleanly but at runtime
            // the project's Lua scripts that depend on plugin-provided
            // tables (Combat, Mission, Loot, ...) silently degrade — no
            // Lua errors, just `nil`s where addon-registered globals
            // should be. That's exactly the FPS-Demo Android failure mode
            // before this hook was added.
            // "Android" (capitalized), not "android" -- nativePerPlatform keys
            // are case-sensitive and every addon's package.json (and the
            // NativeAddonManager.cpp doc comment) uses "Android". Passing the
            // lowercase form here meant ResolveExtras("android") never matched
            // ANY addon's nativePerPlatform.Android block on ANY project --
            // extraDefines/extraLibs/extraLibDirs were silently dropped for
            // every Android build (extraIncludeDirs from a common, non-platform
            // block could still slip through, masking the bug).
            InjectNativeAddonsIntoCmake(buildProjDir + "Generated/AddonInject.cmake",
                                        buildProjDir,
                                        "Android");

            // Standalone-mode builds drive gradlew from the engine's
            // Standalone/Android/ tree (buildProjDir = polyphaseDir +
            // "Standalone/"), so the CMakeLists.txt looks for AddonInject
            // files in Standalone/Generated/. They're already there if
            // buildProjDir == polyphaseDir/Standalone. For project-mode
            // builds where buildProjDir == projectDir, the existing
            // standalone-Generated copy at line ~1792 ran earlier with
            // pre-inject state — re-sync now so the just-emitted files
            // reach the engine's Standalone/Generated/ before gradle reads
            // them.
            if (standalone == false)
            {
                SYS_CopyFile((buildProjDir + "Generated/AddonInject.cmake").c_str(),
                             (polyphaseDirectory + "Standalone/Generated/AddonInject.cmake").c_str());
                SYS_CopyFile((buildProjDir + "Generated/AddonPlugins.cpp").c_str(),
                             (polyphaseDirectory + "Standalone/Generated/AddonPlugins.cpp").c_str());
            }

            // Launcher icons — generate ic_launcher.png + ic_launcher_round.png
            // at every Android density from the project icon, then delete the
            // stock .webp variants so aapt2 doesn't choke on dual-extension
            // entries for the same resource name. Skips silently if no icon
            // source resolved or the file doesn't exist (build still succeeds
            // with the stock template icons).
            {
                const std::string& iconSource = mBuildState.mAndroidResolvedIconSource;
                if (!iconSource.empty())
                {
                    // Resolve relative paths against the project dir. Absolute
                    // paths (drive letter or leading slash) pass through.
                    std::string iconPath = iconSource;
                    bool isAbsolute =
                        (iconPath.size() >= 2 && iconPath[1] == ':') ||  // Windows drive
                        (!iconPath.empty() && (iconPath[0] == '/' || iconPath[0] == '\\'));
                    if (!isAbsolute)
                    {
                        iconPath = projectDir + iconPath;
                    }

                    if (SYS_DoesFileExist(iconPath.c_str(), false))
                    {
                        int srcW = 0, srcH = 0, srcChans = 0;
                        unsigned char* srcPixels = stbi_load(iconPath.c_str(), &srcW, &srcH, &srcChans, 4);
                        if (srcPixels != nullptr)
                        {
                            struct Density { const char* dir; int size; };
                            const Density densities[] = {
                                { "mipmap-mdpi",    48  },
                                { "mipmap-hdpi",    72  },
                                { "mipmap-xhdpi",   96  },
                                { "mipmap-xxhdpi",  144 },
                                { "mipmap-xxxhdpi", 192 },
                            };

                            const std::string resDir = buildProjDir + "Android/app/src/main/res/";

                            for (const Density& d : densities)
                            {
                                const std::string dirPath = resDir + d.dir + "/";

                                std::vector<unsigned char> dst((size_t)d.size * d.size * 4);
                                stbir_resize_uint8_srgb(
                                    srcPixels, srcW, srcH, 0,
                                    dst.data(), d.size, d.size, 0,
                                    STBIR_RGBA);

                                // ic_launcher.png + ic_launcher_round.png. We
                                // write the same pixels to both — proper
                                // round-mask differentiation would need an
                                // alpha pre-mask, but the legacy round icon
                                // is rarely visible on devices Android 8+
                                // (adaptive icons win there).
                                const char* fileNames[] = { "ic_launcher.png", "ic_launcher_round.png" };
                                for (const char* name : fileNames)
                                {
                                    const std::string out = dirPath + name;
                                    if (!stbi_write_png(out.c_str(), d.size, d.size, 4, dst.data(), d.size * 4))
                                    {
                                        LogWarning("Android icon: failed to write %s", out.c_str());
                                    }
                                }

                                // Remove the stock .webp variants so aapt2
                                // doesn't merge resource buckets with two
                                // different file types for the same name.
                                SYS_RemoveFile((dirPath + "ic_launcher.webp").c_str());
                                SYS_RemoveFile((dirPath + "ic_launcher_round.webp").c_str());
                            }

                            stbi_image_free(srcPixels);

                            // Android 8+ (API 26+) consults the adaptive-icon
                            // XMLs in mipmap-anydpi-v26/ before falling back
                            // to the legacy mipmap-<density>/ PNGs. If we
                            // leave them in place they composite the stock
                            // green-robot foreground over the stock
                            // background — our PNGs are never rendered on
                            // any modern device. Drop the adaptive wrappers
                            // entirely; the system then picks up the
                            // legacy PNG at the right density.
                            //
                            // Also remove the foreground/background vector
                            // drawables they referenced so resource compile
                            // doesn't waste cycles on orphans. Harmless to
                            // leave but cleaner without.
                            const std::string anydpiDir   = resDir + "mipmap-anydpi-v26/";
                            const std::string drawableDir = resDir + "drawable/";
                            const std::string drawableV24 = resDir + "drawable-v24/";
                            SYS_RemoveFile((anydpiDir   + "ic_launcher.xml"           ).c_str());
                            SYS_RemoveFile((anydpiDir   + "ic_launcher_round.xml"     ).c_str());
                            SYS_RemoveFile((drawableDir + "ic_launcher_background.xml").c_str());
                            SYS_RemoveFile((drawableV24 + "ic_launcher_foreground.xml").c_str());

                            LogDebug("Android: generated launcher icons from %s (%dx%d), removed adaptive XMLs",
                                     iconPath.c_str(), srcW, srcH);
                        }
                        else
                        {
                            LogWarning("Android icon: stbi_load failed for %s — %s",
                                       iconPath.c_str(), stbi_failure_reason() ? stbi_failure_reason() : "(unknown)");
                        }
                    }
                    else
                    {
                        LogDebug("Android icon: source not found, keeping stock icons (%s)",
                                 iconPath.c_str());
                    }
                }
            }

            // On Force Rebuild prepend `clean` to the gradle task list. Belt-
            // and-braces alongside the .gradle/ rmdir above: if AV scan held
            // a file lock or the user's host has an unusual umask that left
            // stale state, gradle's `clean` re-evaluates the project model and
            // removes its own task outputs cleanly before the build starts.
            // Normal Build (non-force) skips this to keep iteration fast.
            std::string gradleDir = buildProjDir + "Android/";
            std::string gradleTasks = mBuildState.mForceCompile
                ? std::string("clean assembleRelease")
                : std::string("assembleRelease");
#if PLATFORM_WINDOWS
            // /d: the engine and the project can be on different drives, and a
            // plain `cd` to another drive leaves cmd where it was, so
            // gradlew.bat was "not recognized".
            std::string gradleCmd = "cd /d \"" + gradleDir + "\" && gradlew.bat " + gradleTasks;
#else
            std::string gradleCmd = "cd " + gradleDir + " && \"./gradlew " + gradleTasks + "\"";
#endif
            mBuildState.mCompileCommand = gradleCmd;
        }
        else
        {
            LogWarning("[BUILD] Makefile build path");
            std::string makefilePath = "Makefile_";

            switch (platform)
            {
            case Platform::Linux: makefilePath += "Linux_Game"; break;
            case Platform::Mac: makefilePath += "Mac_Game"; break;
            case Platform::GameCube: makefilePath += "GCN"; break;
            case Platform::Wii: makefilePath += "Wii"; break;
            case Platform::N3DS: makefilePath += "3DS"; break;
            default: OCT_ASSERT(0); break;
            }

            std::string srcMakefile = buildProjDir + makefilePath;
            std::string tmpMakefile = buildProjDir + "Makefile_TEMP";

            if (!SYS_DoesFileExist(srcMakefile.c_str(), false))
            {
                std::string standaloneMakefile = "Standalone/" + makefilePath;
                if (SYS_DoesFileExist(standaloneMakefile.c_str(), false))
                {
                    LogDebug("Makefile not found in project, copying from Standalone: %s", standaloneMakefile.c_str());
                    SYS_CopyFile(standaloneMakefile.c_str(), srcMakefile.c_str());
                }
                else
                {
                    LogError("Makefile not found: %s or %s", srcMakefile.c_str(), standaloneMakefile.c_str());
                    AppendBuildOutput("ERROR: Makefile not found: " + srcMakefile + "\n");
                    mBuildState.mComplete.store(true);
                    mBuildState.mSuccess.store(false);
                    return;
                }
            }

            SYS_CopyFile(srcMakefile.c_str(), tmpMakefile.c_str());

            if (platform == Platform::N3DS)
            {
                ReplaceStringInFile(tmpMakefile, "PolyphaseApp", projectName);
                ReplaceStringInFile(tmpMakefile, "$(CURDIR)/Makefile_3DS", "$(CURDIR)/Makefile_TEMP");
            }

            // W1: Console/Linux Makefiles reference the engine via the relative
            // path `../Engine` (and `../External`), assuming the project lives
            // as a sibling of the engine source tree. Legacy or relocated
            // projects (e.g. anything under TestProjects/) don't satisfy that
            // assumption — `$(CURDIR)/../Engine` then resolves to a missing
            // directory and the build dies at the MakeEngine recursion with
            // "No such file or directory". Detect that and rewrite the
            // references in Makefile_TEMP to absolute engine paths.
            //
            // MAKE_VPATH in the project's makefile treats paths starting with
            // `/` (POSIX) or containing `:` (Windows drive) as absolute, so
            // either form of the absolute engine path is left alone instead
            // of being prefixed with $(CURDIR)/.
            {
                std::string projParentEngine = buildProjDir + "../Engine";
                if (!DoesDirExist(projParentEngine.c_str()))
                {
                    // MSYS make on Windows wants forward-slash paths;
                    // strip any trailing slash so substitutions don't double up.
                    std::string engRoot = polyphaseDirectory;
                    while (!engRoot.empty() && (engRoot.back() == '/' || engRoot.back() == '\\'))
                    {
                        engRoot.pop_back();
                    }
                    for (char& c : engRoot) { if (c == '\\') c = '/'; }

                    LogDebug("Makefile path rewrite: ../Engine and ../External -> %s", engRoot.c_str());
                    ReplaceStringInFile(tmpMakefile, "$(CURDIR)/../Engine", engRoot + "/Engine");
                    ReplaceStringInFile(tmpMakefile, "$(CURDIR)/../External", engRoot + "/External");
                    ReplaceStringInFile(tmpMakefile, "../Engine", engRoot + "/Engine");
                    ReplaceStringInFile(tmpMakefile, "../External", engRoot + "/External");
                }
            }

            std::string projSourceDir = buildProjDir + "Source";
            if (!DoesDirExist(projSourceDir.c_str()))
            {
                std::string standaloneSourceDir = "Standalone/Source";
                if (DoesDirExist(standaloneSourceDir.c_str()))
                {
                    LogDebug("Source folder not found in project, copying from Standalone");
                    SYS_CopyDirectory(standaloneSourceDir.c_str(), projSourceDir.c_str());
                }
            }

            SYS_CreateDirectory((buildProjDir + "Generated").c_str());

            SYS_CopyFile(embeddedHeaderPath.c_str(), (buildProjDir + "Generated/EmbeddedAssets.h").c_str());
            SYS_CopyFile(embeddedSourcePath.c_str(), (buildProjDir + "Generated/EmbeddedAssets.cpp").c_str());
            SYS_CopyFile(scriptHeaderPath.c_str(), (buildProjDir + "Generated/EmbeddedScripts.h").c_str());
            SYS_CopyFile(scriptSourcePath.c_str(), (buildProjDir + "Generated/EmbeddedScripts.cpp").c_str());

            InjectNativeAddonSources(tmpMakefile, buildProjDir, platform);

            // Force Rebuild for Makefile platforms: make's timestamp-only dependency
            // tracking won't notice CFLAGS/LIBS changes from the just-injected addon
            // metadata. If a previous build cached .o files compiled WITHOUT the
            // addon's extras (e.g. -DPOLYPHASE_WITH_FFMPEG=1), make happily reuses
            // them and the resulting .elf silently misses the addon's gated code.
            // Wipe Intermediate/<platform>/ so every source recompiles from scratch.
            if (mBuildState.mForceCompile)
            {
                // Force Rebuild for Makefile-based platforms wipes EVERY cached
                // artifact this target depends on, not just the game intermediates.
                // Stale partial caches in External/Bullet/Intermediate/<plat>/
                // (e.g. an interrupted prior build that left some .o files
                // missing) otherwise survive Force Rebuild and trigger
                // "ar: <file>.o: No such file or directory" at link time, which
                // is impossible to diagnose without knowing the cache layout.
                // Slower than wiping just the game intermediates, but matches
                // what users expect from a button labelled "Force Rebuild".
                const std::string platDir = [&]() -> std::string {
                    switch (platform)
                    {
                    case Platform::Linux:    return "Linux";
                    case Platform::Mac:      return "Mac";
                    case Platform::GameCube: return "GCN";
                    case Platform::Wii:      return "Wii";
                    case Platform::N3DS:     return "3DS";
                    default: return "";
                    }
                }();

                if (!platDir.empty())
                {
                    const std::string exeName = standalone ? "Polyphase" : projectName;
                    const std::string exeExt = (platform == Platform::Linux)    ? ".elf"
                                             : (platform == Platform::Mac)      ? ".macho"
                                             : (platform == Platform::N3DS)    ? ".3dsx"
                                             : /* GCN/Wii */                     ".dol";

                    // Per-platform wipe targets. For each: a directory to nuke
                    // recursively, and an optional file to delete. Empty paths
                    // are skipped (keeps logic linear).
                    struct Target { std::string dir; std::string file; };
                    std::vector<Target> targets;

                    // Standalone game intermediate + final exe.
                    targets.push_back({
                        buildProjDir + "Intermediate/" + platDir + ((platform == Platform::Linux || platform == Platform::Mac) ? "/Game/" : "/"),
                        buildProjDir + "Build/" + platDir + "/" + exeName + exeExt
                    });

                    // Engine library intermediate + .a. Linux/Mac split Editor/Game
                    // intermediates; consoles share a single dir.
                    if (platform == Platform::Linux || platform == Platform::Mac)
                    {
                        targets.push_back({
                            polyphaseDirectory + "Engine/Intermediate/" + platDir + "/EngineGame/",
                            polyphaseDirectory + "Engine/Build/" + platDir + "/libEngineGame.a"
                        });
                    }
                    else
                    {
                        targets.push_back({
                            polyphaseDirectory + "Engine/Intermediate/" + platDir + "/",
                            polyphaseDirectory + "Engine/Build/" + platDir + "/libEngine.a"
                        });
                    }

                    // External/Bullet — Bullet's interrupted-build partial cache
                    // is the actual reported failure mode this block addresses.
                    targets.push_back({
                        polyphaseDirectory + "External/Bullet/Intermediate/" + platDir + "/",
                        polyphaseDirectory + "External/Bullet/Build/" + platDir + "/libBullet.a"
                    });

                    // External/Assimp — only on platforms that build it (Linux/Mac).
                    if (platform == Platform::Linux || platform == Platform::Mac)
                    {
                        targets.push_back({
                            polyphaseDirectory + "External/Assimp/Intermediate/" + platDir + "/",
                            polyphaseDirectory + "External/Assimp/Build/" + platDir + "/libAssimp.a"
                        });
                    }

                    AppendBuildOutput("Force Rebuild: clearing all caches for " + platDir + "\n");
                    for (const Target& t : targets)
                    {
                        if (!t.dir.empty() && DoesDirExist(t.dir.c_str()))
                        {
                            LogDebug("[BUILD] Force Rebuild: wiping %s", t.dir.c_str());
                            RemoveDir(t.dir.c_str());
                        }
                        if (!t.file.empty())
                        {
                            SYS_RemoveFile(t.file.c_str());
                        }
                    }
                }
            }

            mBuildState.mCompileCommand = std::string("make -C \"") + buildProjDir + "\" -f Makefile_TEMP -j 12";
            mBuildState.mTmpMakefile = tmpMakefile;

            // Standalone/Intermediate/<plat>/ is shared by every project and its objects are
            // keyed by file name alone, so an addon source another project also has
            // (N64Lua.cpp, ModBase*.cpp) left an older .o that make took as up to date and
            // linked in -- a link error at best, the other project's code at worst. Give each
            // project its own object folder: the Standalone Makefiles append
            // POLYPHASE_BUILD_KEY to their BUILD. (Not BUILD= itself -- a command-line
            // variable reaches the Engine/Bullet sub-makes too and would redirect theirs.)
            // The key never equals "Standalone", which the outer/inner notdir test needs.
            if (platform == Platform::GameCube || platform == Platform::Wii || platform == Platform::N3DS)
            {
                std::string key;
                for (char c : projectName)
                {
                    if (isalnum((unsigned char)c) || c == '_' || c == '-')
                    {
                        key += c;
                    }
                }
                char hashHex[17] = {};
                snprintf(hashHex, sizeof(hashHex), "%08x", (uint32_t)std::hash<std::string>{}(projectDir));
                key += std::string("_") + hashHex;

                mBuildState.mCompileCommand += " POLYPHASE_BUILD_KEY=" + key;
            }

            if (platform == Platform::N3DS)
            {
                // SMDH metadata (HOME Menu / Homebrew Launcher title, description,
                // author, 48x48 icon). Passed on the make command line: command-line
                // variables override the Makefile's `APP_TITLE := ...` and propagate
                // into the inner `make -C $(BUILD)` pass, so Makefile_TEMP needs no
                // further rewriting. Only set values are appended, so a profile that
                // never touched the 3DS options builds exactly as before.
                auto getOpt = [&](const char* k, const std::string& fallback) -> std::string {
                    auto it = mBuildState.mTargetOptions.find(k);
                    if (it == mBuildState.mTargetOptions.end() || it->second.empty()) return fallback;
                    return it->second;
                };
                auto sanitize = [](const std::string& in) -> std::string {
                    std::string out;
                    for (char c : in)
                    {
                        unsigned char uc = (unsigned char)c;
                        if (uc >= 0x20 && uc < 0x7f && c != '"' && c != '$' && c != '`' && c != '\\')
                        {
                            out += c;
                        }
                    }
                    return out;
                };

                const std::string title = sanitize(getOpt("n3ds.title", ""));
                const std::string description = sanitize(getOpt("n3ds.description", ""));
                const std::string author = sanitize(getOpt("n3ds.author", ""));
                if (!title.empty())       mBuildState.mCompileCommand += " APP_TITLE=\"" + title + "\"";
                if (!description.empty()) mBuildState.mCompileCommand += " APP_DESCRIPTION=\"" + description + "\"";
                if (!author.empty())      mBuildState.mCompileCommand += " APP_AUTHOR=\"" + author + "\"";

                // smdhtool wants exactly 48x48. Generated outside $(BUILD) so
                // `make clean` / Force Rebuild's wipe can't race it.
                std::string iconSource = getOpt("n3ds.iconPath", GetEngineConfig()->mIconPath);
                if (!iconSource.empty())
                {
                    // Image file (anything stb reads) or an imported Texture asset;
                    // a Windows .ico (the App Settings default) falls through to
                    // libctru's default icon.
                    const std::string iconOut = buildProjDir + "Intermediate/3DS_Icon/icon.png";
                    if (CiaPackager::WriteSmdhIcon(iconSource, projectDir, iconOut))
                    {
                        mBuildState.mCompileCommand += " ICON=Intermediate/3DS_Icon/icon.png";
                        AppendBuildOutput("Using custom 3DS icon.\n");
                    }
                    else
                    {
                        LogDebug("3DS icon: '%s' is neither an image the packager can read nor a Texture asset; using the default icon.", iconSource.c_str());
                    }
                }
            }

            if (platform == Platform::Mac)
            {
                // Architecture option of the macOS (App Bundle) target. Passed on the
                // make command line so it reaches Makefile_TEMP and every sub-make
                // (Engine, Bullet, Assimp) through MAKEFLAGS; the makefiles' arch stamp
                // wipes stale objects when it changes. Native (empty) leaves the
                // makefile default (uname -m) in charge.
                auto it = mBuildState.mTargetOptions.find("mac.arch");
                if (it != mBuildState.mTargetOptions.end())
                {
                    const std::string& arch = it->second;
                    if (arch == "universal" || arch == "arm64" || arch == "x86_64")
                    {
                        mBuildState.mCompileCommand += " MAC_ARCH=" + arch;
                    }
                }
            }

            if (platform == Platform::Linux)
            {
                std::string exeName = standalone ? "Polyphase" : projectName;
                mBuildState.mStripCommand = std::string("strip --strip-debug \"") + buildProjDir + "Build/Linux/" + exeName + ".elf\"";
            }
            else if (platform == Platform::Mac)
            {
                // Apple strip: -S drops debug symbols only (keeps the exports
                // addon dylibs resolve against).
                std::string exeName = standalone ? "Polyphase" : projectName;
                mBuildState.mStripCommand = std::string("strip -S \"") + buildProjDir + "Build/Mac/" + exeName + ".macho\"";
            }
        }

        // Compute exe source path and extension for post-build
        std::string exeSrc = ResolveCompiledBinaryDir(platform, buildProjDir, useSteam);

        std::string exeNameBase = standalone ? "Polyphase" : projectName;
        std::string extension = ".exe";

        switch (platform)
        {
        case Platform::Windows: extension = ".exe"; break;
        case Platform::Linux: extension = ".elf"; break;
        case Platform::Android: extension = ".apk"; break;
        case Platform::GameCube: extension = ".dol"; break;
        case Platform::Wii: extension = ".dol"; break;
        case Platform::N3DS: extension = ".3dsx"; break;
        case Platform::Mac: extension = ".macho"; break;
        default: OCT_ASSERT(0); break;
        }

        exeSrc += exeNameBase + extension;
        mBuildState.mExeSrc = exeSrc;
        mBuildState.mExtension = extension;

        // Snapshot the existing exe's mtime so FinalizeLocalBuild can detect a
        // silent compile/link failure that leaves a stale file on disk
        // (e.g. MSVC LTCG link.exe crash). Zero if the file doesn't exist yet.
        mBuildState.mExeMTimeBeforeBuild = CheckExeIntegrity(exeSrc).mtime;

        // Launch compile thread (or run synchronously in headless)
        if (IsHeadless())
        {
            // Headless: handled by caller (BuildData)
        }
        else
        {
            AppendBuildOutput("Compiling...\n");
            mBuildState.mRunning.store(true);
            mBuildState.mBuildThread = std::thread(&ActionManager::BuildCompileThreadFunc, this);
        }
    }
    else
    {
        LogDebug("Reusing pre-compiled game executable.");
        AppendBuildOutput("Reusing pre-compiled executable.\n");

        // Compute exe path for the no-compile case
        std::string exeSrc = ResolveCompiledBinaryDir(platform, buildProjDir, useSteam);

        std::string exeNameBase = standalone ? "Polyphase" : projectName;
        std::string extension = ".exe";
        switch (platform)
        {
        case Platform::Windows: extension = ".exe"; break;
        case Platform::Linux: extension = ".elf"; break;
        case Platform::Android: extension = ".apk"; break;
        case Platform::GameCube: extension = ".dol"; break;
        case Platform::Wii: extension = ".dol"; break;
        case Platform::N3DS: extension = ".3dsx"; break;
        case Platform::Mac: extension = ".macho"; break;
        default: OCT_ASSERT(0); break;
        }

        mBuildState.mExeSrc = prebuiltExePath;
        mBuildState.mExtension = extension;

        // No compilation needed — mark complete and go straight to finalize
        mBuildState.mComplete.store(true);
        mBuildState.mSuccess.store(true);

        if (IsHeadless())
        {
            // Headless: handled by caller (BuildData)
        }
        else
        {
            // Auto-finalize on next modal draw
        }
    }
}

void ActionManager::BuildCompileThreadFunc()
{
#if PLATFORM_WINDOWS
#define popen _popen
#define pclose _pclose
#endif

    // Restore any .vcxproj that was injected before the build (via
    // InjectNativeAddonsIntoVcxproj). Called from every build-exit path so the
    // working tree doesn't accumulate uncommitted addon-source injections after
    // a failed/cancelled build. Idempotent: no-op if nothing was injected, or if
    // the .orig backup is missing.
    auto restoreInjectedVcxproj = [this]()
    {
        if (mBuildState.mInjectedVcxprojPath.empty()) return;
        const std::string vcxprojPath = mBuildState.mInjectedVcxprojPath;
        const std::string backupPath  = vcxprojPath + ".orig";
        if (SYS_DoesFileExist(backupPath.c_str(), false))
        {
            Stream restore;
            if (restore.ReadFile(backupPath.c_str(), false))
            {
                Stream writeBack(restore.GetData(), restore.GetSize());
                writeBack.WriteFile(vcxprojPath.c_str());
                SYS_RemoveFile(backupPath.c_str());
                LogDebug("[BUILD] Restored %s from .orig backup", vcxprojPath.c_str());
            }
        }
        mBuildState.mInjectedVcxprojPath.clear();
    };

    auto runStreamedCommand = [this](const std::string& cmd, const std::string& label) -> int
    {
        AppendBuildOutput(label + "\n");
        LogDebug("[BuildThread] %s", cmd.c_str());

        std::string fullCmd = cmd + " 2>&1";
        FILE* pipe = popen(fullCmd.c_str(), "r");
        if (pipe == nullptr)
        {
            AppendBuildOutput("ERROR: Failed to run command: " + cmd + "\n");
            return -1;
        }

        char buffer[4096];
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            if (mBuildState.mCancelRequested.load())
            {
                pclose(pipe);
                AppendBuildOutput("Build cancelled.\n");
                return -1;
            }
            AppendBuildOutput(buffer);
        }

        int status = pclose(pipe);
#if PLATFORM_WINDOWS || PLATFORM_3DS || PLATFORM_DOLPHIN
        int exitCode = status;
#else
        int exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
        return exitCode;
    };

    // Compile shaders if needed (Vulkan platforms)
    if (!mBuildState.mShaderCompileCommand.empty() && !mBuildState.mCancelRequested.load())
    {
        int shaderExit = runStreamedCommand(mBuildState.mShaderCompileCommand, "--- Compiling shaders ---");
        if (shaderExit != 0 && !mBuildState.mCancelRequested.load() &&
            HasPrecompiledShaders(SYS_GetPolyphasePath() + "Engine/Shaders/GLSL/"))
        {
            // Same escape hatch the old console build offered by letting the
            // user key past compile.bat's pause: the prebuilt SPIR-V in bin/
            // is complete, so ship it rather than abort the whole package.
            AppendBuildOutput("WARNING: shader compilation failed (exit code: " + std::to_string(shaderExit) +
                              "). Continuing with the existing precompiled shaders in Engine/Shaders/GLSL/bin; "
                              "they may be stale if shader sources were edited.\n");
            shaderExit = 0;
        }
        if (shaderExit != 0)
        {
            AppendBuildOutput("Shader compilation failed (exit code: " + std::to_string(shaderExit) + ")\n");
            mBuildState.mExitCode.store(shaderExit);
            mBuildState.mSuccess.store(false);
            mBuildState.mComplete.store(true);
            mBuildState.mRunning.store(false);
            restoreInjectedVcxproj();
            return;
        }
    }

    if (mBuildState.mCancelRequested.load())
    {
        AppendBuildOutput("Build cancelled.\n");
        mBuildState.mSuccess.store(false);
        mBuildState.mComplete.store(true);
        mBuildState.mRunning.store(false);
        restoreInjectedVcxproj();
        return;
    }

    // Run the main compile command
    int exitCode = runStreamedCommand(mBuildState.mCompileCommand, "--- Compiling game ---");

    if (exitCode != 0 || mBuildState.mCancelRequested.load())
    {
        if (mBuildState.mCancelRequested.load())
        {
            AppendBuildOutput("Build cancelled.\n");
        }
        else
        {
            AppendBuildOutput("Compilation failed (exit code: " + std::to_string(exitCode) + ")\n");
        }
        mBuildState.mExitCode.store(exitCode);
        mBuildState.mSuccess.store(false);
        mBuildState.mComplete.store(true);
        mBuildState.mRunning.store(false);

        // Clean up temp makefile even on failure
        if (!mBuildState.mTmpMakefile.empty())
        {
            SYS_RemoveFile(mBuildState.mTmpMakefile.c_str());
        }
        restoreInjectedVcxproj();
        return;
    }

    // Clean up temp makefile
    if (!mBuildState.mTmpMakefile.empty())
    {
        SYS_RemoveFile(mBuildState.mTmpMakefile.c_str());
    }

    // Strip on Linux
    if (!mBuildState.mStripCommand.empty())
    {
        AppendBuildOutput("Stripping debug symbols...\n");
        runStreamedCommand(mBuildState.mStripCommand, "");
    }

    AppendBuildOutput("Compilation successful.\n");
    mBuildState.mExitCode.store(0);
    mBuildState.mSuccess.store(true);
    mBuildState.mComplete.store(true);
    mBuildState.mRunning.store(false);
    restoreInjectedVcxproj();

#if PLATFORM_WINDOWS
#undef popen
#undef pclose
#endif
}

bool ActionManager::RunPostPackage(Platform platform, const std::string& projectName, const std::string& projectDir,
                                   const std::string& packagedDir, const std::string& compiledBinaryDir)
{
    // PostPackage: gives a target a chance to wrap the packaged dir into its
    // native distributable — a console image (Dreamcast .cdi, PS2 .iso, Xbox
    // .xbe / .xiso, 3DS .cia, NDS .nds-rom, ...) or a Linux package (.rpm,
    // .AppImage). Dispatch is on the callback being present, not on where the
    // target came from: the six legacy built-ins leave PostPackage null and
    // skip this block, while built-in packagers that set it run just like an
    // addon's would.
    if (mBuildState.mTargetId.empty() || EditorUIHookManager::Get() == nullptr)
    {
        return true;
    }

    const RegisteredBuildTarget* buildTarget =
        EditorUIHookManager::Get()->GetBuildTargets().Find(mBuildState.mTargetId.c_str());
    if (buildTarget == nullptr || buildTarget->mDesc.PostPackage == nullptr)
    {
        return true;
    }

    const std::string engineDirForCtx = SYS_GetPolyphasePath();

    PolyphaseBuildContext ctx{};
    ctx.structVersion    = POLYPHASE_BUILD_TARGET_API_VERSION;
    ctx.targetId         = buildTarget->mDesc.targetId;
    ctx.projectName      = projectName.c_str();
    ctx.projectDir       = projectDir.c_str();
    ctx.packageOutputDir = packagedDir.c_str();
    ctx.engineDir        = engineDirForCtx.c_str();
    ctx.compiledBinaryDir = compiledBinaryDir.c_str();
    ctx.basePlatform     = buildTarget->mDesc.basePlatform;
    ctx.embedded         = mBuildState.mEmbedded ? 1 : 0;
    ctx.forceRebuild     = mBuildState.mForceCompile ? 1 : 0;
    sBuildCtxOptions     = &mBuildState.mTargetOptions;
    sBuildCtxOwner       = this;
    ctx.GetProfileSetting = &BuildCtx_GetProfileSetting;
    ctx.WriteOutputLine  = &BuildCtx_WriteOutputLine;
    ctx.Log              = &BuildCtx_Log;

    if (buildTarget->mDesc.PostPackage(&ctx) == 0)
    {
        LogError("Target '%s' PostPackage returned failure.", buildTarget->mDesc.targetId);
        AppendBuildOutput("ERROR: PostPackage failed.\n");
        return false;
    }

    (void)platform;
    return true;
}

std::string ActionManager::GetPackagedDir(const std::string& targetId, Platform platform) const
{
    return GetEngineState()->mProjectDirectory + "Packaged/" + ResolvePackageSubdir(targetId, platform) + "/";
}

// The last step of a build that produced a package: copy it to the profile's
// Output Directory when one is set, and note its size for the packaging window.
void ActionManager::FinishPackagedOutput(const std::string& packagedDir, Platform platform)
{
    namespace fs = std::filesystem;
    std::error_code ec;

    uint64_t bytes = 0;
    uint32_t files = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(packagedDir, ec))
    {
        if (entry.is_regular_file(ec))
        {
            bytes += entry.file_size(ec);
            ++files;
        }
    }

    time_t now = time(nullptr);
    struct tm local = {};
#if PLATFORM_WINDOWS
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char when[16];
    strftime(when, sizeof(when), "%H:%M", &local);

    char summary[256];
    snprintf(summary, sizeof(summary), "%s built at %s: %u files, %.1f MB",
        ResolvePackageSubdir(mBuildState.mTargetId, platform).c_str(), when, files, (double)bytes / (1024.0 * 1024.0));
    mLastBuildSummary = summary;
    mLastBuildDir = packagedDir;

    std::string copyDir = mBuildState.mOutputCopyDir;
    mBuildState.mOutputCopyDir.clear();
    if (copyDir.empty())
        return;

    ec.clear();
    fs::create_directories(copyDir, ec);
    ec.clear();
    fs::copy(packagedDir, copyDir, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        LogError("Could not copy the build to %s: %s", copyDir.c_str(), ec.message().c_str());
        AppendBuildOutput("ERROR: Could not copy the build to " + copyDir + ": " + ec.message() + "\n");
        mLastBuildSummary += ". Copy to the Output Directory failed";
    }
    else
    {
        LogDebug("Build copied to %s", copyDir.c_str());
        AppendBuildOutput("Copied to: " + copyDir + "\n");
        mLastBuildSummary += ", copied to " + copyDir;
    }
}

void ActionManager::FinalizeLocalBuild()
{
    // Join thread if joinable
    if (mBuildState.mBuildThread.joinable())
    {
        mBuildState.mBuildThread.join();
    }

    Platform platform = mBuildState.mPlatform;
    bool standalone = mBuildState.mStandalone;
    std::string packagedDir = mBuildState.mPackagedDir;
    std::string projectName = mBuildState.mProjectName;
    std::string projectDir = mBuildState.mProjectDir;
    std::string extension = mBuildState.mExtension;
    std::string exeSrc = mBuildState.mExeSrc;
    bool useSteam = mBuildState.mUseSteam;
    bool needCompile = mBuildState.mNeedCompile;

    // Restore original Standalone icon if it was backed up
    {
        std::string polyphaseDir = SYS_GetPolyphasePath();
        std::string iconBackup = polyphaseDir + "Standalone/Polyphase.ico.bak";
        if (SYS_DoesFileExist(iconBackup.c_str(), false))
        {
            SYS_CopyFile(iconBackup.c_str(), (polyphaseDir + "Standalone/Polyphase.ico").c_str());
            SYS_RemoveFile(iconBackup.c_str());
        }
    }

    if (!mBuildState.mSuccess.load())
    {
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnPackageFinished((int32_t)platform, false);
        if (hookMgr != nullptr) hookMgr->FireOnPostBuild((int32_t)platform, false);
        mShowBuildModal = false;
        return;
    }

    if (!needCompile)
    {
        exeSrc = mBuildState.mPrebuiltExePath;
    }

    // Integrity check the compiled executable before packaging.
    // msbuild / devenv can exit 0 even when link.exe silently crashes,
    // leaving a stale or zero-filled binary on disk. Without this check the
    // broken file gets copied into the packaged output.
    if (needCompile)
    {
        ExeIntegrity info = CheckExeIntegrity(exeSrc);

        bool missing       = !info.exists;
        bool tooSmall      = info.size < 1024;
        bool notRewritten  = info.mtime != 0 &&
                             mBuildState.mExeMTimeBeforeBuild != 0 &&
                             info.mtime <= mBuildState.mExeMTimeBeforeBuild;
        bool badPE         = (platform == Platform::Windows) && info.exists && !info.validPE;

        if (missing || tooSmall || notRewritten || badPE)
        {
            LogError("Build produced an invalid executable: %s", exeSrc.c_str());
            LogError("  exists=%d size=%llu bytes mtime=%lld preMtime=%lld validPE=%d",
                     (int)info.exists,
                     (unsigned long long)info.size,
                     (long long)info.mtime,
                     (long long)mBuildState.mExeMTimeBeforeBuild,
                     (int)info.validPE);
            if (notRewritten)
                LogError("  The compile step claimed success but did not rewrite the executable.");
            if (badPE)
                LogError("  The executable is not a valid PE/MZ image — link.exe may have crashed mid-write.");
            LogError("  Packaging aborted. Clean Standalone/Intermediate and Standalone/Build, then rebuild.");

            EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
            if (hookMgr != nullptr) hookMgr->FireOnPackageFinished((int32_t)platform, false);
            if (hookMgr != nullptr) hookMgr->FireOnPostBuild((int32_t)platform, false);
            mShowBuildModal = false;
            return;
        }
    }

    // Resolve once whether we're shipping for an addon-provided target —
    // several downstream branches need this and recomputing per-branch is
    // both noisy and racy (the registry could change between calls).
    bool isAddonTarget = false;
    if (!mBuildState.mTargetId.empty())
    {
        const RegisteredBuildTarget* t =
            EditorUIHookManager::Get() ?
            EditorUIHookManager::Get()->GetBuildTargets().Find(mBuildState.mTargetId.c_str()) :
            nullptr;
        isAddonTarget = (t != nullptr && !t->mIsBuiltIn);
    }

    if ((platform == Platform::GameCube || platform == Platform::Wii) && extension == ".dol" &&
        PadDolSections(exeSrc))
    {
        AppendBuildOutput("Padded the .dol sections to 32 bytes (needed by current Dolphin builds).\n");
    }

    // Copy the executable into the Packaged folder
    SYS_CopyDirectory(exeSrc.c_str(), packagedDir.c_str());

    // Keep the symbolized .elf that produced this .dol. Build/<Platform>/Polyphase.elf is
    // shared by every project and overwritten on the next package, which leaves on-console
    // exception stack dumps unresolvable. Not copied into Packaged/ (debug info is ~150 MB).
    if (needCompile && (platform == Platform::GameCube || platform == Platform::Wii) &&
        exeSrc.size() > extension.size())
    {
        std::string elfSrc = exeSrc.substr(0, exeSrc.size() - extension.size()) + ".elf";
        if (SYS_DoesFileExist(elfSrc.c_str(), false))
        {
            std::string symDir = projectDir + "Intermediate/Symbols/" + GetPlatformString(platform) + "/";
            std::error_code ec;
            std::filesystem::create_directories(symDir, ec);
            std::string elfDst = symDir + projectName + ".elf";
            std::filesystem::copy_file(elfSrc, elfDst, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
                LogWarning("Could not keep debug symbols %s -> %s: %s", elfSrc.c_str(), elfDst.c_str(), ec.message().c_str());
            else
                AppendBuildOutput("Debug symbols: " + elfDst + "\n");
        }
    }

    // Delete the built binary so a stale file isn't copied on a subsequent
    // failed build. For ADDON targets we keep the .elf — make's incremental
    // logic will short-circuit if the .elf exists, and the addon's stage
    // step won't re-fire to repopulate Build/PSP/ unless we clobber the
    // intermediate cache anyway. The "stale file copy" concern doesn't apply
    // because the addon's PostPackage regenerates EBOOT.PBP from the .elf
    // every build.
    if (needCompile && !isAddonTarget)
    {
        SYS_RemoveFile(exeSrc.c_str());
    }

    // Copy each addon's `copyBinaries` directories (e.g. FFmpeg DLLs) next to the exe so
    // runtime DLL imports resolve. Resolved per target platform — addons that bundle
    // host-specific binaries should put them under nativePerPlatform.<P>.copyBinaries.
    CopyAddonBinariesToPackaged(packagedDir, platform);

    // Engine-built standalone exes ship as "Polyphase.<ext>" and need renaming
    // to "<projectName>.<ext>" so the launcher's project resolution works.
    // Addon-built binaries are already named correctly by their own
    // GetCompiledBinaryPath callback — skip the rename for them, otherwise
    // it tries to move a "Polyphase.pbp" that never existed.
    if (standalone && !isAddonTarget)
    {
        SYS_MoveFile((packagedDir + "Polyphase" + extension).c_str(), (packagedDir + projectName + extension).c_str());
    }

#if PLATFORM_WINDOWS
    // Project icon (App Settings): written into the packaged exe's resources, so it applies to
    // the prebuilt exe of an installed editor as much as to a source build.
    if (platform == Platform::Windows && !isAddonTarget && !GetEngineConfig()->mIconPath.empty())
    {
        const std::string iconSrc = projectDir + GetEngineConfig()->mIconPath;
        const std::string exePath = packagedDir + projectName + extension;
        std::vector<uint8_t> ico;
        std::string iconError;
        if (!SYS_DoesFileExist(iconSrc.c_str(), false))
        {
            LogWarning("Project icon '%s' not found; the exe keeps the engine icon.", iconSrc.c_str());
            AppendBuildOutput("WARNING: Project icon not found: " + iconSrc + "\n");
        }
        else if (!BuildIcoBytes(iconSrc, ico))
        {
            LogWarning("Project icon '%s' is neither a .ico nor a readable image (PNG, JPG, BMP, TGA); the exe keeps the engine icon.", iconSrc.c_str());
            AppendBuildOutput("WARNING: Project icon ignored (not a .ico or readable image).\n");
        }
        else if (!StampIconIntoExe(ico, exePath, iconError))
        {
            LogWarning("Could not set the exe icon from '%s': %s", iconSrc.c_str(), iconError.c_str());
            AppendBuildOutput("WARNING: Could not set the exe icon: " + iconError + "\n");
        }
        else
        {
            AppendBuildOutput("Using custom project icon.\n");
        }
    }
#endif

    if (platform == Platform::Windows && useSteam)
    {
        SYS_CopyDirectory((projectDir + (standalone ? "../" : "../Polyphase/") + "External/Steam/redistributable_bin/win64/steam_api64.dll").c_str(), packagedDir.c_str());

        Stream idStream;
        const char* txtId = "480";
        idStream.WriteBytes((uint8_t*)txtId, (uint32_t)strlen(txtId));
        idStream.WriteFile((packagedDir + "steam_appid.txt").c_str());
    }

    // Verify executable — but only for built-in targets where the post-copy
    // file naming matches `<projectName><binaryExtension>`. Addon-provided
    // targets often have non-standard output layouts (e.g. PSP's PostPackage
    // produces EBOOT.PBP, not <projectName>.pbp), so we defer that
    // validation to the addon itself: PostPackage already returns a
    // success/failure code and we honour that below.
    if (!isAddonTarget &&
        !SYS_DoesFileExist((packagedDir + projectName + extension).c_str(), false))
    {
        LogError("Packaged executable not found: %s", (packagedDir + projectName + extension).c_str());
        LogError("Packaging failed. Please check the log for errors.");
        AppendBuildOutput("ERROR: The packaged executable is missing: " + packagedDir + projectName + extension +
                          "\n  The compiled file could not be copied there. Check that the folder is writable and that the game is not still running from it.\n");

        // Failed, so the build window stays up showing this and the Close button
        // comes back through here once to fire the hooks. Left as a success, the
        // window called this function again every frame.
        mBuildState.mComplete.store(true);
        mBuildState.mSuccess.store(false);
        if (IsHeadless())
        {
            EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
            if (hookMgr != nullptr) hookMgr->FireOnPackageFinished((int32_t)platform, false);
            if (hookMgr != nullptr) hookMgr->FireOnPostBuild((int32_t)platform, false);
        }
        return;
    }

    if (!IsHeadless() && mBuildState.mOpenDirectoryOnFinish && !mBuildState.mRunAfterBuild)
    {
        SYS_ExplorerOpenDirectory(packagedDir.c_str());
    }

    LogDebug("Finished packaging!");

    // PostPackage: gives a target a chance to wrap the packaged dir into its
    // native distributable — a console image (Dreamcast .cdi, PS2 .iso, Xbox
    // .xbe / .xiso, 3DS .cia, NDS .nds-rom, ...) or a Linux package (.rpm,
    // .AppImage). Dispatch is on the callback being present, not on where the
    // target came from: the six legacy built-ins leave PostPackage null and
    // skip this block, while built-in packagers that set it run just like an
    // addon's would.
    {
        // Where make/gradle/msbuild left the binary (Build/3DS/, Build/Linux/,
        // ...). Packagers that wrap a sibling artifact (the 3DS .elf + .smdh
        // for makerom) read it from here.
        std::string compiledBinaryDir;
        size_t slash = mBuildState.mExeSrc.find_last_of("/\\");
        if (slash != std::string::npos)
        {
            compiledBinaryDir = mBuildState.mExeSrc.substr(0, slash + 1);
        }

        if (!RunPostPackage(platform, projectName, projectDir, packagedDir, compiledBinaryDir))
        {
            EditorUIHookManager* hookMgrFail = EditorUIHookManager::Get();
            if (hookMgrFail != nullptr) hookMgrFail->FireOnPackageFinished((int32_t)platform, false);
            if (hookMgrFail != nullptr) hookMgrFail->FireOnPostBuild((int32_t)platform, false);
            // Mark the build done so Update() doesn't re-fire FinalizeLocalBuild
            // every tick. Without this the modal-pending state stays alive and
            // PostPackage gets retried every frame (visible as a flood of
            // "PostPackage returned failure" + xcopy lines in the log).
            mBuildState.mComplete.store(true);
            mBuildState.mSuccess.store(false);
            mShowBuildModal = false;
            return;
        }
    }

    // Save build manifest for incremental builds
    BuildCache* cache = BuildCache::Get();
    if (cache != nullptr)
    {
        cache->BuildCurrentManifest(
            platform, mBuildState.mEmbedded, mBuildState.mStaticContent, mBuildState.mContentPak,
            ResolveBuildVariantKey(mBuildState.mTargetId, mBuildState.mTargetOptions),
            packagedDir);
        cache->SaveManifest();
    }

    FinishPackagedOutput(packagedDir, platform);

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr) hookMgr->FireOnPackageFinished((int32_t)platform, true);
    if (hookMgr != nullptr) hookMgr->FireOnPostBuild((int32_t)platform, true);

    // Handle run-after-build
    if (mBuildState.mRunAfterBuild)
    {
        std::string outputPath = packagedDir + projectName + extension;

        // Addon-provided run/launch override. If the active target supplies
        // RunOnDevice / RunInEmulator callbacks, prefer those over the
        // built-in launcher path so console addons can ship their own
        // hardware-deploy / emulator-launch logic.
        if (!mBuildState.mTargetId.empty())
        {
            const RegisteredBuildTarget* addonTarget =
                EditorUIHookManager::Get()->GetBuildTargets().Find(mBuildState.mTargetId.c_str());
            if (addonTarget != nullptr && !addonTarget->mIsBuiltIn)
            {
                PolyphaseBuildContext ctx{};
                ctx.structVersion    = POLYPHASE_BUILD_TARGET_API_VERSION;
                ctx.targetId         = addonTarget->mDesc.targetId;
                ctx.projectName      = projectName.c_str();
                ctx.projectDir       = projectDir.c_str();
                ctx.packageOutputDir = packagedDir.c_str();
                ctx.basePlatform     = addonTarget->mDesc.basePlatform;
                ctx.embedded         = mBuildState.mEmbedded ? 1 : 0;
                ctx.runAfterBuild    = 1;
                ctx.forceRebuild     = mBuildState.mForceCompile ? 1 : 0;
                ctx.runOnDevice      = mBuildState.mRunOnDevice ? 1 : 0;
                sBuildCtxOptions     = &mBuildState.mTargetOptions;
                ctx.GetProfileSetting = &BuildCtx_GetProfileSetting;

                char cmdBuf[2048] = {0};
                bool handled = false;
                if (mBuildState.mRunOnDevice && addonTarget->mDesc.RunOnDevice != nullptr &&
                    addonTarget->mDesc.RunOnDevice(&ctx, cmdBuf, sizeof(cmdBuf)) != 0 && cmdBuf[0] != '\0')
                {
                    LogDebug("Addon RunOnDevice: %s", cmdBuf);
                    SYS_Exec(cmdBuf);
                    handled = true;
                }
                else if (!mBuildState.mRunOnDevice && addonTarget->mDesc.RunInEmulator != nullptr &&
                         addonTarget->mDesc.RunInEmulator(&ctx, cmdBuf, sizeof(cmdBuf)) != 0 && cmdBuf[0] != '\0')
                {
                    LogDebug("Addon RunInEmulator: %s", cmdBuf);
                    SYS_Exec(cmdBuf);
                    handled = true;
                }
                if (handled)
                {
                    mShowBuildModal = false;
                    return;
                }
            }
        }

        if (mBuildState.mRunOnDevice && platform == Platform::N3DS)
        {
            // Delegate to PackagingWindow for 3dslink
            GetPackagingWindow()->BuildAndRunWithProfile(platform, mBuildState.mEmbedded, true);
        }
        else if (mBuildState.mRunOnDevice && platform == Platform::Wii)
        {
            // Launch wiiload directly
            LaunchersModule* launchers = static_cast<LaunchersModule*>(
                PreferencesManager::Get()->FindModule("External/Launchers"));

            if (launchers != nullptr && launchers->IsWiiloadConfigured())
            {
                std::string cmd = launchers->BuildWiiloadCommand(outputPath);
                if (!cmd.empty())
                {
                    LogDebug("Launching wiiload: %s", cmd.c_str());
                    SYS_Exec(cmd.c_str());
                }
            }
            else
            {
                LogError("wiiload not configured. Set Wii IP in Preferences > External > Launchers.");
            }
        }
        else if (mBuildState.mRunOnDevice && platform == Platform::Android)
        {
            // Install + launch via adb. Captures install output so the build
            // modal shows "Success" or any failure ("INSTALL_PARSE_FAILED_*",
            // "more than one device/emulator", etc.) without the user having
            // to shell out manually.
            LaunchersModule* launchers = static_cast<LaunchersModule*>(
                PreferencesManager::Get()->FindModule("External/Launchers"));

            if (launchers != nullptr && launchers->IsAdbConfigured())
            {
                std::string installCmd = launchers->BuildAdbInstallCommand(outputPath);
                if (!installCmd.empty())
                {
                    LogDebug("adb install: %s", installCmd.c_str());
                    AppendBuildOutput("Installing via adb...\n");
                    std::string out;
                    SYS_Exec(installCmd.c_str(), &out);
                    if (!out.empty())
                    {
                        AppendBuildOutput(out);
                        if (out.back() != '\n') AppendBuildOutput("\n");
                    }
                }
                std::string launchCmd = launchers->BuildAdbLaunchCommand();
                if (!launchCmd.empty())
                {
                    LogDebug("adb launch: %s", launchCmd.c_str());
                    AppendBuildOutput("Launching on device...\n");
                    SYS_Exec(launchCmd.c_str());
                }
                // Detached logcat window — independent of the editor's
                // lifetime; closing the editor does NOT close the logcat
                // window, and vice-versa.
                if (launchers->mAutoOpenLogcat)
                {
                    std::string logcatCmd = launchers->BuildAdbLogcatCommand();
                    if (!logcatCmd.empty())
                    {
                        LogDebug("adb logcat (detached): %s", logcatCmd.c_str());
                        AppendBuildOutput("Opening logcat window...\n");
                        SYS_ExecDetached(logcatCmd.c_str());
                    }
                }
            }
            else
            {
                LogError("adb not configured. Set ADB path in Preferences > External > Launchers.");
                AppendBuildOutput(
                    "ERROR: adb not configured.\n"
                    "  Open Preferences > External > Launchers and set the ADB path.\n"
                    "  Typical Windows location: C:\\Android\\Sdk\\platform-tools\\adb.exe\n");
            }
        }
        else if (platform == Platform::Windows || platform == Platform::Linux || platform == Platform::Mac)
        {
            // Desktop build: no emulator involved, run the packaged game
            // directly on the host.
            if (!LaunchDesktopBuild(platform, outputPath))
            {
                LogError("Cannot run a %s build on this host.", GetPlatformString(platform));
            }
        }
        else
        {
            LaunchersModule* launchers = static_cast<LaunchersModule*>(
                PreferencesManager::Get()->FindModule("External/Launchers"));

            if (launchers != nullptr && launchers->IsEmulatorConfigured(platform))
            {
                std::string cmd = launchers->BuildLaunchCommand(platform, outputPath);
                LogDebug("Launching emulator: %s", cmd.c_str());
                SYS_Exec(cmd.c_str());
            }
            else
            {
                LogError("Emulator not configured for %s", GetPlatformString(platform));
            }
        }
    }

    mShowBuildModal = false;
}

bool ActionManager::LaunchDesktopBuild(Platform platform, const std::string& outputPath)
{
#if PLATFORM_WINDOWS
    if (platform != Platform::Windows)
        return false;
#elif PLATFORM_LINUX
    if (platform != Platform::Linux)
        return false;
#elif PLATFORM_MAC
    if (platform != Platform::Mac)
        return false;
#else
    return false;
#endif

    std::string packagedDir = outputPath;
    size_t lastSlash = packagedDir.find_last_of("/\\");
    if (lastSlash != std::string::npos)
    {
        packagedDir = packagedDir.substr(0, lastSlash);
    }

    // cd first: the game resolves Config.ini and the asset tree relative to
    // its working directory.
#if PLATFORM_WINDOWS
    std::string cmd = "cd /d \"" + packagedDir + "\" && \"" + outputPath + "\"";
#elif PLATFORM_MAC
    // Prefer the .app the Mac target wraps around the Mach-O: LaunchServices
    // gives it a Dock icon and evaluates the signature the way a user would.
    // The bundled game pivots to Contents/Resources by itself.
    std::string cmd;
    {
        std::string projectName = outputPath.substr(lastSlash == std::string::npos ? 0 : lastSlash + 1);
        size_t ext = projectName.rfind(".macho");
        if (ext != std::string::npos) projectName = projectName.substr(0, ext);
        std::string bundlePath = packagedDir + "/" + projectName + ".app";
        if (DoesDirExist(bundlePath.c_str()))
        {
            cmd = "open -n \"" + bundlePath + "\"";
        }
        else
        {
            cmd = "cd \"" + packagedDir + "\" && exec \"" + outputPath + "\"";
        }
    }
#else
    std::string cmd = "cd \"" + packagedDir + "\" && exec \"" + outputPath + "\"";
#endif
    LogDebug("Launching desktop build: %s", outputPath.c_str());
    SYS_ExecDetached(cmd.c_str());
    return true;
}

void ActionManager::DrawBuildModal()
{
    if (!mShowBuildModal)
    {
        return;
    }

    // Update display output from shared buffer
    {
        std::lock_guard<std::mutex> lock(mBuildState.mOutputMutex);
        if (mBuildState.mOutputDirty)
        {
            mBuildDisplayOutput = mBuildState.mOutput;
            mBuildState.mOutputDirty = false;
        }
    }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(720, 500), ImGuiCond_FirstUseEver);

    ImGuiWindowFlags modalFlags = ImGuiWindowFlags_NoCollapse;
    bool finalized = false;

    if (ImGui::Begin("Local Build", &mShowBuildModal, modalFlags))
    {
        bool isComplete = mBuildState.mComplete.load();
        bool isSuccess = mBuildState.mSuccess.load();
        bool isCancelled = mBuildState.mCancelRequested.load();
        bool isRunning = mBuildState.mRunning.load();

        // Status header
        if (!isComplete && !isRunning)
        {
            ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "Preparing...");
        }
        else if (!isComplete)
        {
            ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.0f, 1.0f), "Compiling...");
        }
        else if (isCancelled)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Build Cancelled");
        }
        else if (isSuccess)
        {
            ImGui::TextColored(ImVec4(0.0f, 1.0f, 0.0f, 1.0f), "Build Successful!");
        }
        else
        {
            ImGui::TextColored(ImVec4(1.0f, 0.0f, 0.0f, 1.0f), "Build Failed (exit code: %d)", mBuildState.mExitCode.load());
        }

        ImGui::Separator();

        // Collapsible output section
        if (ImGui::CollapsingHeader("Build Output", ImGuiTreeNodeFlags_DefaultOpen))
        {
            float footerHeight = ImGui::GetFrameHeightWithSpacing() + 8.0f;
            ImVec2 outputSize(0, -footerHeight);

            ImGui::BeginChild("BuildOutput", outputSize, true, ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(mBuildDisplayOutput.c_str());

            if (mBuildAutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 10.0f)
            {
                ImGui::SetScrollHereY(1.0f);
            }
            ImGui::EndChild();
        }

        // Footer buttons
        Polyphase::Checkbox("Auto-scroll", &mBuildAutoScroll);

        ImGui::SameLine();
        if (ImGui::Button("Copy"))
        {
            ImGui::SetClipboardText(mBuildDisplayOutput.c_str());
        }

        ImGui::SameLine();
        if (ImGui::Button("Save Log"))
        {
            std::string logPath = mBuildState.mProjectDir + "build_log.txt";
            Stream logStream;
            logStream.WriteBytes((uint8_t*)mBuildDisplayOutput.c_str(), (uint32_t)mBuildDisplayOutput.size());
            logStream.WriteFile(logPath.c_str());
            AppendBuildOutput("Log saved to: " + logPath + "\n");
        }

        ImGui::SameLine();
        float buttonWidth = 80.0f;
        float availWidth = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + availWidth - buttonWidth);

        // Auto-finalize on successful completion
        if (isComplete && isSuccess && !isCancelled)
        {
            FinalizeLocalBuild();
            finalized = true;
        }
        else if (isComplete)
        {
            if (ImGui::Button("Close", ImVec2(buttonWidth, 0)))
            {
                FinalizeLocalBuild();
                finalized = true;
            }
        }
        else if (isRunning)
        {
            if (ImGui::Button("Cancel", ImVec2(buttonWidth, 0)))
            {
                CancelBuild();
            }
        }
    }
    ImGui::End();

    // Handle window close via X button (skip if already finalized above)
    if (!mShowBuildModal && !finalized)
    {
        if (mBuildState.mRunning.load())
        {
            CancelBuild();
            mShowBuildModal = true; // Re-show until build completes
        }
        else if (mBuildState.mComplete.load())
        {
            FinalizeLocalBuild();
        }
        else
        {
            mShowBuildModal = true;
        }
    }
}

void ActionManager::PrepareRelease()
{
    // Make sure to change the POLYPHASE_VERSION definition in Constants.h first.

    // [ ] Package the project for current platform
    std::string platformName = "";
#if PLATFORM_WINDOWS
    ActionManager::Get()->BuildData(Platform::Windows, false);
    platformName = "Windows";
#elif PLATFORM_MAC
    ActionManager::Get()->BuildData(Platform::Mac, false);
    platformName = "Mac";
    SYS_Exec("make -j 12 -C Standalone -f Makefile_Mac_Editor");
#else
    ActionManager::Get()->BuildData(Platform::Linux, false);
    platformName = "Linux";

    // On Linux, make the editor too, in case we are using a cmake-build
    SYS_Exec("make -j 12 -C Standalone -f Makefile_Linux_Editor");
#endif

    // [ ] Destroy/Create directory in CWD for release
    const char* homePath = nullptr;
#if PLATFORM_WINDOWS
    homePath = getenv("USERPROFILE");
#else
    homePath = getenv("HOME");
#endif
    OCT_ASSERT(homePath != nullptr);
    LogDebug("Home path = %s", homePath);

    std::string stagingDir = std::string(homePath) + "/PolyphaseRelease/";
    SYS_RemoveDirectory(stagingDir.c_str());
    SYS_CreateDirectory(stagingDir.c_str());

    // [ ] Copy specific directories. See if we can use rsync on windows?
    std::string cpCmd = std::string("cp -R . ") + stagingDir;
    SYS_Exec(cpCmd.c_str());
    std::string cleanCmd = std::string("cd ") + stagingDir + " && git clean -xdf";
    SYS_Exec(cleanCmd.c_str());

    // [ ] Copy this exectubable (Release Editor) to the staging directory, rename to PolyphaseEditor
#if PLATFORM_WINDOWS
    std::string cpEditorCmd = std::string("cp Standalone/Build/Windows/x64/ReleaseEditor/Polyphase.exe ") + stagingDir + "/PolyphaseEditor.exe";
#elif PLATFORM_MAC
    std::string cpEditorCmd = std::string("cp Standalone/Build/Mac/PolyphaseEditor ") + stagingDir;
#else
    std::string cpEditorCmd = std::string("cp Standalone/Build/Linux/PolyphaseEditor.elf ") + stagingDir;// + std::string("PolyphaseEditor");
#endif

    SYS_Exec(cpEditorCmd.c_str());

    // [ ] Copy the packaged platform's Polyphase exe to the staging directory
#if PLATFORM_WINDOWS
    std::string cpGameCmd = std::string("cp Standalone/Build/Windows/x64/Release/Polyphase.exe ") + stagingDir;
#elif PLATFORM_MAC
    std::string cpGameCmd = std::string("cp Standalone/Build/Mac/Polyphase.macho ") + stagingDir;
#else
    std::string cpGameCmd = std::string("cp Standalone/Build/Linux/Polyphase.elf ") + stagingDir;// + std::string("Polyphase");
#endif

    SYS_Exec(cpGameCmd.c_str());

#if PLATFORM_LINUX
    // Strip out debug symbols to keep the file size small.
    std::string stripEditorCmd = std::string("strip --strip-debug ") + stagingDir + "PolyphaseEditor.elf";
    SYS_Exec(stripEditorCmd.c_str());
    std::string stripCmd = std::string("strip --strip-debug ") + stagingDir + "Polyphase.elf";
    SYS_Exec(stripCmd.c_str());
#elif PLATFORM_MAC
    std::string stripEditorCmd = std::string("strip -S ") + stagingDir + "PolyphaseEditor";
    SYS_Exec(stripEditorCmd.c_str());
    std::string stripCmd = std::string("strip -S ") + stagingDir + "Polyphase.macho";
    SYS_Exec(stripCmd.c_str());
#endif

    // Compile shaders
#if PLATFORM_WINDOWS
    SYS_Exec("cd Engine/Shaders/GLSL && \"./compile.bat\"");
    std::string shadersCmd = "cd " + stagingDir + "/Engine/Shaders/GLSL && \"./compile.bat\"";
#else
    std::string shadersCmd = "cd " + stagingDir + "/Engine/Shaders/GLSL && \"./compile.sh\"";
#endif
    SYS_Exec(shadersCmd.c_str());

    // Remove git submodules
    std::string rmBulletSubmodule = std::string("rm -rf ") + stagingDir + "/External/bullet3";
    SYS_Exec(rmBulletSubmodule.c_str());
    std::string rmAssimpSubmodule = std::string("rm -rf ") + stagingDir + "/External/assimp";
    SYS_Exec(rmAssimpSubmodule.c_str());

    // Delete all dot files
    std::string deleteGitCmd = std::string("find ") + stagingDir + " -name '.*' -exec rm -rf \"{}\" \\;";
    SYS_Exec(deleteGitCmd.c_str());
}

void ActionManager::OnSelectedNodeChanged()
{
    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr)
    {
        hookMgr->FireOnSelectionChanged();
    }
}

Node* ActionManager::SpawnNode(TypeId nodeType, Node* parent)
{
    if (parent && parent->IsSceneLinked())
    {
        LogWarning("Cannot add child to scene-linked node. Unlink the scene first.");
        return nullptr;
    }

    Node* spawnedNode = EXE_SpawnNode(nodeType);

    OCT_ASSERT(spawnedNode != nullptr);
    if (spawnedNode != nullptr)
    {
        parent = parent ? parent : GetWorld(0)->GetRootNode();
        if (parent != nullptr)
        {
            parent->AddChild(spawnedNode);
        }
        else
        {
            GetWorld(0)->SetRootNode(spawnedNode);
        }

        GetEditorState()->SetSelectedNode(spawnedNode);
    }

    return spawnedNode;
}

Node* ActionManager::SpawnNode(TypeId nodeType, glm::vec3 position)
{
    Node* node = SpawnNode(nodeType, nullptr);
    Node3D* node3d = node ? node->As<Node3D>() : nullptr;

    if (node3d)
    {
        node3d->SetWorldPosition(position);
    }

    return node;
}

static void ConfigureSkyboxNode(StaticMesh3D* skyNode, Material* srcMaterial = nullptr)
{
    StaticMesh* mesh = (StaticMesh*)LoadAsset("SM_Sphere");
    skyNode->SetStaticMesh(mesh);

    // Caller-provided material wins (e.g. user had a material selected when invoking the
    // BASIC_SKYBOX_TEXTURED menu). Otherwise apply the bundled engine default that already
    // has the skybox render properties baked in.
    Material* skyMat = srcMaterial;
    if (skyMat == nullptr)
    {
        skyMat = (Material*)LoadAsset("M_SkyboxDay");
    }
    if (skyMat != nullptr)
    {
        skyNode->SetMaterialOverride(skyMat);

        // Enable fog so the sky receives horizon fog (see WriteMaterialLiteUniformData /
        // ApplyFogSky). The sky is detected by its render state, so this is all that's needed.
        if (skyMat->IsLite())
            static_cast<MaterialLite*>(skyMat)->SetApplyFog(true);
        else if (skyMat->IsBase())
            static_cast<MaterialBase*>(skyMat)->SetApplyFog(true);
    }

    skyNode->EnableCollision(false);
    skyNode->EnableOverlaps(false);
    skyNode->EnablePhysics(false);
    skyNode->EnableCastShadows(false);
    skyNode->EnableReceiveShadows(false);
    skyNode->EnableReceiveSimpleShadows(false);
    skyNode->SetScale(glm::vec3(500.0f));
    skyNode->SetTargetScreen(0xFF);
}

Node* ActionManager::SpawnBasicNode(const std::string& name, Node* parent, Asset* srcAsset, bool setWorldPos, glm::vec3 worldPos)
{
    Node* spawnedNode = nullptr;

    if (parent && parent->IsSceneLinked())
    {
        LogWarning("Cannot add child to scene-linked node. Unlink the scene first.");
        return nullptr;
    }

    if (srcAsset == nullptr)
    {
        srcAsset = GetEditorState()->GetSelectedAsset();
    }

    if (name == BASIC_STATIC_MESH)
    {
        StaticMesh3D* meshNode = EXE_SpawnNode(StaticMesh3D::GetStaticType())->As<StaticMesh3D>();

        StaticMesh* mesh = (StaticMesh*) LoadAsset("SM_Cube");

        if (srcAsset != nullptr &&
            srcAsset->GetType() == StaticMesh::GetStaticType())
        {
            mesh = static_cast<StaticMesh*>(srcAsset);
            meshNode->SetName(mesh->GetName());
        }

        // When spawned by the editor, static meshes have collision enabled on colgroup1
        meshNode->SetStaticMesh(mesh);
        meshNode->EnableOverlaps(false);
        meshNode->EnableCollision(true);
        meshNode->EnablePhysics(false);
        meshNode->SetCollisionGroup(ColGroup1);
        meshNode->SetCollisionMask(~ColGroup1);
        meshNode->SetBakeLighting(true);

        spawnedNode = meshNode;
    }
    else if (name == BASIC_POINT_LIGHT)
    {
        // Spawn point light actor
        PointLight3D* pointLight = EXE_SpawnNode(PointLight3D::GetStaticType())->As<PointLight3D>();

        pointLight->SetColor(glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
        pointLight->SetRadius(10.0f);
        pointLight->SetLightingDomain(LightingDomain::All);
        
        spawnedNode = pointLight;
    }
    else if (name == BASIC_SPOT_LIGHT)
    {
        // Spawn spot light actor
        SpotLight3D* spotLight = EXE_SpawnNode(SpotLight3D::GetStaticType())->As<SpotLight3D>();

        spotLight->SetColor(glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
        spotLight->SetRadius(10.0f);
        spotLight->SetLightingDomain(LightingDomain::All);

        spawnedNode = spotLight;
    }
    else if (name == BASIC_NODE_3D)
    {
        spawnedNode = EXE_SpawnNode(Node3D::GetStaticType())->As<Node3D>();
    }
    else if (name == BASIC_DIRECTIONAL_LIGHT)
    {
        DirectionalLight3D* dirLight = EXE_SpawnNode(DirectionalLight3D::GetStaticType())->As<DirectionalLight3D>();
        dirLight->SetLightingDomain(LightingDomain::All);

        spawnedNode = dirLight;
    }
    else if (name == BASIC_SKELETAL_MESH)
    {
        SkeletalMesh3D* skNode = EXE_SpawnNode(SkeletalMesh3D::GetStaticType())->As<SkeletalMesh3D>();

        SkeletalMesh* mesh = LoadAsset<SkeletalMesh>("SK_EighthNote");

        if (srcAsset != nullptr &&
            srcAsset->GetType() == SkeletalMesh::GetStaticType())
        {
            mesh = static_cast<SkeletalMesh*>(srcAsset);

            // Spawn skeletal mesh actor.
            skNode->SetSkeletalMesh(mesh);
        }

        spawnedNode = skNode;
    }
    else if (name == BASIC_BOX)
    {
        spawnedNode = EXE_SpawnNode(Box3D::GetStaticType())->As<Box3D>();
    }
    else if (name == BASIC_NAV_MESH)
    {
        spawnedNode = EXE_SpawnNode(NavMesh3D::GetStaticType())->As<NavMesh3D>();
    }
    else if (name == BASIC_SPHERE)
    {
        spawnedNode = EXE_SpawnNode(Sphere3D::GetStaticType())->As<Sphere3D>();
    }
    else if (name == BASIC_CAPSULE)
    {
        spawnedNode = EXE_SpawnNode(Capsule3D::GetStaticType())->As<Capsule3D>();
    }
    else if (name == BASIC_PARTICLE)
    {
        ParticleSystem* particleSystem = (ParticleSystem*) LoadAsset("P_DefaultParticle");

        if (srcAsset != nullptr &&
            srcAsset->GetType() == ParticleSystem::GetStaticType())
        {
            particleSystem = static_cast<ParticleSystem*>(srcAsset);
        }

        // Spawn a Particle actor
        Particle3D* particleNode = EXE_SpawnNode(Particle3D::GetStaticType())->As<Particle3D>();
        particleNode->SetParticleSystem(particleSystem);

        spawnedNode = particleNode;
    }
    else if (name == BASIC_AUDIO)
    {
        // TODO: Add a default sound in Engine assets
        SoundWave* soundWave = nullptr;

        if (srcAsset != nullptr &&
            srcAsset->GetType() == SoundWave::GetStaticType())
        {
            soundWave = static_cast<SoundWave*>(srcAsset);
        }

        // Spawn an Audio actor
        Audio3D* audioNode = EXE_SpawnNode(Audio3D::GetStaticType())->As<Audio3D>();
        audioNode->SetSoundWave(soundWave);
        audioNode->SetLoop(true);
        audioNode->SetAutoPlay(true);

        spawnedNode = audioNode;
    }
    else if (name == BASIC_SCENE)
    {
        Scene* scene = nullptr;

        if (srcAsset != nullptr &&
            srcAsset->GetType() == Scene::GetStaticType())
        {
            scene = static_cast<Scene*>(srcAsset);
        }

        if (scene != nullptr)
        {
            spawnedNode = EXE_SpawnNode(scene);
        }
    }
    else if (name == BASIC_CAMERA)
    {
        spawnedNode = EXE_SpawnNode(Camera3D::GetStaticType())->As<Camera3D>();
    }
    else if (name == BASIC_TEXT_MESH)
    {
        spawnedNode = EXE_SpawnNode(TextMesh3D::GetStaticType())->As<TextMesh3D>();
    }
    else if (name == BASIC_INSTANCED_MESH)
    {
        InstancedMesh3D* instMeshNode = EXE_SpawnNode(InstancedMesh3D::GetStaticType())->As<InstancedMesh3D>();
        spawnedNode = instMeshNode;

        StaticMesh* mesh = (StaticMesh*)LoadAsset("SM_Cube");

        if (srcAsset != nullptr &&
            srcAsset->GetType() == StaticMesh::GetStaticType())
        {
            mesh = static_cast<StaticMesh*>(srcAsset);
            instMeshNode->SetName(mesh->GetName());
        }

        instMeshNode->SetStaticMesh(mesh);
        instMeshNode->EnableOverlaps(false);
        instMeshNode->EnableCollision(false);
        instMeshNode->EnablePhysics(false);
        instMeshNode->SetCollisionGroup(ColGroup1);
        instMeshNode->SetCollisionMask(~ColGroup1);
        instMeshNode->AddInstanceData(MeshInstanceData());
    }
    else if (name == BASIC_SKYBOX_TEXTURED || name == BASIC_SKYBOX_VERTEX_COLOR)
    {
        Skybox3D* skyNode = EXE_SpawnNode(Skybox3D::GetStaticType())->As<Skybox3D>();
        skyNode->SetName("Skybox");

        Material* srcMat = (srcAsset != nullptr && srcAsset->Is(Material::ClassRuntimeId()))
            ? static_cast<Material*>(srcAsset) : nullptr;
        ConfigureSkyboxNode(skyNode, srcMat);

        spawnedNode = skyNode;
    }
    else if (name == BASIC_SPLINE)
    {
        spawnedNode = EXE_SpawnNode(Spline3D::GetStaticType())->As<Spline3D>();
    }
    else if (name == BASIC_TERRAIN)
    {
        Terrain3D* terrainNode = EXE_SpawnNode(Terrain3D::GetStaticType())->As<Terrain3D>();
        terrainNode->SetName("Terrain");
        terrainNode->EnableCollision(true);
        terrainNode->EnableOverlaps(false);
        terrainNode->EnablePhysics(false);
        terrainNode->SetCollisionGroup(ColGroup1);
        terrainNode->SetCollisionMask(~ColGroup1);

        // Prompt user for save location — creates _BakedMap and _Heightmap companion files
        std::string savePath = SYS_SaveFileDialog();
        if (!savePath.empty())
        {
            std::replace(savePath.begin(), savePath.end(), '\\', '/');

            // Strip extension if user typed one
            std::string basePath = savePath;
            size_t dotPos = basePath.rfind('.');
            size_t slashPos = basePath.rfind('/');
            if (dotPos != std::string::npos && (slashPos == std::string::npos || dotPos > slashPos))
                basePath = basePath.substr(0, dotPos);

            std::string baseName = Asset::GetNameFromPath(basePath);
            terrainNode->SetName(baseName);

            // Enable atlas + material slots for the companion files
            terrainNode->mUseMaterialSlots = true;
            terrainNode->mEnableAtlasTexturing = true;
            terrainNode->mBakeSplatmap = true;

            // Save heightmap (flat by default)
            terrainNode->BakeAndSaveHeightmap(basePath + "_Heightmap.oct");

            // Save default splatmap (white — user assigns atlas and rebakes later)
            terrainNode->BakeAndSaveMap(basePath + "_Splatmap.oct");
        }

        spawnedNode = terrainNode;
    }

    if (spawnedNode != nullptr)
    {
        parent = parent ? parent : GetWorld(0)->GetRootNode();
        if (parent != nullptr)
        {
            parent->AddChild(spawnedNode);
        }
        else
        {
            GetWorld(0)->SetRootNode(spawnedNode);
        }

        GetEditorState()->SetSelectedNode(spawnedNode);

        Node3D* node3d = spawnedNode ? spawnedNode->As<Node3D>() : nullptr;

        if (setWorldPos && node3d)
        {
            node3d->SetWorldPosition(worldPos);
        }
    }
    else
    {
        LogError("Failed to spawn basic actor: %s", name.c_str());
    }

    return spawnedNode;
}

void ActionManager::ExecuteAction(Action* action)
{
    OCT_ASSERT(std::find(mActionHistory.begin(), mActionHistory.end(), action) == mActionHistory.end());
    OCT_ASSERT(std::find(mActionFuture.begin(), mActionFuture.end(), action) == mActionFuture.end());

    // Inside an open plugin group: execute immediately, accumulate as a child,
    // and DON'T push to mActionHistory — the group will push once on EndGroup.
    // The `action != mOpenGroup` guard lets EndActionGroup recurse here to
    // commit the group itself onto the history.
    if (mOpenGroup && action != mOpenGroup)
    {
        action->Execute();
        mOpenGroup->Add(action);
        return;
    }

    action->Execute();

    // Limit max number of history?
    const uint32_t MaxActionHistoryCount = 100;
    if (mActionHistory.size() >= MaxActionHistoryCount)
    {
        delete mActionHistory.front();
        mActionHistory.erase(mActionHistory.begin());
    }

    mActionHistory.push_back(action);
    ClearActionFuture();
}

void ActionManager::BeginActionGroup(const char* name)
{
    if (mGroupDepth == 0)
    {
        mOpenGroup = new ActionGroup(name);
    }
    ++mGroupDepth;
}

void ActionManager::EndActionGroup()
{
    if (mGroupDepth == 0) return;
    --mGroupDepth;
    if (mGroupDepth != 0) return;

    ActionGroup* g = mOpenGroup;
    mOpenGroup = nullptr;
    if (!g) return;

    if (g->IsEmpty())
    {
        delete g;
        return;
    }

    // Group already executed its children inline via the open-group branch
    // in ExecuteAction. Push the group onto history without re-executing.
    const uint32_t MaxActionHistoryCount = 100;
    if (mActionHistory.size() >= MaxActionHistoryCount)
    {
        delete mActionHistory.front();
        mActionHistory.erase(mActionHistory.begin());
    }
    mActionHistory.push_back(g);
    ClearActionFuture();
}

static bool ActionContainsPluginTag(Action* action, const std::string& tag)
{
    if (PluginAction* pa = dynamic_cast<PluginAction*>(action))
    {
        return pa->GetPluginTag() == tag;
    }
    if (ActionGroup* g = dynamic_cast<ActionGroup*>(action))
    {
        for (Action* child : g->GetChildren())
        {
            if (ActionContainsPluginTag(child, tag))
                return true;
        }
    }
    return false;
}

void ActionManager::PurgePluginActions(const std::string& pluginTag)
{
    if (pluginTag.empty()) return;

    auto purgeFrom = [&](std::vector<Action*>& stack)
    {
        for (auto it = stack.begin(); it != stack.end();)
        {
            if (ActionContainsPluginTag(*it, pluginTag))
            {
                delete *it;
                it = stack.erase(it);
            }
            else
            {
                ++it;
            }
        }
    };

    purgeFrom(mActionHistory);
    purgeFrom(mActionFuture);

    // And the histories parked on the scene tabs that are not in front.
    for (EditScene& editScene : GetEditorState()->mEditScenes)
    {
        purgeFrom(editScene.mUndoHistory);
        purgeFrom(editScene.mUndoFuture);
    }

    // Drop an in-flight group if it's accumulating actions for this plugin.
    // Safer to discard the partial group than to leak children pointing into
    // a DLL that's about to be FreeLibrary'd.
    if (mOpenGroup && ActionContainsPluginTag(mOpenGroup, pluginTag))
    {
        delete mOpenGroup;
        mOpenGroup = nullptr;
        mGroupDepth = 0;
    }
}

void ActionManager::Undo()
{
    if (!IsPlaying() &&
        mActionHistory.size() > 0 &&
        !ImGui::GetIO().WantTextInput)
    {
        Action* action = mActionHistory.back();
        mActionHistory.pop_back();

        LogDebug("Undo %s", action->GetName());
        action->Reverse();

        mActionFuture.push_back(action);

        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnUndoRedo();
    }
}

void ActionManager::Redo()
{
    if (!IsPlaying() &&
        mActionFuture.size() > 0 &&
        !ImGui::GetIO().WantTextInput)
    {
        Action* action = mActionFuture.back();
        mActionFuture.pop_back();

        LogDebug("Redo %s", action->GetName());
        action->Execute();

        mActionHistory.push_back(action);

        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnUndoRedo();
    }
}

void ActionManager::EXE_EditProperty(void* owner, PropertyOwnerType ownerType, const std::string& name, uint32_t index, Datum newValue)
{
    ActionEditProperty* action = new ActionEditProperty(owner, ownerType, name, index, newValue);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_EditPropertyOnSelection(void* owner, PropertyOwnerType ownerType, const std::string& name, uint32_t index, Datum newValue)
{
    // Fan-out only applies when the inspected target is a Node that's part of
    // a multi-selection. Asset / Global properties always go single-target.
    EditorState* es = GetEditorState();
    Node* ownerNode = (ownerType == PropertyOwnerType::Node) ? (Node*)owner : nullptr;
    const bool fanOut =
        ownerNode != nullptr &&
        es != nullptr &&
        es->GetSelectedNodes().size() > 1 &&
        es->IsNodeSelected(ownerNode);

    if (!fanOut)
    {
        ActionEditProperty* action = new ActionEditProperty(owner, ownerType, name, index, newValue);
        ActionManager::Get()->ExecuteAction(action);
        return;
    }

    // Resolve the source property's DatumType from the inspected owner itself.
    // Using `newValue.GetType()` isn't safe because some Datum value constructors
    // collapse equivalent types (e.g. enum-backed-as-Byte). If the owner happens
    // not to expose the property, fall back to single-target — the widget that
    // produced this edit shouldn't have rendered without it, so this is just a
    // safety net.
    DatumType sourceType = DatumType::Count;
    {
        std::vector<Property> ownerProps;
        ownerNode->GatherProperties(ownerProps);
        for (const Property& p : ownerProps)
        {
            if (p.mName == name)
            {
                sourceType = p.GetType();
                break;
            }
        }
    }

    if (sourceType == DatumType::Count)
    {
        ActionEditProperty* action = new ActionEditProperty(owner, ownerType, name, index, newValue);
        ActionManager::Get()->ExecuteAction(action);
        return;
    }

    std::vector<void*> owners;
    owners.reserve(es->GetSelectedNodes().size());
    for (Node* n : es->GetSelectedNodes())
    {
        if (n != nullptr)
        {
            owners.push_back((void*)n);
        }
    }

    ActionEditProperties* action = new ActionEditProperties(owners, ownerType, name, index, newValue, sourceType);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_EditTransform(Node3D* transComp, const glm::mat4& transform)
{
    std::vector<Node3D*> transComps;
    transComps.push_back(transComp);

    std::vector<glm::mat4> transforms;
    transforms.push_back(transform);

    ActionEditTransforms* action = new ActionEditTransforms(transComps, transforms);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_EditTransforms(const std::vector<Node3D*>& transComps, const std::vector<glm::mat4>& newTransforms)
{
    ActionEditTransforms* action = new ActionEditTransforms(transComps, newTransforms);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_EditWidgetTransforms(const std::vector<Widget*>& widgets, const std::vector<WidgetTransformData>& newTransforms)
{
    ActionEditWidgetTransforms* action = new ActionEditWidgetTransforms(widgets, newTransforms);
    ActionManager::Get()->ExecuteAction(action);
}

Node* ActionManager::EXE_SpawnNode(TypeId srcType)
{
    std::vector<TypeId> srcTypes;
    srcTypes.push_back(srcType);

    GetEditorState()->EnsureActiveScene();

    ActionSpawnNodes* action = new ActionSpawnNodes(srcTypes);
    ActionManager::Get()->ExecuteAction(action);

    OCT_ASSERT(action->GetNodes().size() == 1);
    Node* retNode = action->GetNodes()[0].Get();
    return retNode;
}

Node* ActionManager::EXE_SpawnNode(const char* srcTypeName)
{
    // Reject unknown type names up front. Without this guard the type-name would
    // reach ActionSpawnNodes::Execute, Node::Construct would return null, and the
    // OCT_ASSERT there would crash the editor -- which is fatal for the REST
    // controller path (an unloaded addon type, e.g. WorldStreamSector3D when its
    // addon isn't installed in the project, would take down the whole editor
    // instead of returning a clean error to the caller).
    if (srcTypeName == nullptr || Node::FindFactory(srcTypeName) == nullptr)
    {
        LogError("EXE_SpawnNode: unknown node type '%s' (is its addon loaded?)",
                 srcTypeName ? srcTypeName : "(null)");
        return nullptr;
    }

    std::vector<const char*> srcTypeNames;
    srcTypeNames.push_back(srcTypeName);

    GetEditorState()->EnsureActiveScene();

    ActionSpawnNodes* action = new ActionSpawnNodes(srcTypeNames);
    ActionManager::Get()->ExecuteAction(action);

    if (action->GetNodes().size() != 1)
    {
        LogError("EXE_SpawnNode: failed to construct node of type '%s'", srcTypeName);
        return nullptr;
    }
    Node* retNode = action->GetNodes()[0].Get();
	retNode->SetName(srcTypeName);
    return retNode;
}

Node* ActionManager::EXE_SpawnNode(Scene* srcScene)
{
    std::vector<SceneRef> srcScenes;
    srcScenes.push_back(srcScene);

    GetEditorState()->EnsureActiveScene();

    ActionSpawnNodes* action = new ActionSpawnNodes(srcScenes);
    ActionManager::Get()->ExecuteAction(action);

    // An empty scene has nothing to place.
    return action->GetNodes().empty() ? nullptr : action->GetNodes()[0].Get();
}

Node* ActionManager::EXE_SpawnNode(Node* srcNode)
{
    if (srcNode->IsSceneLinkedChild())
    {
        LogError(SUB_SCENE_HIER_WARN_TEXT);
        return nullptr;
    }

    std::vector<Node*> srcNodes;
    srcNodes.push_back(srcNode);

    GetEditorState()->EnsureActiveScene();

    ActionSpawnNodes* action = new ActionSpawnNodes(srcNodes);
    ActionManager::Get()->ExecuteAction(action);

    OCT_ASSERT(action->GetNodes().size() == 1);
    Node* retNode = action->GetNodes()[0].Get();
    return retNode;
}

void ActionManager::EXE_DeleteNode(Node* node)
{
    if (node->IsSceneLinkedChild())
    {
        LogError(SUB_SCENE_HIER_WARN_TEXT);
        return;
    }

    std::vector<Node*> nodes;
    nodes.push_back(node);

    ActionDeleteNodes* action = new ActionDeleteNodes(nodes);
    ActionManager::Get()->ExecuteAction(action);
}

std::vector<Node*> ActionManager::EXE_SpawnNodes(const std::vector<Node*>& srcNodes)
{
    OCT_ASSERT(srcNodes.size() > 0);
    std::vector<Node*> retNodes;

    std::vector<Node*> trimmedSrcNodes = srcNodes;
    RemoveRedundantDescendants(trimmedSrcNodes);

    for (auto node : trimmedSrcNodes)
    {
        if (node->IsSceneLinkedChild())
        {
            LogError(SUB_SCENE_HIER_WARN_TEXT);
            return retNodes;
        }
    }

    GetEditorState()->EnsureActiveScene();

    ActionSpawnNodes* action = new ActionSpawnNodes(trimmedSrcNodes);
    ActionManager::Get()->ExecuteAction(action);

    OCT_ASSERT(action->GetNodes().size() > 0);

    retNodes.resize(action->GetNodes().size());

    for (uint32_t i = 0; i < retNodes.size(); ++i)
    {
        retNodes[i] = action->GetNodes()[i].Get();
    }

    return retNodes;
}

void ActionManager::EXE_DeleteNodes(const std::vector<Node*>& nodes)
{
    std::vector<Node*> trimmedNodes = nodes;
    RemoveRedundantDescendants(trimmedNodes);

    for (auto node : trimmedNodes)
    {
        if (node == nullptr)
        {
            LogError("Delete Node: Invalid node(s)");
            return;
        }

        if (node->IsSceneLinkedChild())
        {
            LogError(SUB_SCENE_HIER_WARN_TEXT);
            return;
        }
    }

    ActionDeleteNodes* action = new ActionDeleteNodes(trimmedNodes);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_AttachNode(Node* node, Node* newParent, int32_t childIndex, int32_t boneIndex, const char* socketName)
{
    if (node->IsSceneLinkedChild() || newParent->IsSceneLinkedChild())
    {
        LogError(SUB_SCENE_HIER_WARN_TEXT);
        return;
    }

    // Adding a child to an instance used to break its link to the scene without a
    // word, and undo did not bring the link back. Unlinking is a deliberate step.
    if (newParent->IsSceneLinked() && node->GetParent() != newParent)
    {
        LogWarning("Can't add '%s' under '%s': it is a linked scene. Unlink the scene first.",
                   node->GetName().c_str(), newParent->GetName().c_str());
        if (!IsHeadless())
        {
            EditorShowAlert("Linked Scene",
                "This node is an instance of a scene, so children can't be added to it here.\n\n"
                "Open the scene to change its contents, or choose Unlink Scene to turn this instance into ordinary nodes.");
        }
        return;
    }

    ActionAttachNode* action = new ActionAttachNode(node, newParent, childIndex, boneIndex, socketName);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetRootNode(Node* newRoot)
{
    if (newRoot->IsSceneLinkedChild())
    {
        LogError(SUB_SCENE_HIER_WARN_TEXT);
        return;
    }

    ActionSetRootNode* action = new ActionSetRootNode(newRoot);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetWorldRotation(Node3D* comp, glm::quat rot)
{
    ActionSetWorldRotation* action = new ActionSetWorldRotation(comp, rot);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetWorldPosition(Node3D* comp, glm::vec3 pos)
{
    ActionSetWorldPosition* action = new ActionSetWorldPosition(comp, pos);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetWorldScale(Node3D* comp, glm::vec3 scale)
{
    ActionSetWorldScale* action = new ActionSetWorldScale(comp, scale);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_UnlinkScene(Node* node)
{
    if (node->IsSceneLinked())
    {
        ActionUnlinkScene* action = new ActionUnlinkScene(node);
        ActionManager::Get()->ExecuteAction(action);
    }
}

void ActionManager::EXE_ResetScene(Node* node)
{
    if (node->IsSceneLinked() && node->GetScene() != nullptr)
    {
        ActionResetScene* action = new ActionResetScene(node);
        ActionManager::Get()->ExecuteAction(action);
    }
}

void ActionManager::EXE_SetInstanceColors(const std::vector<ActionSetInstanceColorsData>& data)
{
    ActionSetInstanceColors* action = new ActionSetInstanceColors(data);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetVoxels(Voxel3D* voxel, const std::vector<VoxelChange>& changes)
{
    ActionSetVoxels* action = new ActionSetVoxels(voxel, changes);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_SetInstanceData(InstancedMesh3D* instMesh, int32_t startIndex, const std::vector<MeshInstanceData>& data)
{
    ActionSetInstanceData* action = new ActionSetInstanceData(instMesh, startIndex, data);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::ClearActionHistory()
{
    for (uint32_t i = 0; i < mActionHistory.size(); ++i)
    {
        delete mActionHistory[i];
        mActionHistory[i] = nullptr;
    }

    mActionHistory.clear();
}

void ActionManager::ClearActionFuture()
{
    for (uint32_t i = 0; i < mActionFuture.size(); ++i)
    {
        delete mActionFuture[i];
        mActionFuture[i] = nullptr;
    }

    mActionFuture.clear();
}

void ActionManager::ResetUndoRedo()
{
    ClearActionHistory();
    ClearActionFuture();

    for (int32_t i = (int32_t)mExiledNodes.size() - 1; i >= 0; --i)
    {
        mExiledNodes[i]->Destroy();
        mExiledNodes.erase(mExiledNodes.begin() + i);
    }

    // Clear property inspection history also.
    GetEditorState()->ClearInspectHistory();
}

void ActionManager::StashUndoRedo(EditScene& editScene)
{
    DiscardStashedUndoRedo(editScene);
    editScene.mUndoHistory.swap(mActionHistory);
    editScene.mUndoFuture.swap(mActionFuture);
    editScene.mUndoExiledNodes.swap(mExiledNodes);
}

void ActionManager::RestoreUndoRedo(EditScene& editScene)
{
    OCT_ASSERT(mActionHistory.empty() && mActionFuture.empty() && mExiledNodes.empty());
    mActionHistory.swap(editScene.mUndoHistory);
    mActionFuture.swap(editScene.mUndoFuture);
    mExiledNodes.swap(editScene.mUndoExiledNodes);
}

void ActionManager::DiscardStashedUndoRedo(EditScene& editScene)
{
    for (Action* action : editScene.mUndoHistory)
        delete action;
    for (Action* action : editScene.mUndoFuture)
        delete action;
    editScene.mUndoHistory.clear();
    editScene.mUndoFuture.clear();

    for (int32_t i = (int32_t)editScene.mUndoExiledNodes.size() - 1; i >= 0; --i)
    {
        editScene.mUndoExiledNodes[i]->Destroy();
    }
    editScene.mUndoExiledNodes.clear();
}

void ActionManager::UndoRedoTo(int32_t historyCount)
{
    historyCount = glm::clamp(historyCount, 0, (int32_t)(mActionHistory.size() + mActionFuture.size()));
    while ((int32_t)mActionHistory.size() > historyCount)
    {
        size_t before = mActionHistory.size();
        Undo();
        if (mActionHistory.size() == before)
            break;
    }
    while ((int32_t)mActionHistory.size() < historyCount)
    {
        size_t before = mActionHistory.size();
        Redo();
        if (mActionHistory.size() == before)
            break;
    }
}

void ActionManager::ExileNode(NodePtr node)
{
    OCT_ASSERT(std::find(mExiledNodes.begin(), mExiledNodes.end(), node) == mExiledNodes.end());
    OCT_ASSERT(node->GetParent() == nullptr);

    mExiledNodes.push_back(node);

    if (GetEditorState()->IsNodeSelected(node.Get()))
    {
        GetEditorState()->SetSelectedNode(nullptr);
    }

    if (GetEditorState()->GetInspectedObject() == node.Get())
    {
        GetEditorState()->InspectObject(nullptr, true);
    }
}

void ActionManager::RestoreExiledNode(NodePtr node)
{
    bool restored = false;

    for (uint32_t i = 0; i < mExiledNodes.size(); ++i)
    {
        if (mExiledNodes[i] == node)
        {
            mExiledNodes.erase(mExiledNodes.begin() + i);
            restored = true;
            break;
        }
    }

    OCT_ASSERT(restored);
}

void CpyFile(const std::string& srcFile, const std::string& dstFile)
{
	SYS_CopyFile(srcFile.c_str(), dstFile.c_str());
    //SYS_Exec((std::string("cp ") + srcFile + " " + dstFile).c_str());
}

void CpyDir(const std::string& srcFile, const std::string& dstFile)
{
	SYS_CopyDirectory(srcFile.c_str(), dstFile.c_str());
    //SYS_Exec((std::string("cp -r ") + srcFile + " " + dstFile).c_str());
}

void CopyFileAndReplaceString(const std::string& srcFile, const std::string& dstFile, const std::string& srcString, const std::string& dstString)
{
    CpyFile(srcFile, dstFile);
    ReplaceStringInFile(dstFile, srcString, dstString);
}

void CpyDirWithExclusions(const std::string& srcDir, const std::string& dstDir, const std::vector<std::string> exclusions)
{
    DirEntry dirEntry;
    std::string fullPath = SYS_GetAbsolutePath(srcDir);
    SYS_OpenDirectory(fullPath, dirEntry);

    // Create dir if it doesn't exist.
    CreateDir(dstDir.c_str());

    std::vector<std::string> subDirs;

    while (dirEntry.mValid)
    {
        std::string fileName = dirEntry.mFilename;
        if (std::find(exclusions.begin(), exclusions.end(), fileName) == exclusions.end())
        {
            if (dirEntry.mDirectory)
            {
                if (fileName != "." && fileName != "..")
                {
                    subDirs.push_back(fileName);
                }
            }
            else
            {
                CpyFile(srcDir + fileName, dstDir + fileName);
            }
        }

        SYS_IterateDirectory(dirEntry);
    }

    SYS_CloseDirectory(dirEntry);

    for (uint32_t i = 0; i < subDirs.size(); ++i)
    {
        CpyDirWithExclusions(srcDir + subDirs[i] + "/", dstDir + subDirs[i] + "/", exclusions);
    }
}

static void CreateConfigIni(const std::string& projDir, const std::string projName)
{
    // Write out an Engine.ini file which is used by Standalone game exe.
    FILE* engineIni = fopen(std::string(projDir + "Config.ini").c_str(), "w");
    if (engineIni != nullptr)
    {
        fprintf(engineIni, "project=%s", projName.c_str());

        fclose(engineIni);
        engineIni = nullptr;
    }
}

static void CreateAndSaveDefaultScene(const std::string& scenePath, const std::string& sceneName = "SC_Default")
{
    // Create a root Node3D using proper construction
    NodePtr root = Node::Construct(Node3D::GetStaticType());
    root->SetName((sceneName +"_Root").c_str());

    NodePtr camera = Node::Construct(Camera3D::GetStaticType());
    camera->SetName("Camera");
    camera->As<Camera3D>()->SetPosition(glm::vec3(0.0f, 0.0f, 10.0f));
    root->AddChild(camera.Get());

    NodePtr skybox = Node::Construct(Skybox3D::GetStaticType());
    skybox->SetName("Skybox");
    ConfigureSkyboxNode(skybox->As<Skybox3D>());
    root->AddChild(skybox.Get());

    NodePtr dirLight = Node::Construct(DirectionalLight3D::GetStaticType());
    dirLight->SetName("DirectionalLight");
    dirLight->As<DirectionalLight3D>()->SetLightingDomain(LightingDomain::All);
    dirLight->As<DirectionalLight3D>()->SetRotation(glm::vec3(-45.0f, 30.0f, 0.0f));
    root->AddChild(dirLight.Get());

    NodePtr uiCanvas = Node::Construct(Canvas::GetStaticType());
    uiCanvas->SetName("Canvas_UI");
    root->AddChild(uiCanvas.Get());

    Scene scene;
    scene.Create();
    scene.SetName(sceneName);
    scene.Capture(root.Get());

    scene.SaveFile(scenePath.c_str(), Platform::Count);

}

void ActionManager::CreateNewProject(const char* folderPath, bool cpp, const char* defaultSceneName)
{
    std::string folderPathStr = folderPath ? folderPath : "";

    if (folderPathStr == "")
    {
        folderPathStr = SYS_SelectFolderDialog();
    }

    if (folderPathStr != "")
    {
        std::string newProjDir = folderPathStr;
        std::replace(newProjDir.begin(), newProjDir.end(), '\\', '/');

        // Remove trailing slash
        if (newProjDir.size() > 0 && newProjDir.back() == '/')
        {
            newProjDir.pop_back();
        }

        std::string newProjName = newProjDir;
        size_t slashLoc = newProjName.find_last_of('/');
        if (slashLoc != std::string::npos)
        {
            newProjName = newProjName.substr(slashLoc + 1);
        }

        LogDebug("CreateNewProject: %s @ %s", newProjName.c_str(), newProjDir.c_str());
        {
            if (!DoesDirExist(newProjDir.c_str()))
            {
                LogDebug("The specified folder was not found, it will now be created @ %s",newProjDir.c_str());
                CreateDirectoryRecursive(newProjDir);
            }
        }

        newProjDir += "/";

        // Now that we have the folder, we need to populate it with an Assets and Scripts folder
        std::string assetsFolder = newProjDir + "Assets";
        std::string scriptsFolder = newProjDir + "Scripts";
        CreateDirectoryRecursive(assetsFolder);
        CreateDirectoryRecursive(scriptsFolder);

        // Also we need to create an octp so that user can open the project with Ctrl+P
        std::string projectFile = newProjDir + newProjName.c_str() + ".octp";
        FILE* octpFile = fopen(projectFile.c_str(), "w");
        if (octpFile != nullptr)
        {
            fprintf(octpFile, "name=%s", newProjName.c_str());

            fclose(octpFile);
            octpFile = nullptr;
        }
		std::string subProjFolder = ""; 
        std::string polyphaseDirectory = SYS_GetPolyphasePath();
      
        if (cpp)
        {
            std::string standaloneDir = polyphaseDirectory+ "Standalone/";

            subProjFolder = newProjDir + newProjName.c_str();
            SYS_CreateDirectory(subProjFolder.c_str());
            subProjFolder += "/";
			projectFile = subProjFolder + newProjName.c_str() + ".octp";

            // Copy .octp folder into the subfolder
			SYS_MoveFile((newProjDir + newProjName.c_str() + ".octp").c_str(), (subProjFolder + newProjName + ".octp").c_str());
            //SYS_Exec(("mv " + newProjDir + newProjName.c_str() + ".octp" + " " + subProjFolder + newProjName.c_str() + ".octp").c_str());

            // Create Proj subfolder (Assets and Scripts folders will need to be moved in the subfolder)
			SYS_MoveDirectory(assetsFolder.c_str(), (subProjFolder + "Assets").c_str());
            //SYS_Exec((std::string("mv ") + assetsFolder.c_str() + " " + subProjFolder + "Assets").c_str());
			SYS_MoveDirectory(scriptsFolder.c_str(), (subProjFolder + "Scripts").c_str());
            //SYS_Exec((std::string("mv ") + scriptsFolder.c_str() + " " + subProjFolder + "Scripts").c_str());
            assetsFolder = subProjFolder + "Assets";
            scriptsFolder = subProjFolder + "Scripts";

            // Copy Makefiles and replace "Polyphase"
            CopyFileAndReplaceString(standaloneDir + "Makefile_3DS", subProjFolder + "Makefile_3DS", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Makefile_3DS", "../Engine", "../Polyphase/Engine");
            ReplaceStringInFile(subProjFolder + "Makefile_3DS", "../External", "../Polyphase/External");
            CopyFileAndReplaceString(standaloneDir + "Makefile_GCN", subProjFolder + "Makefile_GCN", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Makefile_GCN", "../Engine", "../Polyphase/Engine");
            ReplaceStringInFile(subProjFolder + "Makefile_GCN", "../External", "../Polyphase/External");
            CopyFileAndReplaceString(standaloneDir + "Makefile_Wii", subProjFolder + "Makefile_Wii", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Makefile_Wii", "../Engine", "../Polyphase/Engine");
            ReplaceStringInFile(subProjFolder + "Makefile_Wii", "../External", "../Polyphase/External");
            CopyFileAndReplaceString(standaloneDir + "Makefile_Linux_Game", subProjFolder + "Makefile_Linux_Game", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Makefile_Linux_Game", "../Engine", "../Polyphase/Engine");
            ReplaceStringInFile(subProjFolder + "Makefile_Linux_Game", "../External", "../Polyphase/External");
            CopyFileAndReplaceString(standaloneDir + "Makefile_Linux_Editor", subProjFolder + "Makefile_Linux_Editor", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Makefile_Linux_Editor", "../Engine", "../Polyphase/Engine");
            ReplaceStringInFile(subProjFolder + "Makefile_Linux_Editor", "../External", "../Polyphase/External");

            // Copy and replace Standalone.vcxproj/filters and replace "Standalone" 
            CopyFileAndReplaceString(standaloneDir + "Standalone.vcxproj", subProjFolder + newProjName + ".vcxproj", "Standlone", newProjName);
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "../", "../Polyphase/");
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "$(SolutionDir)Engine", "$(SolutionDir)Polyphase\\Engine");
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "$(SolutionDir)External", "$(SolutionDir)Polyphase\\External");
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "..\\Engine\\", "..\\Polyphase\\Engine\\");
            ReplaceStringInFile(subProjFolder + newProjName + ".vcxproj", "Standalone.rc", "$(SolutionDir)Polyphase\\Standalone\\Standalone.rc");
            CpyFile(standaloneDir + "Standalone.vcxproj.filters", subProjFolder + newProjName + ".vcxproj.filters");

            // Copy Source folder
            CpyDir(standaloneDir + "Source", subProjFolder + "Source");
            ReplaceStringInFile(subProjFolder + "Source/Main.cpp", "Polyphase", newProjName);
            ReplaceStringInFile(subProjFolder + "Source/Main.cpp", "config.mStandalone = true", "config.mStandalone = false");

            // Copy android files (whatevers in git, exclude .cxx and build)
            CpyDirWithExclusions(standaloneDir + "Android/", subProjFolder + "Android/", { "Build", "build", "Intermediate", ".gradle", ".cxx", ".vs", ".git", "imgui.ini", "assets"});

#if 0
            // Create a symlink to the Polyphase directory
            CreateSymLink(polyphaseDirectory, newProjDir + "Polyphase");
#else
       
            // Copy Engine, External, to Proj folder (EXCLUDE Build and Intermediate folders)
            CpyDirWithExclusions(polyphaseDirectory, newProjDir + "Polyphase/", {"Build", "build", "Intermediate", ".gradle", ".cxx", ".vs", ".git", "imgui.ini"});
#endif

            // Copy Polyphase.sln  - Replace "Standalone" with Proj Name
            CpyFile(standaloneDir + "../Polyphase.sln", newProjDir + newProjName + ".sln");
            ReplaceStringInFile(newProjDir + newProjName + ".sln", "Engine\\Engine.vcxproj", "Polyphase\\Engine\\Engine.vcxproj");
            ReplaceStringInFile(newProjDir + newProjName + ".sln", "External\\", "Polyphase\\External\\");
            ReplaceStringInFile(newProjDir + newProjName + ".sln", "Standalone", newProjName);
            ReplaceStringInFile(newProjDir + newProjName + ".sln", "\"External\", \"External\",", "\"External\", \"Polyphase\\External\",");

            // Copy .vscode folder from Polyphase to SubProjDir
            CpyDir(standaloneDir + "../.vscode", newProjDir + ".vscode");
            ReplaceStringInFile(newProjDir + ".vscode/tasks.json", "Standalone", newProjName);
            ReplaceStringInFile(newProjDir + ".vscode/launch.json", "Standalone", newProjName);
            ReplaceStringInFile(newProjDir + ".vscode/launch.json", "\"name\": \"Polyphase" , "\"name\": \"" + newProjName);

        }

        ResetEngineConfig();
        GetMutableEngineConfig()->mProjectName = newProjName;

        if (cpp) {
            // correct path with subfolder if cpp
            WriteEngineConfig(subProjFolder + "/Config.ini");

        }
        else {
            // correct path with subfolder if cpp
            WriteEngineConfig(newProjDir + +"/Config.ini");
        }

        // Create the Scenes folder and default scene for the new project
        std::string scenesFolder = assetsFolder + "/Scenes/";
        CreateDirectoryRecursive(scenesFolder);
        CreateAndSaveDefaultScene(scenesFolder + std::string(defaultSceneName) + ".oct", defaultSceneName);

        // Finally, open the project
        OpenProject(projectFile.c_str());
    }
}

static std::string ResolveProjectPath(const std::string& inputPath)
{
    if (inputPath.empty())
        return "";

    std::string path = inputPath;
    std::replace(path.begin(), path.end(), '\\', '/');

    // Remove trailing slash
    if (!path.empty() && path.back() == '/')
        path.pop_back();

    std::string directory;
    std::string octpPath;

    if (DoesDirExist(path.c_str()))
    {
        // Input is a directory — derive {dirName}.octp
        directory = path + "/";
        std::string dirName = path;
        size_t slashPos = dirName.find_last_of('/');
        if (slashPos != std::string::npos)
            dirName = dirName.substr(slashPos + 1);

        octpPath = directory + dirName + ".octp";
    }
    else
    {
        // Treat as a file path — extract directory
        size_t dotPos = path.find_last_of('.');
        if (dotPos != std::string::npos && path.substr(dotPos) == ".octp")
        {
            octpPath = path;
            size_t slashPos = path.find_last_of('/');
            directory = (slashPos != std::string::npos) ? path.substr(0, slashPos + 1) : "";
        }
        else
        {
            return "";
        }
    }

    // If .octp already exists, return it
    if (SYS_DoesFileExist(octpPath.c_str(), false))
        return octpPath;

    // .octp missing — check if directory looks like a project
    if (directory.empty())
        return "";

    bool hasAssets = DoesDirExist((directory + "Assets").c_str());
    bool hasScripts = DoesDirExist((directory + "Scripts").c_str());

    if (!hasAssets && !hasScripts)
    {
        LogWarning("Directory does not appear to be a project (no Assets/ or Scripts/): %s", directory.c_str());
        return "";
    }

    // Derive project name from directory
    std::string dirName = directory;
    if (!dirName.empty() && dirName.back() == '/')
        dirName.pop_back();
    size_t slashPos = dirName.find_last_of('/');
    if (slashPos != std::string::npos)
        dirName = dirName.substr(slashPos + 1);

    octpPath = directory + dirName + ".octp";

    // Auto-create the .octp
    LogDebug("Auto-creating missing project file: %s", octpPath.c_str());
    FILE* f = fopen(octpPath.c_str(), "w");
    if (f != nullptr)
    {
        fprintf(f, "name=%s", dirName.c_str());
        fclose(f);
    }
    else
    {
        LogError("Failed to create project file: %s", octpPath.c_str());
        return "";
    }

    // Auto-create Config.ini if missing
    std::string configPath = directory + "Config.ini";
    if (!SYS_DoesFileExist(configPath.c_str(), false))
    {
        LogDebug("Auto-creating missing Config.ini: %s", configPath.c_str());
        FILE* configFile = fopen(configPath.c_str(), "w");
        if (configFile != nullptr)
        {
            fprintf(configFile, "Project=%s\n", dirName.c_str());
            fclose(configFile);
        }
    }

    return octpPath;
}

void ActionManager::OpenProject(const char* path)
{
    std::string pathStr = path ? path : "";

    if (pathStr.empty())
    {
        pathStr = SYS_SelectFolderDialog();
    }

    if (!pathStr.empty())
    {
        pathStr = ResolveProjectPath(pathStr);
    }

    if (!pathStr.empty())
    {
        // Wrap the whole open in a progress modal -- LoadProject below can
        // take many seconds (Purge, ReloadAllNativeAddons, Discover walking
        // thousands of files). Begin pumps the modal twice so it's fully
        // visible before any work starts; LoadProject and DiscoverDirectory
        // call EditorProgress::Step at safe checkpoints so the bar animates.
        // Leaving the current project in the normal way: its recovery copies are done with.
        Autosave::OnProjectClosing();

        std::string label = std::string("Opening: ") + pathStr;
        EditorProgress::Begin("Opening Project", label.c_str());

        // Save and destroy previous PackagingSettings before loading new project
        if (PackagingSettings::Get() != nullptr)
        {
            EditorProgress::SetStatus("Saving previous project settings...");
            PackagingSettings::Get()->SaveSettings();
            PackagingSettings::Destroy();
        }

        LoadProject(pathStr);

        EditorProgress::SetStatus("Initializing editor state...");
        // Handle new project directory
        GetEditorState()->ClearAssetDirHistory();
        GetEditorState()->SetAssetDirectory(AssetManager::Get()->FindProjectDirectory(), true);
        GetEditorState()->SetSelectedAssetStub(nullptr);
        GetEditorState()->mTabCurrentDir[(int)AssetBrowserTab::Addons] = AssetManager::Get()->FindPackagesDirectory();

        // Initialize PackagingSettings for the new project
        EditorProgress::SetStatus("Loading packaging settings...");
        PackagingSettings::Create();
        PackagingSettings::Get()->LoadSettings();

        // Sync Game Preview to the newly loaded project (AppSettings dims,
        // else build target platform, else default). Without this the panel
        // keeps the 640x480 render target lazy-created before the project
        // was loaded even though the combo label reads correctly.
        GetGamePreview()->ApplyProjectDefaults();

        // Load player input actions for the new project
        if (PlayerInputSystem::Get() != nullptr)
        {
            EditorProgress::SetStatus("Loading input actions...");
            PlayerInputSystem::Get()->LoadProjectActions();
        }

        // Check if project needs upgrade to new UUID format
        EditorProgress::SetStatus("Checking project version...");
        CheckProjectNeedsUpgrade();
        // Note: native addons are loaded inside LoadProject() before asset discovery so that
        // addon-provided node types (registered via DEFINE_NODE static initializers) are
        // available when scenes deserialize. Calling ReloadAllNativeAddons again here would
        // re-enter LoadLibrary on the addon DLL, which re-runs its static initializers -
        // those hit a duplicate-class-name assert in Node::RegisterFactory because
        // UnloadNativeAddon doesn't currently remove the DLL's factory pointers from the
        // global factory list. Proper fix belongs in UnloadNativeAddon (strip addon factories
        // before FreeLibrary) but is out of scope here.

        // Write project-local config files that record this editor's
        // engine path so addons inside <project>/Packages/ can build
        // standalone (Visual Studio / cmake) without requiring the user to
        // set POLYPHASE_PATH. MSBuild auto-imports Directory.Build.props
        // walking up from any .vcxproj, so the addon's vcxproj inherits
        // <PolyphasePath> with no edits to the addon. CMake addons include
        // PolyphaseConfig.cmake explicitly via the walk-up search.
        WriteProjectLocalPolyphaseConfig();

        // Fire OnProjectOpen hook
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr)
        {
            EditorProgress::SetStatus("Firing project-open hooks...");
            hookMgr->FireOnProjectOpen(pathStr.c_str());
        }

        // Defensive: re-assert the world root from the active edit scene.
        //
        // LoadProject's tail (Engine.cpp:LoadStartupScene) calls OpenScene to
        // open the project's default scene -- which sets the world's root via
        // OpenEditScene(idx). But that happens *inside* the OpenProject modal
        // sequence: my SetStatus/Pump calls between LoadProject's return and
        // EditorProgress::End render editor frames that read world->GetRootNode().
        // Anything that desyncs world->mRootNode from mEditScenes[mEditSceneIndex]
        // .mRootNode between Pump frames (a stray OnProjectOpen hook, an addon
        // callback, the bake-pass inside Scene::Instantiate touching transient
        // children mid-attach, etc.) leaves the user with a scene tab visible
        // (mEditScenes has the entry) but the hierarchy panel empty
        // (world->GetRootNode() returns null because DrawScenePanel reads from
        // there). Asset-browser reopen worked because it pushed through its own
        // standalone OpenScene modal with no further pumps between SetRootNode
        // and modal end.
        //
        // SetRootNode is no-op if mRootNode already equals the new node, so this
        // is free when nothing's wrong and corrective when it is.
        {
            EditorState* es = GetEditorState();
            EditScene* active = es->GetEditScene();
            if (active != nullptr && active->mRootNode)
            {
                World* w = GetWorld(0);
                if (w != nullptr && w->GetRootNode() != active->mRootNode.Get())
                {
                    LogDebug("OpenProject: re-asserting world root after load (was desynced from active edit scene).");
                    w->SetRootNode(active->mRootNode.Get());
                }
            }
        }

        EditorProgress::End();

        Autosave::OnProjectOpened();
    }
}

void ActionManager::RequestOpenProject(const char* path, bool confirmUnsaved)
{
    EditorState* es = GetEditorState();
    if (es->mOpenProjectAtEndOfFrame || EditorProgress::IsActive())
        return;

    if (confirmUnsaved && EditorHasUnsavedWork())
    {
        std::string pending = path ? path : "";
        EditorGuardUnsaved("opening another project", [pending]()
        {
            ActionManager::Get()->RequestOpenProject(pending.empty() ? nullptr : pending.c_str(), false);
        });
        return;
    }

    es->mPendingOpenProjectPath = path ? path : "";
    es->mOpenProjectAtEndOfFrame = true;
}

void ActionManager::RequestCloseProject(bool confirmUnsaved)
{
    EditorState* es = GetEditorState();

    if (confirmUnsaved && EditorHasUnsavedWork())
    {
        EditorGuardUnsaved("closing the project", []()
        {
            ActionManager::Get()->RequestCloseProject(false);
        });
        return;
    }

    // Don't pile up on top of an already-pending open or another close; the
    // progress modal coalesces these into one round-trip.
    if (es->mOpenProjectAtEndOfFrame || es->mCloseProjectAtEndOfFrame ||
        EditorProgress::IsActive())
    {
        return;
    }
    es->mCloseProjectAtEndOfFrame = true;
}

void ActionManager::RequestImportAssets(const std::vector<std::string>& paths)
{
    EditorState* es = GetEditorState();
    for (const std::string& p : paths)
    {
        if (!p.empty())
            es->mPendingAssetImportPaths.push_back(p);
    }
    if (!es->mPendingAssetImportPaths.empty())
        es->mImportAssetsAtEndOfFrame = true;
}

void ActionManager::ImportPendingAssets()
{
    EditorState* es = GetEditorState();
    std::vector<std::string> paths;
    paths.swap(es->mPendingAssetImportPaths);
    if (paths.empty())
        return;

    const int total = (int)paths.size();
    EditorProgress::Begin("Importing Assets", "Preparing...", total > 1);

    for (int i = 0; i < total; ++i)
    {
        if (EditorProgress::WasCancelled())
        {
            LogWarning("Import cancelled with %d of %d files remaining.", total - i, total);
            break;
        }

        const std::string& path = paths[i];
        std::string fileName = path;
        size_t slash = fileName.find_last_of("/\\");
        if (slash != std::string::npos) fileName = fileName.substr(slash + 1);

        char label[512];
        snprintf(label, sizeof(label), "Importing %s (%d/%d)", fileName.c_str(), i + 1, total);
        EditorProgress::Step(label, i, total);
        // Step is throttled; force a frame so the label always shows the
        // file we are about to block on.
        EditorProgress::Pump();

        ImportAsset(path);
    }

    EditorProgress::End();
}

void ActionManager::RequestAddonRecovery(const char* reason)
{
    EditorState* es = GetEditorState();
    if (es->mAddonRecoveryAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mPendingAddonRecoveryReason = reason ? reason : "";
    es->mAddonRecoveryAtEndOfFrame = true;
}

void ActionManager::RequestEditorRestartForAddonRecovery(const char* reason)
{
    EditorState* es = GetEditorState();
    if (es->mEditorRestartAtEndOfFrame)
        return;
    es->mPendingEditorRestartReason = reason ? reason : "";
    es->mEditorRestartAtEndOfFrame = true;
}

void ActionManager::CloseProject()
{
    if (GetEngineState()->mProjectDirectory.empty())
    {
        LogDebug("CloseProject: no project loaded; nothing to close.");
        return;
    }

    LogDebug("CloseProject: closing '%s'.", GetEngineState()->mProjectName.c_str());

    Autosave::OnProjectClosing();

    EditorProgress::Begin("Closing Project", "Tearing down...");
    ::CloseProject(/*unloadNativeAddons*/ true);

    // Match OpenProject's editor-side resets so the UI doesn't keep stale
    // pointers into the now-closed project's directory tree.
    EditorState* es = GetEditorState();
    es->ClearAssetDirHistory();
    es->SetAssetDirectory(nullptr, false);
    es->SetSelectedAssetStub(nullptr);

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr)
    {
        hookMgr->FireOnProjectClose("");
    }

    SYS_SetWindowTitle("Polyphase");
    EditorProgress::End();
}

void ActionManager::RecoverFromStuckAddons(const char* reason)
{
    NativeAddonManager* nam = NativeAddonManager::Get();
    if (nam == nullptr)
    {
        LogWarning("RecoverFromStuckAddons: NativeAddonManager not available; aborting.");
        return;
    }
    nam->RecoverFromStuckAddons(reason ? reason : "RequestAddonRecovery");
}

void ActionManager::RestartEditorForAddonRecovery(const char* reason)
{
    // Capture the project path now — once the new editor takes over, this
    // process's globals are gone. Empty path is fine; the recovery sentinel
    // then just launches the editor into the project-select window.
    std::string projectPath = GetEngineState()->mProjectPath;

    // Resolve PID + per-user sentinel directory. Tier-3 is Windows-first;
    // the POSIX path is a best-effort fallback so a Linux editor build
    // doesn't link-error.
    uint64_t pid = 0;
    std::string sentinelDir;
#if PLATFORM_WINDOWS
    pid = (uint64_t)GetCurrentProcessId();
    {
        const char* appData = std::getenv("LOCALAPPDATA");
        if (appData != nullptr && *appData != 0)
        {
            sentinelDir = std::string(appData) + "\\Polyphase\\";
            for (char& c : sentinelDir) { if (c == '/') c = '\\'; }
            SYS_CreateDirectory(sentinelDir.c_str());
        }
        else
        {
            sentinelDir = SYS_GetAbsolutePath("./");
        }
    }
#elif PLATFORM_LINUX || PLATFORM_MAC
    pid = (uint64_t)::getpid();
    {
        const char* home = std::getenv("HOME");
        if (home != nullptr && *home != 0)
        {
#if PLATFORM_MAC
            sentinelDir = std::string(home) + "/Library/Application Support/Polyphase/";
#else
            sentinelDir = std::string(home) + "/.local/share/Polyphase/";
#endif
            SYS_CreateDirectory(sentinelDir.c_str());
        }
        else
        {
            sentinelDir = SYS_GetAbsolutePath("./");
        }
    }
#else
    sentinelDir = SYS_GetAbsolutePath("./");
#endif

    // Build the sentinel JSON so the new instance knows the project + reason
    // without relying solely on argv (process-spawning tools sometimes mangle
    // long quoted command lines).
    {
        char sentinelName[64];
        snprintf(sentinelName, sizeof(sentinelName),
                 "addon-recovery-%llu.json",
                 (unsigned long long)pid);
        std::string sentinelPath = sentinelDir + sentinelName;

        std::string json = "{\n";
        json += "  \"projectPath\": \"";
        for (char c : projectPath)
        {
            if (c == '\\' || c == '"') { json += '\\'; }
            json += c;
        }
        json += "\",\n";
        json += "  \"reason\": \"";
        for (char c : std::string(reason ? reason : ""))
        {
            if (c == '\\' || c == '"') { json += '\\'; }
            json += c;
        }
        json += "\",\n";
        json += "  \"pid\": ";
        json += std::to_string(pid);
        json += "\n}\n";

        Stream s;
        s.WriteBytes((const uint8_t*)json.data(), (uint32_t)json.size());
        s.WriteFile(sentinelPath.c_str());
        LogDebug("Addon-recovery sentinel: %s", sentinelPath.c_str());
    }

    // Compose argv for the new instance. The sentinel pid lets the receiver
    // pick its file deterministically; --addon-recovery is the flag that
    // triggers the wipe-before-open branch in EditorMain.
    std::string exePath = SYS_GetExecutablePath();
    std::string args = "--addon-recovery=";
    args += std::to_string(pid);
    if (!projectPath.empty())
    {
        args += " --project=\"";
        args += projectPath;
        args += "\"";
    }

    LogDebug("Spawning replacement editor for addon recovery: %s %s",
             exePath.c_str(), args.c_str());

    if (!SYS_SpawnDetachedExecutable(exePath.c_str(), args.c_str()))
    {
        LogError("RestartEditorForAddonRecovery: SpawnDetachedExecutable failed; "
                 "current editor will stay alive.");
        return;
    }

    // Trigger the same clean-shutdown path as the OS close button. The
    // unsaved-asset guard still fires first if there's dirty state — the user
    // can save and the restart will then proceed.
    LogDebug("RestartEditorForAddonRecovery: requesting current editor quit "
             "(reason: %s).", reason ? reason : "?");
    GetEngineState()->mQuit = true;
}

// Drop a Directory.Build.props (auto-imported by MSBuild) and a
// PolyphaseConfig.cmake (explicitly included by addon CMakeLists) at the
// project root, both setting the PolyphasePath/POLYPHASE_PATH variable to
// the engine path the editor itself is running from. Lets addons in
// <project>/Packages/ link without env vars or hand-edited paths.
void ActionManager::WriteProjectLocalPolyphaseConfig()
{
    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    if (projectDir.empty())
        return;

    std::string polyphasePath = SYS_GetPolyphasePath();
    if (polyphasePath.empty())
        return;

    // Strip trailing slashes for cleanliness in both formats.
    while (!polyphasePath.empty() &&
           (polyphasePath.back() == '/' || polyphasePath.back() == '\\'))
    {
        polyphasePath.pop_back();
    }

    // Write Directory.Build.props with backslashes (MSBuild convention).
    //
    // The Exists() guard on the path lets this file be committed to source
    // control safely: if a teammate clones the project on a machine where
    // this exact engine path doesn't exist, the rule no-ops and the
    // addon's own UserMacros chain (env var, install probes, ...) takes
    // over instead of pinning PolyphasePath to a dead path.
    {
        std::string winPath;
        winPath.reserve(polyphasePath.size());
        for (char c : polyphasePath)
            winPath.push_back(c == '/' ? '\\' : c);

        std::stringstream xml;
        xml << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
        xml << "<!-- Auto-generated by Polyphase editor on project open.\n";
        xml << "     Sets PolyphasePath for any .vcxproj under this folder so\n";
        xml << "     native addons in Packages/ build without per-machine setup.\n";
        xml << "     Safe to commit: the path is only applied when it exists on\n";
        xml << "     the current machine, so teammates with a different engine\n";
        xml << "     location fall through to their own env-var/install probes.\n";
        xml << "     The editor rewrites this file each time the project is\n";
        xml << "     opened. -->\n";
        xml << "<Project>\n";
        xml << "  <PropertyGroup>\n";
        xml << "    <PolyphasePath Condition=\"'$(PolyphasePath)' == '' and Exists('"
            << winPath << "\\Polyphase.sln')\">"
            << winPath << "</PolyphasePath>\n";
        // Also accept an installed-editor layout (Polyphase.exe at the root)
        // since installs don't ship Polyphase.sln.
        xml << "    <PolyphasePath Condition=\"'$(PolyphasePath)' == '' and Exists('"
            << winPath << "\\Polyphase.exe')\">"
            << winPath << "</PolyphasePath>\n";
        xml << "  </PropertyGroup>\n";
        xml << "</Project>\n";

        std::string content = xml.str();
        std::string outPath = projectDir + "Directory.Build.props";
        Stream stream(content.c_str(), (uint32_t)content.size());
        stream.WriteFile(outPath.c_str());
    }

    // Write PolyphaseConfig.cmake with forward slashes.
    //
    // Same Exists() guard rationale as Directory.Build.props: don't claim
    // a path that doesn't exist on this machine.
    {
        std::string fwdPath;
        fwdPath.reserve(polyphasePath.size());
        for (char c : polyphasePath)
            fwdPath.push_back(c == '\\' ? '/' : c);

        std::stringstream cm;
        cm << "# Auto-generated by Polyphase editor on project open.\n";
        cm << "# Recorded engine path for addons in this project. Addon\n";
        cm << "# CMakeLists files walk up looking for this file and include\n";
        cm << "# it before their own POLYPHASE_PATH probe chain runs.\n";
        cm << "#\n";
        cm << "# Safe to commit: if the recorded path doesn't exist on the\n";
        cm << "# current machine (teammate with a different engine layout),\n";
        cm << "# this no-ops and the addon's own probe chain takes over.\n";
        cm << "if(NOT DEFINED POLYPHASE_PATH OR POLYPHASE_PATH STREQUAL \"\")\n";
        cm << "    if(EXISTS \"" << fwdPath << "/Polyphase.sln\""
           << " OR EXISTS \"" << fwdPath << "/Polyphase.exe\")\n";
        cm << "        set(POLYPHASE_PATH \"" << fwdPath << "\")\n";
        cm << "    endif()\n";
        cm << "endif()\n";

        std::string content = cm.str();
        std::string outPath = projectDir + "PolyphaseConfig.cmake";
        Stream stream(content.c_str(), (uint32_t)content.size());
        stream.WriteFile(outPath.c_str());
    }
}

void ActionManager::OpenScene()
{
    // TODO-NODE: This uses SYS_OpenFileDialog() and I think we should just get rid of this function.
    if (GetEngineState()->mProjectPath == "")
        return;

    std::vector<std::string> openPaths = SYS_OpenFileDialog();

    // Display the Open dialog box.
    if (openPaths.size() > 0)
    {
        std::string filename = strrchr(openPaths[0].c_str(), '/') + 1;
        filename = filename.substr(0, filename.find_last_of('.'));
        AssetStub* stub = FetchAssetStub(filename);

        if (stub != nullptr &&
            stub->mType == Scene::GetStaticType())
        {
            std::string label = std::string("Loading: ") + stub->mName;
            EditorProgress::Begin("Opening Scene", label.c_str());

            EditorProgress::SetStatus("Loading scene asset...");
            AssetManager::Get()->LoadAsset(*stub);
            Scene* loadedScene = (Scene*)stub->mAsset;

            EditorProgress::SetStatus("Instantiating scene tree...");
            GetEditorState()->OpenEditScene(loadedScene);

            EditorProgress::End();
        }
        else
        {
            LogError("Failed to fetch Level from AssetManager");
        }
    }
}

void ActionManager::OpenScene(Scene* scene)
{
    // Wrap in a progress modal -- Scene::Instantiate (called transitively
    // from OpenEditScene) walks the saved NodeDef array and constructs
    // every node, which is the dominant cost for large scenes. The
    // Instantiate loop calls EditorProgress::Step internally so the bar
    // animates throughout. Calls from inside an already-active modal
    // (e.g. EndPlayInEditor reopening the prior edit scene) are a no-op
    // for Begin/End -- IsActive guard skips re-Begin and End is balanced.
    bool weStartedModal = !EditorProgress::IsActive();
    if (weStartedModal)
    {
        std::string label = scene ? (std::string("Loading: ") + scene->GetName()) : "Loading scene...";
        EditorProgress::Begin("Opening Scene", label.c_str());
    }
    GetEditorState()->OpenEditScene(scene);
    if (weStartedModal)
    {
        EditorProgress::End();
    }
}

void ActionManager::RequestOpenScene(AssetStub* stub)
{
    EditorState* es = GetEditorState();
    if (es->mOpenSceneAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mPendingOpenSceneStub = stub;
    es->mOpenSceneAtEndOfFrame = true;
}

void ActionManager::RequestOpenSceneFromDialog()
{
    // Stub == nullptr means "show OS file dialog inside the worker". The
    // dialog itself is modal-on-main and blocks the editor anyway, but
    // routing through the deferred dispatcher means we don't open it from
    // inside an ImGui frame.
    EditorState* es = GetEditorState();
    if (es->mOpenSceneAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mPendingOpenSceneStub = nullptr;
    es->mOpenSceneAtEndOfFrame = true;
}

Scene* ActionManager::CreateNewScene(const char* sceneName, int sceneType, bool createCamera, bool createSkybox, bool createDirectionalLight, bool createUICanvas, AssetDir* targetDir)
{
    if (sceneName == nullptr || sceneName[0] == '\0')
        return nullptr;

    if (targetDir == nullptr)
        targetDir = GetEditorState()->GetAssetDirectory();

    if (targetDir == nullptr)
        return nullptr;

    // Plugin scene types (sceneType >= 2) are not supported here — those go through
    // the EditorImgui menu path which has access to plugin function pointers.
    if (sceneType != 0 && sceneType != 1)
        return nullptr;

    AssetStub* stub = EditorAddUniqueAsset(sceneName, targetDir, Scene::GetStaticType(), true);
    if (stub == nullptr || stub->mAsset == nullptr)
        return nullptr;

    Scene* scene = (Scene*)stub->mAsset;

    if (sceneType == 1) // 3D
    {
        SharedPtr<Node3D> root = Node::Construct<Node3D>();
        root->SetName(std::string(sceneName) + "_Root");

        if (createCamera)
        {
            Camera3D* cam = root->CreateChild<Camera3D>("Camera3D");
            cam->SetPosition(glm::vec3(0.0f, 0.0f, 5.0f));
        }

        if (createSkybox)
        {
            Skybox3D* skyNode = root->CreateChild<Skybox3D>("Skybox");
            ConfigureSkyboxNode(skyNode);
        }

        if (createDirectionalLight)
        {
            DirectionalLight3D* dirLight = root->CreateChild<DirectionalLight3D>("DirectionalLight");
            dirLight->SetLightingDomain(LightingDomain::All);
            dirLight->SetRotation(glm::vec3(-45.0f, 30.0f, 0.0f));
        }

        if (createUICanvas)
        {
            root->CreateChild<Canvas>("Canvas_UI");
        }

        scene->Capture(root.Get());
    }
    else // 2D
    {
        SharedPtr<Canvas> root = Node::Construct<Canvas>();
        root->SetName(std::string(sceneName) + "_Root");

        // Match the EditorImgui "New Scene" popup: size the Canvas to the current
        // Build Profile's platform resolution, with a 640x480 fallback.

        Quad* bgQuad = root->CreateChild<Quad>("Background");
        bgQuad->SetFullScreen();
        bgQuad->Centered();

        scene->Capture(root.Get());

    }

    AssetManager::Get()->SaveAsset(*stub);
    return scene;
}

void ActionManager::SaveScene(bool saveAs)
{
    EditScene* editScene = GetEditorState()->GetEditScene();

    if (GetEngineState()->mProjectPath == "" ||
        editScene == nullptr)
        return;

    if (saveAs || editScene->mSceneAsset == nullptr)
    {
        GetEditorState()->mRequestSaveSceneAs = true;

#if 0
        // Old method of bringing up OS file browser
        std::string savePath = SYS_SaveFileDialog();

        // Display the Open dialog box.
        if (savePath != "")
        {
            std::replace(savePath.begin(), savePath.end(), '\\', '/');
            std::string newSceneName = Asset::GetNameFromPath(savePath);
            AssetStub* stub = AssetManager::Get()->CreateAndRegisterAsset(Scene::GetStaticType(), nullptr, newSceneName, false);

            if (stub != nullptr)
            {
                Scene* newScene = (Scene*)stub->mAsset;
                newScene->SetName(newSceneName);
                editScene->mSceneAsset = newScene;
            }
        }
#endif
    }
    else if (editScene->mSceneAsset != nullptr)
    {
        Scene* scene = editScene->mSceneAsset.Get<Scene>();
        Node* root = GetWorld(0)->GetRootNode();

        // The Capture + SaveAsset pair below is the freeze hot path for
        // large scenes (~1 minute on multi-thousand-node trees). Wrap in a
        // progress modal so the user gets visible feedback. Pump silently
        // degrades if called from a context that's already inside an ImGui
        // frame (e.g. the REST controller), so this is safe everywhere.
        std::string label = std::string("Saving Scene: ") + scene->GetName();
        EditorProgress::Begin("Saving Scene", label.c_str());

        EditorProgress::SetStatus("Capturing scene...");
        scene->Capture(root);
        root->SetScene(scene);
        GetUnresolvedSubSceneOverrides().clear();

        // Instances of this scene elsewhere are compared against a cached copy of it.
        GetEditorState()->InvalidateSubSceneDefaultCache(scene);
        SubSceneOverrides::Invalidate();

        EditorProgress::SetStatus("Writing to disk...");
        AssetManager::Get()->SaveAsset(scene->GetName());

        // Fire OnProjectSave and OnAssetSaved hooks
        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr)
        {
            hookMgr->FireOnProjectSave(scene->GetName().c_str());
            hookMgr->FireOnAssetSaved(scene->GetName().c_str());
        }

        EditorProgress::End();
    }
}

void ActionManager::SaveSelectedAsset()
{
    AssetStub* selectedStub = GetEditorState()->GetSelectedAssetStub();
    if (selectedStub != nullptr &&
        selectedStub->mAsset != nullptr)
    {
        std::string label = std::string("Saving ") + selectedStub->mName;
        EditorProgress::Begin("Saving Asset", label.c_str());
        AssetManager::Get()->SaveAsset(*selectedStub);
        EditorProgress::End();
    }
}

void ActionManager::RequestSaveScene(bool saveAs)
{
    EditorState* es = GetEditorState();
    if (es->mSaveSceneAtEndOfFrame || EditorProgress::IsActive())
        return;
    // Stash the saveAs choice in mRequestSaveSceneAs (it's a save-as request
    // marker that SaveScene checks). When the dispatcher runs, it calls
    // SaveScene with the captured intent.
    if (saveAs) es->mRequestSaveSceneAs = true;
    es->mSaveSceneAtEndOfFrame = true;
}

void ActionManager::RequestSaveSelectedAsset()
{
    EditorState* es = GetEditorState();
    if (es->mSaveSelectedAssetAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mSaveSelectedAssetAtEndOfFrame = true;
}

void ActionManager::RequestResaveAllAssets()
{
    EditorState* es = GetEditorState();
    if (es->mResaveAllAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mResaveAllAtEndOfFrame = true;
}

void ActionManager::RequestSaveAllDirty()
{
    EditorState* es = GetEditorState();
    if (es->mSaveAllDirtyAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mSaveAllDirtyAtEndOfFrame = true;
}

void ActionManager::RequestBakeOcclusion()
{
    EditorState* es = GetEditorState();
    if (es->mBakeOcclusionAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mBakeOcclusionAtEndOfFrame = true;
}

void ActionManager::RequestClearOcclusion()
{
    EditorState* es = GetEditorState();
    if (es->mClearOcclusionAtEndOfFrame || EditorProgress::IsActive())
        return;
    es->mClearOcclusionAtEndOfFrame = true;
}

void ActionManager::DeleteSelectedNodes()
{
    std::vector<Node*> nodes = GetEditorState()->GetSelectedNodes();

    for (uint32_t i = 0; i < nodes.size(); ++i)
    {
        // TODO-NODE: Previously we checked here if the node was the World's active camera.
        //   Now that we use a totally separate editor camera in EditorState, I removed the check.
        //   Verify editor cam works as expected.
        if (nodes[i] == nullptr)
        {
            nodes.erase(nodes.begin() + i);
            --i;
        }
    }

    EXE_DeleteNodes(nodes);
    GetEditorState()->SetSelectedNode(nullptr);
}

void ActionManager::DeleteNode(Node* node)
{
    if (node != nullptr &&
        node != GetEditorState()->GetEditorCamera())
    {
        EXE_DeleteNode(node);
    }
}

static void HandleRunScriptCallback(const std::vector<std::string>& filePaths)
{
    lua_State* L = GetLua();

    for (uint32_t i = 0; i < filePaths.size(); ++i)
    {
        // Don't use ScriptUtils::RunScript(). Allow script to exist outside of the project.
        if (luaL_dofile(L, filePaths[i].c_str()))
        {
            LogError("3Lua Error: %s\n", lua_tostring(L, -1));
        }
    }
}

void ActionManager::RunScript()
{
    std::vector<std::string> filePaths = SYS_OpenFileDialog();
    HandleRunScriptCallback(filePaths);
}

static void HandleImportCallback(const std::vector<std::string>& filePaths)
{
    std::vector<std::string> pendingImports;
    // Split mesh files (which prompt the user for Scene/Multiple/Single mode)
    // from everything else (textures, fonts, sounds — silent dispatch as before).
    for (uint32_t i = 0; i < filePaths.size(); ++i)
    {
        if (filePaths[i] == "")
        {
            LogError("Bad file for ImportAsset.");
            continue;
        }

        const std::string& path = filePaths[i];
        size_t dotIdx = path.find_last_of('.');
        std::string ext = (dotIdx != std::string::npos) ? path.substr(dotIdx) : "";
        for (char& c : ext) c = (char)tolower((unsigned char)c);

        if (IsMeshImportExtension(ext))
        {
            GetEditorState()->mPendingMeshImportPaths.push_back(path);
        }
        else
        {
            pendingImports.push_back(path);
        }
    }

    if (!pendingImports.empty())
    {
        ActionManager::Get()->RequestImportAssets(pendingImports);
    }
}

static void HandleImportSceneCallback(const std::vector<std::string>& filePaths)
{
    if (filePaths.size() > 1)
    {
        LogWarning("Can only import one scene at a time. Ignoring extra scenes.");
    }

    if (filePaths.size() >= 1)
    {
        GetEditorState()->mPendingSceneImportPath = filePaths[0];
    }
}


static void HandleImportCameraCallback(const std::vector<std::string>& filePaths)
{
    if (filePaths.size() > 1)
    {
        LogWarning("Can only import one scene at a time. Ignoring extra scenes.");
    }

    if (filePaths.size() >= 1)
    {
        GetEditorState()->mIOAssetPath = filePaths[0];
    }
}

void ActionManager::ImportAsset()
{
    if (GetEngineState()->mProjectPath != "")
    {
        std::vector<std::string> filePaths = SYS_OpenFileDialog();
        HandleImportCallback(filePaths);
    }
    else
    {
        LogWarning("Cannot import asset. No project loaded.");
    }
}

static std::string SuggestUnusedLooseFilename(AssetDir* dir, const std::string& filename)
{
    // Walk dir->mLooseFiles and the on-disk dir to find a non-colliding name.
    // .oct collisions don't apply -- loose files live alongside .oct files
    // without sharing a namespace.
    if (dir == nullptr)
        return filename;

    const std::string fullPath = dir->mPath + filename;
    if (!SYS_DoesFileExist(fullPath.c_str(), false))
    {
        bool inList = false;
        for (const std::string& existing : dir->mLooseFiles)
        {
            if (existing == filename) { inList = true; break; }
        }
        if (!inList)
            return filename;
    }

    size_t dotIdx = filename.find_last_of('.');
    std::string base = (dotIdx == std::string::npos) ? filename : filename.substr(0, dotIdx);
    std::string ext  = (dotIdx == std::string::npos) ? ""       : filename.substr(dotIdx);

    for (int32_t suffix = 1; suffix < 10000; ++suffix)
    {
        std::string candidate = base + "_" + std::to_string(suffix) + ext;
        const std::string candPath = dir->mPath + candidate;
        if (SYS_DoesFileExist(candPath.c_str(), false))
            continue;
        bool inList = false;
        for (const std::string& existing : dir->mLooseFiles)
        {
            if (existing == candidate) { inList = true; break; }
        }
        if (!inList)
            return candidate;
    }
    return filename;
}

static void HandleLooseFileImportCallback(const std::vector<std::string>& filePaths, AssetDir* targetDir)
{
    if (targetDir == nullptr)
    {
        LogError("Cannot import loose file. No target asset directory.");
        return;
    }
    if (targetDir->mEngineDir || targetDir->mAddonDir)
    {
        LogError("Cannot import loose file into engine or addon directory '%s'.",
            targetDir->mPath.c_str());
        return;
    }

    for (const std::string& srcPath : filePaths)
    {
        if (srcPath.empty())
            continue;

        if (!SYS_DoesFileExist(srcPath.c_str(), false))
        {
            LogError("Loose file source not found: '%s'", srcPath.c_str());
            continue;
        }

        // Strip filename and extension.
        size_t slashIdx = srcPath.find_last_of("/\\");
        std::string srcFilename = (slashIdx == std::string::npos)
            ? srcPath : srcPath.substr(slashIdx + 1);

        size_t dotIdx = srcFilename.find_last_of('.');
        std::string extLower = (dotIdx == std::string::npos) ? "" : srcFilename.substr(dotIdx);
        for (char& c : extLower) c = (char)tolower((unsigned char)c);

        // Refuse .oct -- those go through the regular import path so they
        // get registered as proper Assets rather than opaque blobs.
        if (extLower == ".oct")
        {
            LogWarning("'.oct' files cannot be imported as loose files. "
                "Use Import Asset for engine asset files. Skipping '%s'.",
                srcFilename.c_str());
            continue;
        }

        const std::string destFilename = SuggestUnusedLooseFilename(targetDir, srcFilename);
        const std::string destAbsPath  = targetDir->mPath + destFilename;

        SYS_CopyFile(srcPath.c_str(), destAbsPath.c_str());

        if (!SYS_DoesFileExist(destAbsPath.c_str(), false))
        {
            LogError("Failed to copy loose file '%s' to '%s'.",
                srcPath.c_str(), destAbsPath.c_str());
            continue;
        }

        targetDir->mLooseFiles.push_back(destFilename);

        RawAssetEntry entry;
        entry.mAbsolutePath = destAbsPath;
        entry.mEngineAsset  = false;
        entry.mPlatformMask = PlatformBit_All;
        entry.mEmbed        = false;
        AssetManager::Get()->AddRawAssetEntry(entry);

        LogDebug("Imported loose file: %s -> %s", srcPath.c_str(), destAbsPath.c_str());
    }
}

void ActionManager::ImportLooseFile()
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot import loose file. No project loaded.");
        return;
    }

    AssetDir* targetDir = GetEditorState()->GetAssetDirectory();
    if (targetDir == nullptr)
    {
        LogWarning("Cannot import loose file. No asset directory selected.");
        return;
    }

    std::vector<std::string> filePaths = SYS_OpenFileDialog();
    HandleLooseFileImportCallback(filePaths, targetDir);
}

void ActionManager::ImportLooseFile(const std::string& sourcePath, AssetDir* targetDir)
{
    if (sourcePath.empty())
        return;
    if (targetDir == nullptr)
        targetDir = GetEditorState()->GetAssetDirectory();
    HandleLooseFileImportCallback({sourcePath}, targetDir);
}

// Walk `name`, `name_1`, `name_2`... until we find a basename whose `<base>.oct`
// has no entry in the asset map. Used by the import name-clash modal to
// pre-fill a non-colliding suggestion.
static std::string SuggestUnusedAssetBaseName(const std::string& baseName)
{
    if (AssetManager::Get()->GetAssetStub(baseName + ".oct") == nullptr)
    {
        return baseName;
    }
    for (int32_t suffix = 1; suffix < 10000; ++suffix)
    {
        std::string candidate = baseName + "_" + std::to_string(suffix);
        if (AssetManager::Get()->GetAssetStub(candidate + ".oct") == nullptr)
        {
            return candidate;
        }
    }
    return baseName;
}

Asset* ActionManager::ImportAsset(const std::string& path, const std::string& overrideBaseName, const MeshImportOptions* meshOpts)
{
    Asset* retAsset = nullptr;

    std::string filename = path;
    size_t lastSlashIdx = filename.find_last_of("/\\");
    std::vector<TypeId> importTypes;
    std::vector<int32_t> meshIndices;

    if (lastSlashIdx != std::string::npos)
    {
        filename = filename.substr(lastSlashIdx + 1);
    }

    int32_t dotIndex = int32_t(filename.find_last_of('.'));
    std::string extension = filename.substr(dotIndex, filename.size() - dotIndex);
    std::string importDir;
    {
        size_t slashPos = path.find_last_of("/\\");
        importDir = (slashPos != std::string::npos) ? path.substr(0, slashPos + 1) : std::string("./");
    }

    if (extension == ".png" ||
        extension == ".bmp" ||
        extension == ".jpeg" ||
        extension == ".jpg" ||
        extension == ".tga")
    {
        importTypes.push_back(Texture::GetStaticType());
    }
    else if (extension == ".dae" ||
        extension == ".fbx" ||
        extension == ".glb" ||
        extension == ".gltf" ||
        extension == ".obj")
    {
        GatherMeshImportTypes(path.c_str(), importTypes, meshIndices);
    }
    else if (extension == ".wav")
    {
        importTypes.push_back(SoundWave::GetStaticType());
    }
    else if (extension == ".ttf" || extension == ".otf" || extension == ".woff" || extension == ".xml")
    {
        importTypes.push_back(Font::GetStaticType());
    }
    else
    {
        // Addon-registered extension dispatch (e.g. ".mp4" -> VideoClip from the
        // video addon). Registered via AssetManager::RegisterImportExtension in
        // each addon's plugin OnLoad.
        TypeId addonType = LookupImportExtension(extension);
        if (addonType != INVALID_TYPE_ID)
        {
            importTypes.push_back(addonType);
        }
    }

    if (importTypes.size() == 0)
    {
        LogError("Failed to import Asset. Unrecognized source asset extension.");
    }

    // Name-clash gate. If the source file's basename already matches an asset
    // of a different type, surface a modal asking the user to rename before
    // any reference-replacement (`AssetRef::ReplaceReferencesToAsset` would
    // otherwise rebind every existing TextureRef onto a freshly-imported mesh,
    // producing the wrong-type assertion in Quad::UpdateVertexData on next load).
    // Skipped on multi-output mesh imports because each emitted asset gets its
    // own derived name later; we let the per-asset path handle those.
    if (overrideBaseName.empty() && importTypes.size() == 1)
    {
        std::string sourceBaseName = filename.substr(0, dotIndex);
        AssetStub* existingStub = AssetManager::Get()->GetAssetStub(sourceBaseName + ".oct");
        if (existingStub != nullptr && existingStub->mType != importTypes[0])
        {
            EditorState::PendingImportClash clash;
            clash.mSourcePath = path;
            clash.mOriginalBaseName = sourceBaseName;
            clash.mProposedName = SuggestUnusedAssetBaseName(sourceBaseName);
            const char* existingName = Asset::GetNameFromTypeId(existingStub->mType);
            const char* importName = Asset::GetNameFromTypeId(importTypes[0]);
            clash.mExistingTypeName = existingName ? existingName : "Asset";
            clash.mImportTypeName = importName ? importName : "Asset";
            clash.mCombined = false;
            if (meshOpts != nullptr)
            {
                clash.mMeshOpts = *meshOpts;
                clash.mHasMeshOpts = true;
            }
            GetEditorState()->mPendingImportClashes.push_back(clash);
            return nullptr;
        }
    }

    // Mesh-Import options path: optionally drop everything in a per-file subdir,
    // and build the MaterialLite + Texture asset graph up front so the per-mesh
    // SetMaterial wiring below can reference materialList[aMesh->mMaterialIndex].
    AssetDir* baseDir = GetEditorState()->GetAssetDirectory();
    AssetDir* targetDir = baseDir;
    std::vector<MaterialLite*> materialList;
    const aiScene* matScene = nullptr;
    Assimp::Importer matImporter;
    const bool meshMode = (meshOpts != nullptr) && !importTypes.empty() &&
        (importTypes[0] == StaticMesh::GetStaticType() ||
         importTypes[0] == SkeletalMesh::GetStaticType());
    if (meshMode)
    {
        std::string stem = filename.substr(0, dotIndex);

        if (meshOpts->mPlaceInSubdirectory && baseDir != nullptr)
        {
            targetDir = baseDir->CreateSubdirectory(stem);
            if (targetDir == nullptr)
            {
                targetDir = baseDir;
            }
        }

        if (meshOpts->mImportMaterials)
        {
            matScene = matImporter.ReadFile(path.c_str(), aiProcess_FlipUVs);
            if (matScene != nullptr)
            {
                MaterialImportContext matCtx;
                matCtx.mTargetDir              = targetDir;
                matCtx.mImportDir              = importDir;
                matCtx.mAssetNameStem          = stem;
                matCtx.mUserPrefix             = meshOpts->mPrefix;
                matCtx.mDefaultShadingModel    = meshOpts->mDefaultShadingModel;
                matCtx.mDefaultVertexColorMode = meshOpts->mDefaultVertexColorMode;
                matCtx.mImportMaterials        = true;
                matCtx.mImportTextures         = meshOpts->mImportTextures;
                std::unordered_map<std::string, Texture*> texCache;
                std::set<uint32_t> allIndices;
                materialList = ImportSceneMaterials(matScene, allIndices, matCtx, texCache);
            }
        }
    }

    for (uint32_t i = 0; i < importTypes.size(); ++i)
    {
        Asset* newAsset = nullptr;
        bool success = false;
        TypeId typeId = importTypes[i];
        ImportOptions options;

        if (typeId == StaticMesh::GetStaticType() ||
            typeId == SkeletalMesh::GetStaticType())
        {
            OCT_ASSERT(meshIndices.size() == importTypes.size());
            if (importTypes.size() > 1)
            {
                options.SetOptionValue("meshIndex", meshIndices[i]);
            }
        }

        newAsset = Asset::CreateInstance(typeId);

        std::string assetName = overrideBaseName.empty() ? filename.substr(0, dotIndex) : overrideBaseName;
        newAsset->SetName(assetName);

        success = newAsset->Import(path, &options);

        if (success)
        {
            // Update the asset name in case it was changed by the Import() function.
            // This happens when importing multiple meshes within the same file
            assetName = newAsset->GetName();

            AssetDir* assetDir = meshMode ? targetDir : GetEditorState()->GetAssetDirectory();
            filename = assetName + ".oct";

            // Clear inspected asset if we are reimporting that same asset.
            Asset* oldAsset = FetchAsset(assetName.c_str());

            if (oldAsset != nullptr)
            {
                if (GetEditorState()->GetInspectedObject() == oldAsset)
                {
                    GetEditorState()->InspectObject(nullptr, true);
                }

                // Sockets are hand-authored in the editor and have no counterpart
                // in the source file, so a reimport would otherwise wipe them.
                // They're keyed by bone NAME, so they stay valid even if the
                // reimport changes bone ordering or count.
                SkeletalMesh* oldSkel = oldAsset->As<SkeletalMesh>();
                SkeletalMesh* newSkel = newAsset->As<SkeletalMesh>();

                if (oldSkel != nullptr && newSkel != nullptr && oldSkel->GetNumSockets() > 0)
                {
                    for (uint32_t s = 0; s < oldSkel->GetNumSockets(); ++s)
                    {
                        const MeshSocket& socket = oldSkel->GetSocket(s);
                        newSkel->AddSocket(socket);

                        if (newSkel->FindBoneIndex(socket.mBoneName) == -1)
                        {
                            LogWarning("Reimport: socket '%s' references bone '%s' which no longer exists on %s",
                                socket.mName.c_str(), socket.mBoneName.c_str(), assetName.c_str());
                        }
                    }
                }
            }

#if ASSET_LIVE_REF_TRACKING
            // If this asset already exists, then we are about to delete it and replace it.
            // So let's fix up any references now or else they will be lost (replaced with nullptr).
            if (oldAsset != nullptr)
            {
                AssetRef::ReplaceReferencesToAsset(oldAsset, newAsset);
            }
#endif

            // If asset already exists, overwrite it. So delete existing asset.
            bool purged = AssetManager::Get()->PurgeAsset(assetName.c_str());
            if (purged)
            {
                LogWarning("Reimporting asset");
            }

            AssetStub* stub = AssetManager::Get()->RegisterAsset(filename, newAsset->GetType(), assetDir, nullptr, false);
            stub->mAsset = newAsset;
            newAsset->SetName(stub->mName);

            // Auto-assign the material that the source aiMesh referenced. Runs
            // before the explicit user-selected-Material override below so the
            // user's manual pick still wins.
            if (meshMode && meshOpts->mImportMaterials && matScene != nullptr && !materialList.empty() &&
                (typeId == StaticMesh::GetStaticType() || typeId == SkeletalMesh::GetStaticType()))
            {
                int32_t mi = meshIndices[i];
                if (mi >= 0 && (uint32_t)mi < matScene->mNumMeshes)
                {
                    uint32_t matIdx = matScene->mMeshes[mi]->mMaterialIndex;
                    if (matIdx < materialList.size() && materialList[matIdx] != nullptr)
                    {
                        if (newAsset->Is(StaticMesh::ClassRuntimeId()))
                            newAsset->As<StaticMesh>()->SetMaterial(materialList[matIdx]);
                        else if (newAsset->Is(SkeletalMesh::ClassRuntimeId()))
                            newAsset->As<SkeletalMesh>()->SetMaterial(materialList[matIdx]);
                    }
                }
            }

            // If a StaticMesh/SkeletalMesh is being imported, and there is a selected material, then assign
            // the material to that static mesh.
            if (newAsset != nullptr &&
                (newAsset->Is(StaticMesh::ClassRuntimeId()) || newAsset->Is(SkeletalMesh::ClassRuntimeId())) &&
                GetEditorState()->GetSelectedAsset() != nullptr &&
                GetEditorState()->GetSelectedAsset()->Is(Material::ClassRuntimeId()))
            {
                Material* material = GetEditorState()->GetSelectedAsset()->As<Material>();

                if (newAsset->Is(StaticMesh::ClassRuntimeId()))
                {
                    StaticMesh* mesh = newAsset->As<StaticMesh>();
                    mesh->SetMaterial(material);
                }
                else if (newAsset->Is(SkeletalMesh::ClassRuntimeId()))
                {
                    SkeletalMesh* mesh = newAsset->As<SkeletalMesh>();
                    mesh->SetMaterial(material);
                }
            }

            // Skip auto-save when a non-POT texture is parked in the fixup
            // modal -- mPixels is empty and Texture::SaveStream would assert
            // (srcLen mismatch). The modal calls SaveAsset itself after
            // Pad / Resize finalizes the buffer. Cancel deletes the asset
            // so no .oct needs to land in either branch.
            // Same for a non-44.1 kHz SoundWave parked in its fixup modal: the
            // asset is valid, but the modal saves once after Resample / Keep.
            if (!TextureImportFixupModal::Get()->IsAwaitingFixup(newAsset) &&
                !SoundWaveImportFixupModal::Get()->IsAwaitingFixup(newAsset))
            {
                if (EditorProgress::IsActive())
                {
                    EditorProgress::SetStatus(("Saving " + assetName + "...").c_str());
                }
                AssetManager::Get()->SaveAsset(*stub);
            }

            retAsset = newAsset;

            // Fire OnAssetImported hook
            EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
            if (hookMgr != nullptr) hookMgr->FireOnAssetImported(stub->mName.c_str());
        }
        else
        {
            LogError("Failed to import asset.");

            delete newAsset;
            newAsset = nullptr;
        }
    }

    return retAsset;
}

Asset* ActionManager::ImportAssetCombined(const std::string& path, const std::string& overrideBaseName, const MeshImportOptions* meshOpts)
{
    // "As Single Object" import: collapse every non-collision primitive in the
    // file into ONE mesh asset. Skinned if any primitive has bones.
    Asset* retAsset = nullptr;

    std::string filename = path;
    size_t lastSlashIdx = filename.find_last_of("/\\");
    if (lastSlashIdx != std::string::npos)
    {
        filename = filename.substr(lastSlashIdx + 1);
    }

    int32_t dotIndex = int32_t(filename.find_last_of('.'));
    if (dotIndex < 0)
    {
        LogError("Failed to import asset. Path has no extension.");
        return nullptr;
    }

    std::string extension = filename.substr(dotIndex, filename.size() - dotIndex);
    for (char& c : extension) c = (char)tolower((unsigned char)c);

    if (!IsMeshImportExtension(extension))
    {
        LogError("ImportAssetCombined called with non-mesh file: %s", path.c_str());
        return nullptr;
    }

    std::string importDir;
    {
        size_t slashPos = path.find_last_of("/\\");
        importDir = (slashPos != std::string::npos) ? path.substr(0, slashPos + 1) : std::string("./");
    }

    // Peek the scene once to decide skeletal-vs-static for the combined output.
    Assimp::Importer probe;
    const aiScene* scene = probe.ReadFile(path.c_str(), aiProcess_FlipUVs);
    if (scene == nullptr || scene->mNumMeshes == 0)
    {
        LogError("Failed to import asset. Empty or unreadable mesh file: %s", path.c_str());
        return nullptr;
    }

    bool anySkinned = false;
    bool anyRenderable = false;
    for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
    {
        if (IsAiCollisionMesh(scene->mMeshes[m]))
            continue;
        anyRenderable = true;
        if (scene->mMeshes[m]->HasBones())
        {
            anySkinned = true;
        }
    }
    if (!anyRenderable)
    {
        LogError("Failed to import asset. No renderable meshes in file: %s", path.c_str());
        return nullptr;
    }

    TypeId typeId = anySkinned ? SkeletalMesh::GetStaticType() : StaticMesh::GetStaticType();

    // Same clash gate as ImportAsset() -- block a re-import that would silently
    // rebind references onto an asset of the wrong type.
    if (overrideBaseName.empty())
    {
        std::string sourceBaseName = filename.substr(0, dotIndex);
        AssetStub* existingStub = AssetManager::Get()->GetAssetStub(sourceBaseName + ".oct");
        if (existingStub != nullptr && existingStub->mType != typeId)
        {
            EditorState::PendingImportClash clash;
            clash.mSourcePath = path;
            clash.mOriginalBaseName = sourceBaseName;
            clash.mProposedName = SuggestUnusedAssetBaseName(sourceBaseName);
            const char* existingName = Asset::GetNameFromTypeId(existingStub->mType);
            const char* importName = Asset::GetNameFromTypeId(typeId);
            clash.mExistingTypeName = existingName ? existingName : "Asset";
            clash.mImportTypeName = importName ? importName : "Asset";
            clash.mCombined = true;
            if (meshOpts != nullptr)
            {
                clash.mMeshOpts = *meshOpts;
                clash.mHasMeshOpts = true;
            }
            GetEditorState()->mPendingImportClashes.push_back(clash);
            return nullptr;
        }
    }

    // Mesh-Import options: subdir + pre-built MaterialLite/Texture asset graph.
    AssetDir* baseDir = GetEditorState()->GetAssetDirectory();
    AssetDir* targetDir = baseDir;
    std::vector<MaterialLite*> materialList;
    if (meshOpts != nullptr)
    {
        std::string stem = filename.substr(0, dotIndex);

        if (meshOpts->mPlaceInSubdirectory && baseDir != nullptr)
        {
            targetDir = baseDir->CreateSubdirectory(stem);
            if (targetDir == nullptr)
            {
                targetDir = baseDir;
            }
        }

        if (meshOpts->mImportMaterials)
        {
            MaterialImportContext matCtx;
            matCtx.mTargetDir              = targetDir;
            matCtx.mImportDir              = importDir;
            matCtx.mAssetNameStem          = stem;
            matCtx.mUserPrefix             = meshOpts->mPrefix;
            matCtx.mDefaultShadingModel    = meshOpts->mDefaultShadingModel;
            matCtx.mDefaultVertexColorMode = meshOpts->mDefaultVertexColorMode;
            matCtx.mImportMaterials        = true;
            matCtx.mImportTextures         = meshOpts->mImportTextures;
            std::unordered_map<std::string, Texture*> texCache;
            std::set<uint32_t> allIndices;
            materialList = ImportSceneMaterials(scene, allIndices, matCtx, texCache);
        }
    }

    ImportOptions options;
    options.SetOptionValue("combineMeshes", true);

    Asset* newAsset = Asset::CreateInstance(typeId);

    std::string assetName = overrideBaseName.empty() ? filename.substr(0, dotIndex) : overrideBaseName;
    newAsset->SetName(assetName);

    bool success = newAsset->Import(path, &options);

    if (success)
    {
        assetName = newAsset->GetName();

        AssetDir* assetDir = (meshOpts != nullptr) ? targetDir : GetEditorState()->GetAssetDirectory();
        std::string outFilename = assetName + ".oct";

        Asset* oldAsset = FetchAsset(assetName.c_str());
        if (oldAsset != nullptr)
        {
            if (GetEditorState()->GetInspectedObject() == oldAsset)
            {
                GetEditorState()->InspectObject(nullptr, true);
            }
        }

#if ASSET_LIVE_REF_TRACKING
        if (oldAsset != nullptr)
        {
            AssetRef::ReplaceReferencesToAsset(oldAsset, newAsset);
        }
#endif

        bool purged = AssetManager::Get()->PurgeAsset(assetName.c_str());
        if (purged)
        {
            LogWarning("Reimporting asset");
        }

        AssetStub* stub = AssetManager::Get()->RegisterAsset(outFilename, newAsset->GetType(), assetDir, nullptr, false);
        stub->mAsset = newAsset;
        newAsset->SetName(stub->mName);

        // Auto-bind the combined mesh's top-level material to the source aiMesh's
        // material slot. "Largest non-collision mesh wins" because a combined
        // StaticMesh has exactly one material slot; SkeletalMesh additionally
        // gets per-section material wiring below.
        if (meshOpts != nullptr && meshOpts->mImportMaterials && !materialList.empty())
        {
            int32_t bestMatIdx = -1;
            uint32_t bestVerts = 0;
            for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
            {
                if (IsAiCollisionMesh(scene->mMeshes[m]))
                    continue;
                uint32_t v = scene->mMeshes[m]->mNumVertices;
                if (v > bestVerts) { bestVerts = v; bestMatIdx = (int32_t)scene->mMeshes[m]->mMaterialIndex; }
            }
            if (bestMatIdx >= 0 && (uint32_t)bestMatIdx < materialList.size() && materialList[bestMatIdx] != nullptr)
            {
                if (newAsset->Is(StaticMesh::ClassRuntimeId()))
                    newAsset->As<StaticMesh>()->SetMaterial(materialList[bestMatIdx]);
                else if (newAsset->Is(SkeletalMesh::ClassRuntimeId()))
                    newAsset->As<SkeletalMesh>()->SetMaterial(materialList[bestMatIdx]);
            }

            // SkeletalMesh::CreateCombined builds one section per usable renderable
            // mesh, in source-scene order (collision-skip + zero-vert/face-skip).
            // Re-derive that exact iteration here so per-section materials map 1:1.
            if (newAsset->Is(SkeletalMesh::ClassRuntimeId()))
            {
                SkeletalMesh* skMesh = newAsset->As<SkeletalMesh>();
                uint32_t sec = 0;
                for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
                {
                    const aiMesh* aMesh = scene->mMeshes[m];
                    if (IsAiCollisionMesh(aMesh)) continue;
                    if (aMesh->mNumVertices == 0 || aMesh->mNumFaces == 0) continue;
                    if (sec >= skMesh->GetNumSections()) break;
                    uint32_t mi = aMesh->mMaterialIndex;
                    if (mi < materialList.size() && materialList[mi] != nullptr)
                    {
                        skMesh->SetSectionMaterial(sec, materialList[mi]);
                    }
                    ++sec;
                }
            }
        }

        if (newAsset != nullptr &&
            (newAsset->Is(StaticMesh::ClassRuntimeId()) || newAsset->Is(SkeletalMesh::ClassRuntimeId())) &&
            GetEditorState()->GetSelectedAsset() != nullptr &&
            GetEditorState()->GetSelectedAsset()->Is(Material::ClassRuntimeId()))
        {
            Material* material = GetEditorState()->GetSelectedAsset()->As<Material>();

            if (newAsset->Is(StaticMesh::ClassRuntimeId()))
            {
                StaticMesh* mesh = newAsset->As<StaticMesh>();
                mesh->SetMaterial(material);
            }
            else if (newAsset->Is(SkeletalMesh::ClassRuntimeId()))
            {
                SkeletalMesh* mesh = newAsset->As<SkeletalMesh>();
                mesh->SetMaterial(material);
            }
        }

        AssetManager::Get()->SaveAsset(*stub);

        retAsset = newAsset;

        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnAssetImported(stub->mName.c_str());
    }
    else
    {
        LogError("Failed to import combined asset.");
        delete newAsset;
        newAsset = nullptr;
    }

    return retAsset;
}

void ActionManager::ImportTinyLLMModel()
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot import asset. No project loaded.");
        return;
    }

    std::vector<std::string> filePaths = SYS_OpenFileDialog();

    for (const std::string& path : filePaths)
    {
        // Get filename without path
        std::string filename = path;
        size_t lastSlashIdx = filename.find_last_of("/\\");
        if (lastSlashIdx != std::string::npos)
        {
            filename = filename.substr(lastSlashIdx + 1);
        }

        int32_t dotIndex = int32_t(filename.find_last_of('.'));
        std::string assetName = filename.substr(0, dotIndex);

        // Create TinyLLMAsset
        TinyLLMAsset* newAsset = new TinyLLMAsset();
        newAsset->SetName(assetName);

        bool success = newAsset->Import(path, nullptr);

        if (success)
        {
            AssetDir* assetDir = GetEditorState()->GetAssetDirectory();
            std::string octFilename = assetName + ".oct";

            AssetStub* stub = AssetManager::Get()->RegisterAsset(octFilename, newAsset->GetType(), assetDir, nullptr, false);
            stub->mAsset = newAsset;
            newAsset->SetName(stub->mName);
            AssetManager::Get()->SaveAsset(*stub);

            LogDebug("Imported TinyLLM model: %s", assetName.c_str());
        }
        else
        {
            LogError("Failed to import TinyLLM model.");
            delete newAsset;
        }
    }
}

void ActionManager::ImportTinyLLMTokenizer()
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot import asset. No project loaded.");
        return;
    }

    std::vector<std::string> filePaths = SYS_OpenFileDialog();

    for (const std::string& path : filePaths)
    {
        // Get filename without path
        std::string filename = path;
        size_t lastSlashIdx = filename.find_last_of("/\\");
        if (lastSlashIdx != std::string::npos)
        {
            filename = filename.substr(lastSlashIdx + 1);
        }

        int32_t dotIndex = int32_t(filename.find_last_of('.'));
        std::string assetName = filename.substr(0, dotIndex);

        // Create TinyLLMTokenizerAsset
        TinyLLMTokenizerAsset* newAsset = new TinyLLMTokenizerAsset();
        newAsset->SetName(assetName);

        bool success = newAsset->Import(path, nullptr);

        if (success)
        {
            AssetDir* assetDir = GetEditorState()->GetAssetDirectory();
            std::string octFilename = assetName + ".oct";

            AssetStub* stub = AssetManager::Get()->RegisterAsset(octFilename, newAsset->GetType(), assetDir, nullptr, false);
            stub->mAsset = newAsset;
            newAsset->SetName(stub->mName);
            AssetManager::Get()->SaveAsset(*stub);

            LogDebug("Imported TinyLLM tokenizer: %s", assetName.c_str());
        }
        else
        {
            LogError("Failed to import TinyLLM tokenizer.");
            delete newAsset;
        }
    }
}

static std::string GetFixedFilename(const char* name, const char* prefix)
{
    std::string nameStr = name;
    size_t extPeriod = nameStr.find_last_of('.');
    if (extPeriod != std::string::npos)
    {
        nameStr = nameStr.substr(0, extPeriod);
    }

    if (nameStr.substr(0, 2) != prefix)
    {
        nameStr = prefix + nameStr;
    }

    return nameStr;
}

static std::string SanitizeCppIdentifier(const std::string& name)
{
    std::string result = name;
    for (char& c : result)
    {
        if (!isalnum(c) && c != '_')
            c = '_';
    }
    if (!result.empty() && isdigit(result[0]))
        result = "_" + result;
    return result;
}

static void ConvertFileToByteString(
    const std::string& filePath,
    const std::string& name,
    std::string& outString,
    uint32_t& outSize,
    bool obfuscate)
{
    Stream stream;

    stream.ReadFile(filePath.c_str(), false);
    outSize = uint32_t(stream.GetSize());
    char* data = stream.GetData();

    // Static Build: the embedded arrays get the same treatment as the loose
    // files, otherwise ticking both Embedded and Static would ship the scripts
    // as readable text inside the binary. Asset::LoadEmbedded and
    // ScriptUtils::RunScript decode these back out at load time.
    char* encoded = nullptr;
    uint32_t encodedSize = 0;

    if (obfuscate &&
        data != nullptr &&
        ContentObfuscation::Encode(data, outSize, &encoded, &encodedSize))
    {
        data = encoded;
        outSize = encodedSize;
    }

    outString.clear();
    outString.reserve(2048);

    std::string assetDataVar = name;
    outString += "extern const char ";
    outString += assetDataVar;
    outString += "[] = \n{\n";

    for (uint32_t byte = 0; byte < outSize; ++byte)
    {
        char byteString[8] = {};
        sprintf(byteString, "'\\x%02X',", uint8_t(data[byte]));

        outString += byteString;

        if (byte % 8 == 7)
        {
            outString += "\n";
        }
    }

    // C++ rejects zero-size const arrays (error C2466). When ReadFile fails
    // (file missing, locked, cook path wrong, …) the byte loop runs zero
    // times and we'd emit `extern const char Foo[] = { };` — which then
    // breaks the packaged Standalone build with C2466. Emit a single null
    // sentinel so the array is legal. The runtime keeps the real size
    // (outSize, still 0) in EmbeddedFile and never reads from the sentinel,
    // so missing assets degrade gracefully to "unloadable" rather than
    // failing the entire build. Log loudly so the bad asset is visible.
    if (outSize == 0)
    {
        LogWarning("EmbeddedAssets: '%s' could not be read (path='%s'); "
                   "emitting empty placeholder. The packaged build will "
                   "succeed but this asset will be unavailable at runtime.",
                   name.c_str(), filePath.c_str());
        outString += "'\\x00'";
    }

    outString += "\n};\n\n";

    free(encoded);
}

static void ParseGltfExtrasFromDoc(const rapidjson::Document& doc, std::unordered_map<std::string, PolyphaseNodeExtras>& result)
{
    if (!doc.HasMember("nodes") || !doc["nodes"].IsArray())
    {
        return;
    }

    const rapidjson::Value& nodes = doc["nodes"];
    for (rapidjson::SizeType i = 0; i < nodes.Size(); ++i)
    {
        const rapidjson::Value& node = nodes[i];
        if (!node.HasMember("name") || !node["name"].IsString())
            continue;
        if (!node.HasMember("extras") || !node["extras"].IsObject())
            continue;

        std::string nodeName = node["name"].GetString();
        const rapidjson::Value& extras = node["extras"];

        PolyphaseNodeExtras data;
        bool hasPolyphaseData = false;

        // New mesh_type string property
        if (extras.HasMember("mesh_type") && extras["mesh_type"].IsString())
        {
            std::string mt = extras["mesh_type"].GetString();
            if (mt == "Node3D")
                data.mMeshType = PolyphaseMeshType::Node3D;
            else if (mt == "InstancedMesh")
                data.mMeshType = PolyphaseMeshType::InstancedMesh;
            else
                data.mMeshType = PolyphaseMeshType::StaticMesh;
            hasPolyphaseData = true;
        }
        else
        {
            // Backward compat: check old instance_mesh / static_mesh bools
            bool instanceMesh = false;
            bool hasLegacy = false;

            if (extras.HasMember("instance_mesh") && extras["instance_mesh"].IsBool())
            {
                instanceMesh = extras["instance_mesh"].GetBool();
                hasLegacy = true;
            }
            else if (extras.HasMember("instance_mesh") && extras["instance_mesh"].IsInt())
            {
                instanceMesh = (extras["instance_mesh"].GetInt() != 0);
                hasLegacy = true;
            }

            if (extras.HasMember("static_mesh") && extras["static_mesh"].IsBool())
            {
                hasLegacy = true;
            }
            else if (extras.HasMember("static_mesh") && extras["static_mesh"].IsInt())
            {
                hasLegacy = true;
            }

            if (hasLegacy)
            {
                data.mMeshType = instanceMesh ? PolyphaseMeshType::InstancedMesh : PolyphaseMeshType::StaticMesh;
                hasPolyphaseData = true;
            }
        }

        // Dual-key support: prefer "polyphase_*" keys, fall back to "octave_*" for backwards compat
        {
            const char* assetKey = extras.HasMember("polyphase_asset") ? "polyphase_asset" : "octave_asset";
            if (extras.HasMember(assetKey) && extras[assetKey].IsString())
            {
                data.mAssetName = extras[assetKey].GetString();
                if (!data.mAssetName.empty())
                    hasPolyphaseData = true;
            }
        }

        {
            const char* uuidKey = extras.HasMember("polyphase_asset_uuid") ? "polyphase_asset_uuid" : "octave_asset_uuid";
            if (extras.HasMember(uuidKey) && extras[uuidKey].IsString())
            {
                data.mAssetUuid = strtoull(extras[uuidKey].GetString(), nullptr, 10);
                if (data.mAssetUuid != 0)
                    hasPolyphaseData = true;
            }
        }

        {
            const char* scriptKey = extras.HasMember("polyphase_script") ? "polyphase_script" : "octave_script";
            if (extras.HasMember(scriptKey) && extras[scriptKey].IsString())
            {
                data.mScriptPath = extras[scriptKey].GetString();
                if (!data.mScriptPath.empty())
                    hasPolyphaseData = true;
            }
        }

        {
            const char* camKey = extras.HasMember("polyphase_main_camera") ? "polyphase_main_camera" : "octave_main_camera";
            if (extras.HasMember(camKey) && extras[camKey].IsBool())
            {
                data.mMainCamera = extras[camKey].GetBool();
                if (data.mMainCamera)
                    hasPolyphaseData = true;
            }
            else if (extras.HasMember(camKey) && extras[camKey].IsInt())
            {
                data.mMainCamera = (extras[camKey].GetInt() != 0);
                if (data.mMainCamera)
                    hasPolyphaseData = true;
            }
        }

        {
            const char* propsKey = extras.HasMember("polyphase_script_props") ? "polyphase_script_props" : "octave_script_props";
            if (extras.HasMember(propsKey) && extras[propsKey].IsString())
            {
                data.mScriptPropsJson = extras[propsKey].GetString();
            }
        }
        {
            const char* propsTypesKey = extras.HasMember("polyphase_script_props_types") ? "polyphase_script_props_types" : "octave_script_props_types";
            if (extras.HasMember(propsTypesKey) && extras[propsTypesKey].IsString())
            {
                data.mScriptPropsTypesJson = extras[propsTypesKey].GetString();
            }
        }

        {
            const char* matKey = extras.HasMember("polyphase_material_type") ? "polyphase_material_type" : "octave_material_type";
            if (extras.HasMember(matKey) && extras[matKey].IsString())
            {
                data.mMaterialType = extras[matKey].GetString();
                hasPolyphaseData = true;
            }
        }

        // Existing-material override: assign a project Material by name/path.
        {
            const char* mpKey = extras.HasMember("polyphase_material") ? "polyphase_material"
                              : extras.HasMember("material_path") ? "material_path"
                              : extras.HasMember("octave_material") ? "octave_material" : nullptr;
            if (mpKey && extras[mpKey].IsString())
            {
                data.mMaterialPath = extras[mpKey].GetString();
                if (!data.mMaterialPath.empty())
                    hasPolyphaseData = true;
            }
        }

        // Per-node collision override (accepts bool or int; polyphase_* or bare key).
        {
            const char* colKey = extras.HasMember("polyphase_collision") ? "polyphase_collision"
                               : extras.HasMember("collision") ? "collision" : nullptr;
            if (colKey && extras[colKey].IsBool())
            {
                data.mCollision = extras[colKey].GetBool() ? 1 : 0;
                hasPolyphaseData = true;
            }
            else if (colKey && extras[colKey].IsInt())
            {
                data.mCollision = (extras[colKey].GetInt() != 0) ? 1 : 0;
                hasPolyphaseData = true;
            }
        }

        // Per-node hidden/visibility override.
        {
            const char* hidKey = extras.HasMember("polyphase_hidden") ? "polyphase_hidden"
                               : extras.HasMember("hidden") ? "hidden" : nullptr;
            if (hidKey && extras[hidKey].IsBool())
            {
                data.mHidden = extras[hidKey].GetBool() ? 1 : 0;
                hasPolyphaseData = true;
            }
            else if (hidKey && extras[hidKey].IsInt())
            {
                data.mHidden = (extras[hidKey].GetInt() != 0) ? 1 : 0;
                hasPolyphaseData = true;
            }
        }

        if (hasPolyphaseData)
        {
            LogDebug("PolyphaseExtras: node='%s' asset='%s' uuid=%llu meshType=%d script='%s'",
                nodeName.c_str(), data.mAssetName.c_str(), data.mAssetUuid,
                (int)data.mMeshType, data.mScriptPath.c_str());
            result[nodeName] = data;
        }
    }
}

static Property* FindScriptProperty(Script* script, const char* name)
{
    std::vector<Property>& props = script->GetScriptProperties();
    for (uint32_t i = 0; i < props.size(); ++i)
    {
        if (props[i].mName == name)
            return &props[i];
    }
    return nullptr;
}

static void ApplyScriptPropertyOverrides(Node* node, const PolyphaseNodeExtras& extras)
{
    if (extras.mScriptPropsJson.empty() || extras.mScriptPropsTypesJson.empty())
        return;

    Script* script = node->GetScript();
    if (script == nullptr)
        return;

    rapidjson::Document propsDoc;
    propsDoc.Parse(extras.mScriptPropsJson.c_str());
    if (propsDoc.HasParseError() || !propsDoc.IsObject())
        return;

    rapidjson::Document typesDoc;
    typesDoc.Parse(extras.mScriptPropsTypesJson.c_str());
    if (typesDoc.HasParseError() || !typesDoc.IsObject())
        return;

    for (auto it = propsDoc.MemberBegin(); it != propsDoc.MemberEnd(); ++it)
    {
        const char* key = it->name.GetString();

        if (!typesDoc.HasMember(key) || !typesDoc[key].IsInt())
            continue;

        int datumTypeInt = typesDoc[key].GetInt();
        const rapidjson::Value& val = it->value;

        Property* prop = FindScriptProperty(script, key);
        if (prop == nullptr || prop->mType != static_cast<DatumType>(datumTypeInt))
            continue;

        switch (static_cast<DatumType>(datumTypeInt))
        {
        case DatumType::Integer:
            if (val.IsInt()) prop->SetInteger((int32_t)val.GetInt());
            break;
        case DatumType::Float:
            if (val.IsNumber()) prop->SetFloat((float)val.GetDouble());
            break;
        case DatumType::Bool:
            if (val.IsBool()) prop->SetBool(val.GetBool());
            break;
        case DatumType::String:
            if (val.IsString()) prop->SetString(val.GetString());
            break;
        case DatumType::Vector2D:
            if (val.IsArray() && val.Size() >= 2)
            {
                glm::vec2 v((float)val[0].GetDouble(), (float)val[1].GetDouble());
                prop->SetVector2D(v);
            }
            break;
        case DatumType::Vector:
            if (val.IsArray() && val.Size() >= 3)
            {
                glm::vec3 v((float)val[0].GetDouble(), (float)val[1].GetDouble(), (float)val[2].GetDouble());
                prop->SetVector(v);
            }
            break;
        case DatumType::Color:
            if (val.IsArray() && val.Size() >= 4)
            {
                glm::vec4 v((float)val[0].GetDouble(), (float)val[1].GetDouble(),
                            (float)val[2].GetDouble(), (float)val[3].GetDouble());
                prop->SetColor(v);
            }
            break;
        case DatumType::Asset:
            if (val.IsString())
            {
                Asset* asset = AssetManager::Get()->LoadAsset(val.GetString());
                prop->SetAsset(asset);
            }
            break;
        case DatumType::Byte:
            if (val.IsInt()) prop->SetByte((uint8_t)val.GetInt());
            break;
        case DatumType::Short:
            if (val.IsInt()) prop->SetShort((int16_t)val.GetInt());
            break;
        default:
            break;
        }
    }
}

static std::unordered_map<std::string, PolyphaseNodeExtras> ParseGltfExtras(const std::string& filePath)
{
    std::unordered_map<std::string, PolyphaseNodeExtras> result;

    int32_t dotIndex = int32_t(filePath.find_last_of('.'));
    std::string extension = filePath.substr(dotIndex, filePath.size() - dotIndex);

    Stream stream;
    if (!stream.ReadFile(filePath.c_str(), false))
    {
        LogWarning("ParseGltfExtras: Failed to read file %s", filePath.c_str());
        return result;
    }

    std::string jsonStr;

    if (extension == ".glb")
    {
        // GLB format: 12-byte header, then chunks
        // Header: magic(4) + version(4) + length(4)
        // Each chunk: chunkLength(4) + chunkType(4) + chunkData(chunkLength)
        // First chunk is JSON (type 0x4E4F534A)
        const char* rawData = stream.GetData();
        uint32_t fileSize = stream.GetSize();

        if (fileSize < 20) // 12 header + 8 chunk header minimum
        {
            LogWarning("ParseGltfExtras: GLB file too small %s", filePath.c_str());
            return result;
        }

        uint32_t jsonChunkLength;
        memcpy(&jsonChunkLength, rawData + 12, sizeof(uint32_t));

        uint32_t jsonChunkType;
        memcpy(&jsonChunkType, rawData + 16, sizeof(uint32_t));

        if (jsonChunkType != 0x4E4F534A) // "JSON" in little-endian
        {
            LogWarning("ParseGltfExtras: First GLB chunk is not JSON in %s", filePath.c_str());
            return result;
        }

        if (20 + jsonChunkLength > fileSize)
        {
            LogWarning("ParseGltfExtras: GLB JSON chunk exceeds file size in %s", filePath.c_str());
            return result;
        }

        jsonStr.assign(rawData + 20, jsonChunkLength);
    }
    else
    {
        // .gltf text JSON
        jsonStr.assign(stream.GetData(), stream.GetSize());
    }

    rapidjson::Document doc;
    doc.Parse(jsonStr.c_str());

    if (doc.HasParseError() || !doc.IsObject())
    {
        LogWarning("ParseGltfExtras: Failed to parse JSON from %s", filePath.c_str());
        return result;
    }

    ParseGltfExtrasFromDoc(doc, result);

    return result;
}

static void ApplyMaterialTypeOverride(StaticMesh* mesh, const std::string& materialType)
{
    if (mesh == nullptr)
        return;

    Material* mat = mesh->GetMaterial();
    if (mat == nullptr || !mat->IsLite())
        return;

    MaterialLite* matLite = static_cast<MaterialLite*>(mat);

    if (materialType == "UNLIT")
    {
        matLite->SetShadingModel(ShadingModel::Unlit);
    }
    else if (materialType == "LIT")
    {
        matLite->SetShadingModel(ShadingModel::Lit);
    }
    else if (materialType == "VERTEX_COLOR")
    {
        matLite->SetVertexColorMode(VertexColorMode::Modulate);
    }
}

static void ApplyMaterialOverride(Node* node, const std::string& matPath)
{
    if (node == nullptr || matPath.empty())
        return;

    Mesh3D* mesh = node->As<Mesh3D>();
    if (mesh == nullptr)
        return;   // Node3D etc. have no material slot

    Material* mat = nullptr;
    Asset* a = AssetManager::Get()->LoadAssetByPath(matPath);
    if (a)
        mat = a->As<Material>();
    if (mat == nullptr)
        mat = LoadAsset<Material>(matPath);

    if (mat)
        mesh->SetMaterialOverride(mat);
    else
        LogWarning("PolyphaseExtras: material '%s' not found for node '%s'",
                   matPath.c_str(), node->GetName().c_str());
}

static void SpawnAiNode(aiNode* node, Node* root, const glm::mat4& parentTransform, const std::vector<StaticMesh*>& meshList, const SceneImportOptions& options, const std::unordered_map<std::string, PolyphaseNodeExtras>& extrasMap)
{
    if (node == nullptr || root == nullptr)
        return;

    glm::mat4 transform = parentTransform * glm::transpose(glm::make_mat4(&node->mTransformation.a1));

    std::string nodeName = node->mName.C_Str();

    PolyphaseNodeExtras extras;
    if (options.mApplyGltfExtras)
    {
        auto octIt = extrasMap.find(nodeName);
        if (octIt != extrasMap.end())
        {
            extras = octIt->second;
        }
    }

    // Per-node collision override; -1 (unset) falls back to the import default.
    const bool enableCol = (extras.mCollision >= 0) ? (extras.mCollision != 0)
                                                    : options.mEnableCollision;

    // Resolve asset from extras (UUID first, then name)
    StaticMesh* assetMesh = nullptr;
    if (options.mApplyGltfExtras)
    {
        if (extras.mAssetUuid != 0 || !extras.mAssetName.empty())
        {
            LogDebug("PolyphaseExtras: Resolving asset for node '%s' — uuid=%llu name='%s'",
                nodeName.c_str(), extras.mAssetUuid, extras.mAssetName.c_str());
        }

        if (extras.mAssetUuid != 0)
        {
            Asset* a = AssetManager::Get()->GetAssetByUuid(extras.mAssetUuid);
            if (a)
            {
                assetMesh = a->As<StaticMesh>();
                LogDebug("PolyphaseExtras: UUID lookup SUCCESS for node '%s' -> asset '%s'",
                    nodeName.c_str(), a->GetName().c_str());
            }
            else
            {
                LogWarning("PolyphaseExtras: Could not find asset by UUID %llu for node '%s'", extras.mAssetUuid, nodeName.c_str());
            }
        }

        if (assetMesh == nullptr && !extras.mAssetName.empty())
        {
            // Try path-based lookup first (e.g. "Assets/Models/SM_Cube"), then name-based
            LogDebug("PolyphaseExtras: Trying path lookup '%s' for node '%s'", extras.mAssetName.c_str(), nodeName.c_str());
            Asset* a = AssetManager::Get()->LoadAssetByPath(extras.mAssetName);
            if (a)
            {
                assetMesh = a->As<StaticMesh>();
                LogDebug("PolyphaseExtras: Path lookup SUCCESS -> '%s' (type=%s)",
                    a->GetName().c_str(), Asset::GetNameFromTypeId(a->GetType()));
            }
            else
            {
                LogDebug("PolyphaseExtras: Path lookup FAILED, trying name lookup '%s'", extras.mAssetName.c_str());
                assetMesh = LoadAsset<StaticMesh>(extras.mAssetName);
                if (assetMesh)
                {
                    LogDebug("PolyphaseExtras: Name lookup SUCCESS -> '%s'", assetMesh->GetName().c_str());
                }
            }

            if (assetMesh == nullptr)
            {
                LogWarning("PolyphaseExtras: Could not load asset '%s' for node '%s'", extras.mAssetName.c_str(), nodeName.c_str());
            }
        }
    }

    if (node->mNumMeshes > 0)
    {
        for (uint32_t i = 0; i < node->mNumMeshes; ++i)
        {
            uint32_t meshIndex = node->mMeshes[i];
            StaticMesh* meshToUse = assetMesh ? assetMesh : meshList[meshIndex];

            Node* newNode = nullptr;

            switch (extras.mMeshType)
            {
            case PolyphaseMeshType::Node3D:
            {
                Node3D* newNode3D = root->CreateChild<Node3D>();
                newNode3D->SetTransform(transform);
                newNode3D->SetName(nodeName);
                newNode = newNode3D;
                break;
            }
            case PolyphaseMeshType::InstancedMesh:
            {
                InstancedMesh3D* newInst = root->CreateChild<InstancedMesh3D>();
                newInst->SetStaticMesh(meshToUse);
                newInst->SetTransform(transform);
                newInst->SetName(nodeName);
                newInst->EnableCastShadows(true);
                newInst->SetBakeLighting(true);
                newInst->EnableCollision(enableCol);
                {
                    MeshInstanceData data;
                    glm::vec3 skew;
                    glm::vec4 perspective;
                    glm::quat rotation;
                    glm::vec3 scale;
                    glm::vec3 translation;
                    glm::decompose(transform, scale, rotation, translation, skew, perspective);
   
                    newInst->SetInstanceData({ data });
                }
                newNode = newInst;
                break;
            }
            case PolyphaseMeshType::StaticMesh:
            default:
            {
                StaticMesh3D* newMesh = root->CreateChild<StaticMesh3D>();
                newMesh->SetStaticMesh(meshToUse);
                newMesh->SetUseTriangleCollision(meshToUse->IsTriangleCollisionMeshEnabled());
                newMesh->SetTransform(transform);
                newMesh->SetName(nodeName);
                newMesh->EnableCastShadows(true);
                newMesh->SetBakeLighting(true);
                newMesh->SetUseTriangleCollision(true);
                newMesh->EnableCollision(enableCol);
                newNode = newMesh;
                break;
            }
            }

            if (!assetMesh && !extras.mMaterialType.empty())
            {
                ApplyMaterialTypeOverride(meshToUse, extras.mMaterialType);
            }

            if (newNode != nullptr)
            {
                if (extras.mHidden >= 0)
                    newNode->SetVisible(extras.mHidden == 0);
                ApplyMaterialOverride(newNode, extras.mMaterialPath);
                if (!extras.mScriptPath.empty())
                {
                    newNode->SetScriptFile(extras.mScriptPath);
                    ApplyScriptPropertyOverrides(newNode, extras);
                }
            }
        }
    }
    else if (options.mApplyGltfExtras && (!extras.mAssetName.empty() || extras.mAssetUuid != 0))
    {
        // Node has no embedded mesh but has a polyphase_asset reference
        Node* newNode = nullptr;

        switch (extras.mMeshType)
        {
        case PolyphaseMeshType::Node3D:
        {
            Node3D* newNode3D = root->CreateChild<Node3D>();
            newNode3D->SetTransform(transform);
            newNode3D->SetName(nodeName);
            newNode = newNode3D;
            break;
        }
        case PolyphaseMeshType::InstancedMesh:
        {
            if (assetMesh != nullptr)
            {
                InstancedMesh3D* newInst = root->CreateChild<InstancedMesh3D>();
                newInst->SetStaticMesh(assetMesh);
                newInst->SetTransform(transform);
                newInst->SetName(nodeName);
                newInst->EnableCastShadows(true);
                newInst->SetBakeLighting(true);
                newInst->EnableCollision(enableCol);
                MeshInstanceData data;
                glm::vec3 skew;
                glm::vec4 perspective;
                glm::quat rotation;
                glm::vec3 scale;
                glm::vec3 translation;
                glm::decompose(transform, scale, rotation, translation, skew, perspective);
       /*         data.mPosition = translation;
                data.mRotation = glm::degrees(glm::eulerAngles(rotation));
                data.mScale = scale;*/
                newInst->SetInstanceData({ data });
				//newInst->SetPosition({ 0,0,0 });

                newNode = newInst;
            }
            break;
        }
        case PolyphaseMeshType::StaticMesh:
        default:
        {
            if (assetMesh != nullptr)
            {
                StaticMesh3D* newMesh = root->CreateChild<StaticMesh3D>();
                newMesh->SetStaticMesh(assetMesh);
                newMesh->SetUseTriangleCollision(assetMesh->IsTriangleCollisionMeshEnabled());
                newMesh->SetTransform(transform);
                newMesh->SetName(nodeName);
                newMesh->EnableCastShadows(true);
                newMesh->SetBakeLighting(true);
                newMesh->SetUseTriangleCollision(true);
                newMesh->EnableCollision(enableCol);
                newNode = newMesh;
            }
            break;
        }
        }

        if (newNode != nullptr)
        {
            if (extras.mHidden >= 0)
                newNode->SetVisible(extras.mHidden == 0);
            ApplyMaterialOverride(newNode, extras.mMaterialPath);
            if (!extras.mScriptPath.empty())
            {
                newNode->SetScriptFile(extras.mScriptPath);
                ApplyScriptPropertyOverrides(newNode, extras);
            }
        }
    }

    for (uint32_t i = 0; i < node->mNumChildren; ++i)
    {
        SpawnAiNode(node->mChildren[i], root, transform, meshList, options, extrasMap);
    }
}

static glm::mat4 GetNodeTransform(aiNode* node)
{
    aiMatrix4x4 transform;

    while (node)
    {
        transform = transform * node->mTransformation;
        node = node->mParent;
    }

    glm::mat4 gMat = glm::transpose(glm::make_mat4(&transform.a1));
    return gMat;
}

void ActionManager::ImportCamera(const CameraImportOptions& options)
{
    if (GetEngineState()->mProjectPath == "")
        return;
    World* world = GetWorld(0);
    std::string openPath = options.mFilePath;
    // Display the Open dialog box. 
    if (openPath != "")
    {
        std::string filename = openPath;
        int32_t dotIndex = int32_t(filename.find_last_of('.'));
        std::string extension = filename.substr(dotIndex, filename.size() - dotIndex);
        if (extension == ".glb" ||
            extension == ".gltf" ||
            extension == ".dae")
        {
            LogDebug("Begin camera import...");
            Assimp::Importer importer;
            const aiScene* scene = importer.ReadFile(filename, aiProcess_FlipUVs);
            if (scene == nullptr)
            {
                LogError("Failed to load scene file");
                return;
            }

            for (uint32_t i = 0; i < scene->mNumCameras; ++i)
            {
                aiCamera* aCamera = scene->mCameras[i];
				Node* rootNode = GetWorld(0)->GetRootNode();
                if(rootNode == nullptr)
                {
                    LogError("Failed to get root node from world");
					return;
				}
                Camera3D* newCamera = rootNode->CreateChild<Camera3D>();

                glm::mat4 camTransform(1);
                aiNode* camNode = scene->mRootNode->FindNode(aCamera->mName.C_Str());

                if (camNode)
                {
                    camTransform = GetNodeTransform(camNode);
                }
                float vfov = 2.0f * atanf(tanf(aCamera->mHorizontalFOV * 0.5f) / aCamera->mAspect);

                newCamera->SetFieldOfView(glm::degrees(vfov));
                newCamera->SetNearZ(aCamera->mClipPlaneNear);
                newCamera->SetFarZ(aCamera->mClipPlaneFar);
                newCamera->SetAspectRatio(aCamera->mAspect);

                newCamera->SetTransform(camTransform);
                newCamera->UpdateTransform(true);
                if (i == 0 && options.mIsMainCamera) {
					newCamera->SetIsMainCamera(true);
                }


                newCamera->SetName(options.mOverrideCameraName ? options.mCameraName : aCamera->mName.C_Str());

            }


        }
	}

}

Asset* ActionManager::ImportScene(const SceneImportOptions& options)
{
    if (GetEngineState()->mProjectPath == "")
        return nullptr;

    World* world = GetWorld(0);
    std::string openPath = options.mFilePath;

    // Display the Open dialog box. 
    if (openPath != "")
    {
        std::string filename = openPath;
        int32_t dotIndex = int32_t(filename.find_last_of('.'));
        std::string extension = filename.substr(dotIndex, filename.size() - dotIndex);

        std::string importDir;
        size_t slashPos = openPath.find_last_of("/\\");
        if (slashPos != std::string::npos)
        {
            importDir = openPath.substr(0, slashPos + 1);
        }
        else
        {
            importDir = "./";
        }

        if (extension == ".glb" ||
            extension == ".gltf" ||
            extension == ".dae" ||
            extension == ".blend")
        {
            LogDebug("Begin scene import...");
            Assimp::Importer importer;
            const aiScene* scene = importer.ReadFile(filename, aiProcess_FlipUVs);

            if (scene == nullptr)
            {
                LogError("Failed to load scene file");
                return nullptr;
            }

            // Parse Polyphase extras from glTF files
            std::unordered_map<std::string, PolyphaseNodeExtras> extrasMap;
            if (options.mApplyGltfExtras && (extension == ".gltf" || extension == ".glb"))
            {
                extrasMap = ParseGltfExtras(filename);
                LogDebug("Parsed %zu glTF extras entries", extrasMap.size());
                for (auto& kv : extrasMap)
                {
                    LogDebug("  extras['%s']: asset='%s' uuid=%llu meshType=%d",
                        kv.first.c_str(), kv.second.mAssetName.c_str(),
                        kv.second.mAssetUuid, (int)kv.second.mMeshType);
                }
            }

            bool isReimport = (options.mReimportSceneStub != nullptr);

            // Get the current directory in the asset panel (all assets will be saved there)
            AssetDir* curDir = GetEditorState()->GetAssetDirectory();

            const std::string& sceneName = options.mSceneName;
            AssetDir* sceneDir = nullptr;
            if (isReimport)
            {
                sceneDir = options.mReimportSceneStub->mDirectory;
            }
            else
            {
                sceneDir = curDir->CreateSubdirectory(sceneName);
            }

            std::string fullSceneName = "SC_" + sceneName;
            for (uint32_t i = 0; i < GetEditorState()->mEditScenes.size(); ++i)
            {
                Scene* scene = GetEditorState()->mEditScenes[i].mSceneAsset.Get<Scene>();
                if (scene && scene->GetName() == fullSceneName)
                {
                    GetEditorState()->CloseEditScene((int32_t)i);
                    break;
                }
            }

            GarbageCollect();

            if (sceneDir == nullptr ||
                sceneDir->mParentDir == nullptr)
            {
                LogError("Invalid directory. Use the asset panel to navigate to a valid directory");
                return nullptr;
            }

            if (!isReimport)
            {
                LogDebug("Purging scene dir: %s (%zu assets)", sceneDir->mPath.c_str(), sceneDir->mAssetStubs.size());
                sceneDir->Purge();
            }
            GetEditorState()->SetAssetDirectory(sceneDir, true);

            SharedPtr<Node3D> rootNode = Node::Construct<Node3D>();
            rootNode->SetName(sceneName);

            std::vector<Texture*> textureList;
            std::vector<Material*> materialList;
            std::vector<StaticMesh*> meshList;
            std::unordered_map<std::string, Texture*> textureMap;

            // Pre-scan: determine which mesh indices actually need new assets created.
            // If ALL nodes referencing a mesh have a polyphase_asset extra, skip creating that mesh.
            std::set<uint32_t> neededMeshIndices;
            std::function<void(aiNode*)> collectNeededMeshes = [&](aiNode* n) {
                if (!n) return;
                std::string name = n->mName.C_Str();
                bool hasAssetExtra = false;
                if (options.mApplyGltfExtras)
                {
                    auto it = extrasMap.find(name);
                    if (it != extrasMap.end() && (!it->second.mAssetName.empty() || it->second.mAssetUuid != 0))
                    {
                        hasAssetExtra = true;
                    }
                }
                if (!hasAssetExtra)
                {
                    for (uint32_t m = 0; m < n->mNumMeshes; ++m)
                    {
                        neededMeshIndices.insert(n->mMeshes[m]);
                    }
                }
                for (uint32_t c = 0; c < n->mNumChildren; ++c)
                {
                    collectNeededMeshes(n->mChildren[c]);
                }
            };
            collectNeededMeshes(scene->mRootNode);

            // Derive which material indices are needed (only those used by needed meshes)
            std::set<uint32_t> neededMaterialIndices;
            for (uint32_t idx : neededMeshIndices)
            {
                neededMaterialIndices.insert(scene->mMeshes[idx]->mMaterialIndex);
            }

            LogDebug("Pre-scan: %zu/%u meshes needed, %zu/%u materials needed",
                neededMeshIndices.size(), scene->mNumMeshes,
                neededMaterialIndices.size(), scene->mNumMaterials);

            // Build MaterialLite + Texture assets for every material referenced
            // by the needed meshes. Pure code-lift into ImportSceneMaterials --
            // ImportAsset / ImportAssetCombined call this same helper so all three
            // import modes produce the same M_/T_ asset graph.
            {
                // Share mode: M_/T_ assets go to a single shared folder (a sibling
                // of the per-scene folders) and are reused across scenes instead of
                // duplicated. sceneDir->mParentDir is validated non-null above.
                AssetDir* matDir = sceneDir;
                if (options.mShareAssets)
                {
                    std::string sharedName = options.mSharedAssetDir.empty()
                        ? std::string("_Shared") : options.mSharedAssetDir;
                    AssetDir* sharedDir = sceneDir->mParentDir->CreateSubdirectory(sharedName);
                    if (sharedDir != nullptr)
                    {
                        matDir = sharedDir;
                    }
                }

                MaterialImportContext matCtx;
                matCtx.mTargetDir              = matDir;
                matCtx.mImportDir              = importDir;
                matCtx.mAssetNameStem          = sceneName;
                matCtx.mUserPrefix             = options.mPrefix;
                matCtx.mDefaultShadingModel    = options.mDefaultShadingModel;
                matCtx.mDefaultVertexColorMode = options.mDefaultVertexColorMode;
                matCtx.mImportMaterials        = options.mImportMaterials;
                matCtx.mImportTextures         = options.mImportTextures;
                matCtx.mIsReimport             = isReimport;
                matCtx.mReimportTextures       = options.mReimportTextures;
                matCtx.mShareAssets            = options.mShareAssets && (matDir != sceneDir);

                std::vector<MaterialLite*> matLite = ImportSceneMaterials(scene, neededMaterialIndices, matCtx, textureMap);
                materialList.assign(matLite.begin(), matLite.end());
            }

            // Create static mesh assets (assign corresponding material)
            uint32_t numMeshes = scene->mNumMeshes;

            for (uint32_t i = 0; i < numMeshes; ++i)
            {
                // Skip meshes not needed (all referencing nodes have polyphase_asset extras)
                if (neededMeshIndices.find(i) == neededMeshIndices.end())
                {
                    meshList.push_back(nullptr);
                    continue;
                }

                aiMesh* aMesh = scene->mMeshes[i];
                std::string meshName = options.mPrefix + aMesh->mName.C_Str();

                if (meshName.size() < 3 || (meshName.substr(0, 3) != "SM_"))
                {
                    meshName = std::string("SM_") + sceneName + std::string("_") + meshName;
                }

                // Ensure unique name (this normally happens when model has multiple materials).
                std::string uniqueName = meshName;
                int32_t uniqueNum = 1;
                for (int32_t u = 0; u < (int32_t)meshList.size(); ++u)
                {
                    if (meshList[u] != nullptr && meshList[u]->GetName() == uniqueName)
                    {
                        uniqueName = meshName + "_" + std::to_string(uniqueNum);
                        uniqueNum++;
                        u = -1;
                    }
                }
                meshName = uniqueName;

                StaticMesh* existingMesh = LoadAsset<StaticMesh>(meshName);
                StaticMesh* meshToAddToList = existingMesh;

                if (options.mImportMeshes)
                {
                    StaticMesh* newMesh = (StaticMesh*)Asset::CreateInstance(StaticMesh::GetStaticType());
                    newMesh->Create(scene, *aMesh, 0, nullptr); // Collision meshes currently not supported for scene import?
                    meshToAddToList = newMesh;

                    if (existingMesh)
                    {
                        newMesh->SetGenerateTriangleCollisionMesh(existingMesh->IsTriangleCollisionMeshEnabled());
                        newMesh->SetMaterial(existingMesh->GetMaterial());
                        AssetManager::Get()->PurgeAsset(existingMesh->GetName().c_str());
                        existingMesh = nullptr;
                    }

                    if (options.mImportMaterials)
                    {
                        // Find material to use...
                        uint32_t materialIndex = aMesh->mMaterialIndex;
                        OCT_ASSERT(materialIndex < materialList.size());
                        newMesh->SetMaterial(materialList[materialIndex]);
                    }

                    AssetStub* meshStub = EditorAddUniqueAsset(meshName.c_str(), sceneDir, StaticMesh::GetStaticType(), false);
                    meshStub->mAsset = newMesh;
                    newMesh->SetName(meshName);
                    newMesh->SetGenerateTriangleCollisionMesh(true);
                    AssetManager::Get()->SaveAsset(*meshStub);
                }

                meshList.push_back(meshToAddToList);
            }
            // Create Lights
            if (options.mImportLights)
            {
                uint32_t numLights = scene->mNumLights;
                for (uint32_t i = 0; i < numLights; ++i)
                {
                    aiLight* aLight = scene->mLights[i];

                    if (aLight->mType == aiLightSource_POINT)
                    {
                        PointLight3D* pointLight = rootNode->CreateChild<PointLight3D>();

                        glm::vec3 lightColor;
                        lightColor.r = aLight->mColorDiffuse.r;
                        lightColor.g = aLight->mColorDiffuse.g;
                        lightColor.b = aLight->mColorDiffuse.b;
                        lightColor = Maths::SafeNormalize(lightColor);
                        pointLight->SetColor(glm::vec4(lightColor, 1.0f));

                        pointLight->SetLightingDomain(LightingDomain::All);

                        // For now, set lights to a default radius to 50.0f.
                        // Not sure how to convert attenutation data into a radius.
                        // Maybe I need to rethink how light attenuation is specified.
                        // Using the constant/linear/quadratic coefficients is how GCN and 3DS do it IIRC.
                        pointLight->SetRadius(50.0f);

                        glm::mat4 lightTransform(1);
                        aiNode* lightNode = scene->mRootNode->FindNode(aLight->mName.C_Str());

                        if (lightNode)
                        {
                            lightTransform = GetNodeTransform(lightNode);
                        }

                        pointLight->SetTransform(lightTransform);
                        pointLight->UpdateTransform(true);

                        pointLight->SetName(aLight->mName.C_Str());
                    }
                    else if (aLight->mType == aiLightSource_SPOT)
                    {
                        SpotLight3D* spotLight = rootNode->CreateChild<SpotLight3D>();

                        glm::vec3 lightColor;
                        lightColor.r = aLight->mColorDiffuse.r;
                        lightColor.g = aLight->mColorDiffuse.g;
                        lightColor.b = aLight->mColorDiffuse.b;
                        lightColor = Maths::SafeNormalize(lightColor);
                        spotLight->SetColor(glm::vec4(lightColor, 1.0f));

                        spotLight->SetLightingDomain(LightingDomain::All);
                        spotLight->SetRadius(50.0f);

                        // Assimp cone angles are half-angles in radians.
                        spotLight->SetOuterAngle(glm::degrees(aLight->mAngleOuterCone));
                        spotLight->SetInnerAngle(glm::degrees(aLight->mAngleInnerCone));

                        glm::mat4 lightTransform(1);
                        aiNode* lightNode = scene->mRootNode->FindNode(aLight->mName.C_Str());

                        if (lightNode)
                        {
                            lightTransform = GetNodeTransform(lightNode);
                        }

                        spotLight->SetTransform(lightTransform);
                        spotLight->UpdateTransform(true);

                        spotLight->SetName(aLight->mName.C_Str());
                    }
                }
                


            }

            // Create Cameras
            if (options.mImportCameras) {

                uint32_t numCameras = scene->mNumCameras;

                for (uint32_t i = 0; i < numCameras; ++i)
                {
                    aiCamera* aCamera = scene->mCameras[i];

                    Camera3D* newCamera = rootNode->CreateChild<Camera3D>();

                    glm::mat4 camTransform(1);
                    aiNode* camNode = scene->mRootNode->FindNode(aCamera->mName.C_Str());

                    if (camNode)
                    {
                        camTransform = GetNodeTransform(camNode);
                    }
                    float vfov = 2.0f * atanf(tanf(aCamera->mHorizontalFOV * 0.5f) / aCamera->mAspect);

                    newCamera->SetFieldOfView(glm::degrees(vfov));
                    newCamera->SetNearZ(aCamera->mClipPlaneNear);
                    newCamera->SetFarZ(aCamera->mClipPlaneFar);
                    newCamera->SetAspectRatio(aCamera->mAspect);

                    newCamera->SetTransform(camTransform);
                    newCamera->UpdateTransform(true);

                    newCamera->SetName(aCamera->mName.C_Str());

                    if (options.mApplyGltfExtras)
                    {
                        auto camExtIt = extrasMap.find(aCamera->mName.C_Str());
                        if (camExtIt != extrasMap.end() && camExtIt->second.mMainCamera)
                        {
                            newCamera->SetIsMainCamera(true);
                        }
                    }

                }
			}
            LogDebug("Spawning scene nodes — meshList has %zu entries, extrasMap has %zu entries",
                meshList.size(), extrasMap.size());
            // Dump all referenced asset names/UUIDs so we can cross-check with engine asset registry
            for (auto& kv : extrasMap)
            {
                if (!kv.second.mAssetName.empty())
                {
                    AssetStub* stub = AssetManager::Get()->GetAssetStub(kv.second.mAssetName);
                    AssetStub* stubByPath = AssetManager::Get()->GetAssetStubByPath(kv.second.mAssetName);
                    LogDebug("  Pre-spawn check '%s': byName=%s byPath=%s uuidInMap=%s",
                        kv.first.c_str(),
                        stub ? stub->mName.c_str() : "NULL",
                        stubByPath ? stubByPath->mName.c_str() : "NULL",
                        kv.second.mAssetUuid != 0 ?
                            (AssetManager::Get()->GetAssetByUuid(kv.second.mAssetUuid) ? "FOUND" : "MISS") : "N/A");
                }
            }
            aiNode* node = scene->mRootNode;
            SpawnAiNode(node, rootNode.Get(), glm::mat4(1), meshList, options, extrasMap);

            if (isReimport)
            {
                if (!options.mReimportSceneStub->mAsset)
                {
                    AssetManager::Get()->LoadAsset(*options.mReimportSceneStub);
                }
                Scene* existingScene = options.mReimportSceneStub->mAsset ?
                    options.mReimportSceneStub->mAsset->As<Scene>() : nullptr;
                if (existingScene)
                {
                    existingScene->Capture(rootNode.Get());
                    AssetManager::Get()->SaveAsset(*options.mReimportSceneStub);
                    GetEditorState()->OpenEditScene(existingScene);
                    return existingScene;
                }
                else
                {
                    LogError("Failed to access existing scene asset for reimport");
                    return nullptr;
                }
            }
            else
            {
                AssetStub* sceneStub = EditorAddUniqueAsset(fullSceneName.c_str(), sceneDir, Scene::GetStaticType(), true);
                Scene* newScene = sceneStub->mAsset ? sceneStub->mAsset->As<Scene>() : nullptr;

                if (newScene)
                {
                    newScene->Capture(rootNode.Get());
                    AssetManager::Get()->SaveAsset(*sceneStub);
                    GetEditorState()->OpenEditScene(newScene);
                    return newScene;
                }
                else
                {
                    LogError("Failed to create new scene asset for scene import");
                    return nullptr;
                }
            }
        }
        else
        {
            LogError("Failed to import scene. File format must be .glb, .gltf, .dae, or .blend");
        }
    }

    return nullptr;
}

void ActionManager::BeginImportScene()
{
    if (GetEngineState()->mProjectPath != "")
    {
        std::vector<std::string> filePaths = SYS_OpenFileDialog();
        HandleImportSceneCallback(filePaths);
    }
    else
    {
        LogWarning("Cannot import scene. No project loaded.");
    }

}

void ActionManager::BeginImportCamera()
{
	std::string  prevIOPath = GetEngineState()->mProjectPath;
    if (prevIOPath != "")
    {
        std::vector<std::string> filePaths = SYS_OpenFileDialog();
        HandleImportCameraCallback(filePaths);
    }
    else
    {
        LogWarning("Cannot import scene. No project loaded.");
    }

}

static void HandleReimportSceneCallback(const std::vector<std::string>& filePaths)
{
    if (filePaths.size() > 1)
    {
        LogWarning("Can only reimport one scene at a time. Ignoring extra files.");
    }

    if (filePaths.size() >= 1)
    {
        GetEditorState()->mPendingReimportScenePath = filePaths[0];
    }
}

void ActionManager::BeginExtractSkeletalAnimations(AssetStub* skeletalMeshStub)
{
    if (skeletalMeshStub == nullptr ||
        skeletalMeshStub->mType != SkeletalMesh::GetStaticType())
    {
        LogWarning("Cannot extract animations. Selected asset is not a SkeletalMesh.");
        return;
    }

    if (skeletalMeshStub->mAsset == nullptr)
    {
        AssetManager::Get()->LoadAsset(*skeletalMeshStub);
    }
    SkeletalMesh* skelMesh = skeletalMeshStub->mAsset ? skeletalMeshStub->mAsset->As<SkeletalMesh>() : nullptr;
    if (skelMesh == nullptr)
    {
        LogWarning("Cannot extract animations. Failed to load SkeletalMesh asset.");
        return;
    }

    const std::vector<Animation>& animations = skelMesh->GetAnimations();
    if (animations.empty())
    {
        LogWarning("Cannot extract animations. SkeletalMesh '%s' has no embedded animations.",
                   skelMesh->GetName().c_str());
        return;
    }

    mExtractSkelAnimSourceStub = skeletalMeshStub;
    mExtractSkelAnimSelections.assign(animations.size(), 1);
    snprintf(mExtractSkelAnimPrefix, sizeof(mExtractSkelAnimPrefix), "SA_");
    mExtractSkelAnimOverwrite = false;
    mExtractSkelAnimUnique = true;
    mExtractSkelAnimRemoveEmbedded = false;
    mShowExtractSkelAnimModal = true;
}

bool ActionManager::ExtractSkeletalAnimations(const ExtractSkeletalAnimationsOptions& options)
{
    if (options.mSourceMeshStub == nullptr ||
        options.mSourceMeshStub->mType != SkeletalMesh::GetStaticType())
    {
        return false;
    }

    if (options.mSourceMeshStub->mAsset == nullptr)
    {
        AssetManager::Get()->LoadAsset(*options.mSourceMeshStub);
    }
    SkeletalMesh* skelMesh = options.mSourceMeshStub->mAsset->As<SkeletalMesh>();
    if (skelMesh == nullptr)
    {
        return false;
    }

    AssetDir* targetDir = options.mTargetDir ? options.mTargetDir : options.mSourceMeshStub->mDirectory;
    if (targetDir == nullptr)
    {
        LogWarning("ExtractSkeletalAnimations: no target directory.");
        return false;
    }

    const std::vector<Animation>& animations = skelMesh->GetAnimations();
    if (animations.empty())
    {
        return false;
    }

    std::vector<uint32_t> indices = options.mAnimationIndices;
    if (indices.empty())
    {
        indices.reserve(animations.size());
        for (uint32_t i = 0; i < animations.size(); ++i) indices.push_back(i);
    }

    const std::string meshName = skelMesh->GetName();
    uint32_t generatedCount = 0;

    for (uint32_t idx : indices)
    {
        if (idx >= animations.size())
        {
            continue;
        }

        const Animation& srcAnim = animations[idx];

        std::string baseName = options.mPrefix + meshName + "_" + srcAnim.mName;
        // Sanitize: replace anything that would break asset naming with '_'.
        for (char& c : baseName)
        {
            if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-'))
            {
                c = '_';
            }
        }

        std::string finalName = baseName;
        AssetStub* existing = AssetManager::Get()->GetAssetStub(finalName);
        if (existing != nullptr)
        {
            if (options.mOverwriteExisting && existing->mType == SkeletalAnimationAsset::GetStaticType())
            {
                AssetManager::Get()->PurgeAsset(finalName.c_str());
                existing = nullptr;
            }
            else if (options.mUniqueNames)
            {
                uint32_t suffix = 1;
                while (AssetManager::Get()->GetAssetStub(finalName) != nullptr)
                {
                    finalName = baseName + "_" + std::to_string(suffix++);
                }
            }
            else
            {
                LogWarning("ExtractSkeletalAnimations: skipping '%s' (already exists).", finalName.c_str());
                continue;
            }
        }

        AssetStub* newStub = EditorAddUniqueAsset(finalName.c_str(), targetDir, SkeletalAnimationAsset::GetStaticType(), true);
        if (newStub == nullptr || newStub->mAsset == nullptr)
        {
            LogWarning("ExtractSkeletalAnimations: failed to create asset '%s'.", finalName.c_str());
            continue;
        }

        SkeletalAnimationAsset* newClip = newStub->mAsset->As<SkeletalAnimationAsset>();
        OCT_ASSERT(newClip != nullptr);
        newClip->CopyFromEmbedded(srcAnim, skelMesh);
        newClip->SetDirtyFlag();
        AssetManager::Get()->SaveAsset(*newStub);
        ++generatedCount;
    }

    LogDebug("ExtractSkeletalAnimations: generated %u/%zu clips from '%s'.",
             generatedCount, indices.size(), meshName.c_str());

    return generatedCount > 0;
}

void ActionManager::DrawExtractSkeletalAnimationsModal()
{
    if (!mShowExtractSkelAnimModal)
    {
        return;
    }

    SkeletalMesh* skelMesh = nullptr;
    if (mExtractSkelAnimSourceStub != nullptr && mExtractSkelAnimSourceStub->mAsset != nullptr)
    {
        skelMesh = mExtractSkelAnimSourceStub->mAsset->As<SkeletalMesh>();
    }

    if (skelMesh == nullptr)
    {
        mShowExtractSkelAnimModal = false;
        mExtractSkelAnimSourceStub = nullptr;
        return;
    }

    const std::vector<Animation>& animations = skelMesh->GetAnimations();
    if (mExtractSkelAnimSelections.size() != animations.size())
    {
        mExtractSkelAnimSelections.assign(animations.size(), 1);
    }

    ImGui::OpenPopup("Extract Animations");
    ImGui::SetNextWindowSize(ImVec2(420.0f, 380.0f), ImGuiCond_Appearing);

    if (ImGui::BeginPopupModal("Extract Animations", &mShowExtractSkelAnimModal, ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::Text("Source: %s", skelMesh->GetName().c_str());
        ImGui::Separator();

        ImGui::InputText("Prefix", mExtractSkelAnimPrefix, sizeof(mExtractSkelAnimPrefix));
        ImGui::Checkbox("Overwrite existing", &mExtractSkelAnimOverwrite);
        ImGui::SameLine();
        ImGui::Checkbox("Unique names", &mExtractSkelAnimUnique);

        ImGui::Separator();
        ImGui::Text("Animations (%zu)", animations.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("All"))
        {
            std::fill(mExtractSkelAnimSelections.begin(), mExtractSkelAnimSelections.end(), 1);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("None"))
        {
            std::fill(mExtractSkelAnimSelections.begin(), mExtractSkelAnimSelections.end(), 0);
        }

        ImGui::BeginChild("AnimList", ImVec2(0.0f, 220.0f), true);
        for (uint32_t i = 0; i < animations.size(); ++i)
        {
            bool selected = mExtractSkelAnimSelections[i] != 0;
            char label[256];
            snprintf(label, sizeof(label), "%s  (dur %.2fs, %zu ch, %zu ev)",
                     animations[i].mName.c_str(),
                     animations[i].mTicksPerSecond > 0.0f ? animations[i].mDuration / animations[i].mTicksPerSecond : 0.0f,
                     animations[i].mChannels.size(),
                     animations[i].mEventTracks.size());
            if (ImGui::Checkbox(label, &selected))
            {
                mExtractSkelAnimSelections[i] = selected ? 1 : 0;
            }
        }
        ImGui::EndChild();

        ImGui::Separator();
        if (ImGui::Button("Extract Selected"))
        {
            ExtractSkeletalAnimationsOptions opts;
            opts.mSourceMeshStub = mExtractSkelAnimSourceStub;
            opts.mTargetDir = mExtractSkelAnimSourceStub->mDirectory;
            opts.mPrefix = mExtractSkelAnimPrefix;
            opts.mOverwriteExisting = mExtractSkelAnimOverwrite;
            opts.mUniqueNames = mExtractSkelAnimUnique;
            for (uint32_t i = 0; i < mExtractSkelAnimSelections.size(); ++i)
            {
                if (mExtractSkelAnimSelections[i]) opts.mAnimationIndices.push_back(i);
            }
            ExtractSkeletalAnimations(opts);
            mShowExtractSkelAnimModal = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Extract All"))
        {
            ExtractSkeletalAnimationsOptions opts;
            opts.mSourceMeshStub = mExtractSkelAnimSourceStub;
            opts.mTargetDir = mExtractSkelAnimSourceStub->mDirectory;
            opts.mPrefix = mExtractSkelAnimPrefix;
            opts.mOverwriteExisting = mExtractSkelAnimOverwrite;
            opts.mUniqueNames = mExtractSkelAnimUnique;
            ExtractSkeletalAnimations(opts);
            mShowExtractSkelAnimModal = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            mShowExtractSkelAnimModal = false;
        }

        ImGui::EndPopup();
    }

    if (!mShowExtractSkelAnimModal)
    {
        mExtractSkelAnimSourceStub = nullptr;
        mExtractSkelAnimSelections.clear();
    }
}

void ActionManager::BeginImportAnimations(AssetDir* targetDir)
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot import animations. No project loaded.");
        return;
    }

    std::vector<std::string> filePaths = SYS_OpenFileDialog();
    if (filePaths.empty() || filePaths[0].empty())
    {
        return;
    }

    mImportAnimSourcePath = filePaths[0];
    mImportAnimTargetDir = targetDir ? targetDir : GetEditorState()->GetAssetDirectory();

    // Pre-parse to populate the selection list. Throwing the heavy
    // SkeletalAnimationAsset vector away after listing — ImportAnimations
    // re-parses at confirm-time so we don't keep big keyframe data live.
    std::vector<SkeletalAnimationAsset> tmpAssets;
    std::vector<std::string> tmpNames;
    uint32_t count = SkeletalAnimationAsset::ParseAnimationsFromFile(
        mImportAnimSourcePath, tmpAssets, tmpNames);
    if (count == 0)
    {
        return;
    }

    mImportAnimNames = std::move(tmpNames);
    mImportAnimSelections.assign(mImportAnimNames.size(), 1);
    snprintf(mImportAnimPrefix, sizeof(mImportAnimPrefix), "SA_");
    mImportAnimOverwrite = false;
    mImportAnimUnique = true;
    mShowImportAnimModal = true;
}

bool ActionManager::ImportAnimations(const ImportAnimationsOptions& options)
{
    if (options.mSourcePath.empty())
    {
        return false;
    }

    AssetDir* targetDir = options.mTargetDir ? options.mTargetDir : GetEditorState()->GetAssetDirectory();
    if (targetDir == nullptr)
    {
        LogWarning("ImportAnimations: no target directory.");
        return false;
    }

    std::vector<SkeletalAnimationAsset> parsed;
    std::vector<std::string> parsedNames;
    uint32_t parsedCount = SkeletalAnimationAsset::ParseAnimationsFromFile(
        options.mSourcePath, parsed, parsedNames);
    if (parsedCount == 0)
    {
        return false;
    }

    std::vector<uint32_t> indices = options.mAnimationIndices;
    if (indices.empty())
    {
        indices.reserve(parsedCount);
        for (uint32_t i = 0; i < parsedCount; ++i) indices.push_back(i);
    }

    uint32_t generatedCount = 0;
    for (uint32_t idx : indices)
    {
        if (idx >= parsedCount) continue;

        std::string baseName = options.mPrefix + parsedNames[idx];
        for (char& c : baseName)
        {
            if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-'))
            {
                c = '_';
            }
        }

        std::string finalName = baseName;
        AssetStub* existing = AssetManager::Get()->GetAssetStub(finalName);
        if (existing != nullptr)
        {
            if (options.mOverwriteExisting && existing->mType == SkeletalAnimationAsset::GetStaticType())
            {
                AssetManager::Get()->PurgeAsset(finalName.c_str());
                existing = nullptr;
            }
            else if (options.mUniqueNames)
            {
                uint32_t suffix = 1;
                while (AssetManager::Get()->GetAssetStub(finalName) != nullptr)
                {
                    finalName = baseName + "_" + std::to_string(suffix++);
                }
            }
            else
            {
                LogWarning("ImportAnimations: skipping '%s' (already exists).", finalName.c_str());
                continue;
            }
        }

        AssetStub* newStub = EditorAddUniqueAsset(finalName.c_str(), targetDir, SkeletalAnimationAsset::GetStaticType(), true);
        if (newStub == nullptr || newStub->mAsset == nullptr)
        {
            LogWarning("ImportAnimations: failed to create asset '%s'.", finalName.c_str());
            continue;
        }

        SkeletalAnimationAsset* newClip = newStub->mAsset->As<SkeletalAnimationAsset>();
        // Move the parsed data over wholesale — keys are large.
        SkeletalAnimationAsset& src = parsed[idx];
        newClip->SetClipName(src.GetClipName());
        newClip->SetDuration(src.GetDuration());
        newClip->SetTicksPerSecond(src.GetTicksPerSecond());
        newClip->SetSourceRigName(src.GetSourceRigName());
        newClip->GetSourceBoneNamesMutable() = std::move(src.GetSourceBoneNamesMutable());
        newClip->GetSourceParentIndicesMutable() = std::move(src.GetSourceParentIndicesMutable());
        newClip->GetSourceBindPoseMutable() = std::move(src.GetSourceBindPoseMutable());
        newClip->GetChannelsMutable() = std::move(src.GetChannelsMutable());
        newClip->GetEventTracksMutable() = std::move(src.GetEventTracksMutable());

        newClip->SetDirtyFlag();
        AssetManager::Get()->SaveAsset(*newStub);
        ++generatedCount;
    }

    LogDebug("ImportAnimations: generated %u/%zu clips from '%s'.",
             generatedCount, indices.size(), options.mSourcePath.c_str());

    return generatedCount > 0;
}

void ActionManager::DrawImportAnimationsModal()
{
    if (!mShowImportAnimModal)
    {
        return;
    }

    if (mImportAnimNames.empty())
    {
        mShowImportAnimModal = false;
        return;
    }

    ImGui::OpenPopup("Import Animations");
    ImGui::SetNextWindowSize(ImVec2(420.0f, 380.0f), ImGuiCond_Appearing);

    if (ImGui::BeginPopupModal("Import Animations", &mShowImportAnimModal, ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::TextWrapped("Source: %s", mImportAnimSourcePath.c_str());
        ImGui::Separator();

        ImGui::InputText("Prefix", mImportAnimPrefix, sizeof(mImportAnimPrefix));
        ImGui::Checkbox("Overwrite existing", &mImportAnimOverwrite);
        ImGui::SameLine();
        ImGui::Checkbox("Unique names", &mImportAnimUnique);

        ImGui::Separator();
        ImGui::Text("Animations (%zu)", mImportAnimNames.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("All"))
        {
            std::fill(mImportAnimSelections.begin(), mImportAnimSelections.end(), 1);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("None"))
        {
            std::fill(mImportAnimSelections.begin(), mImportAnimSelections.end(), 0);
        }

        ImGui::BeginChild("ImportAnimList", ImVec2(0.0f, 220.0f), true);
        for (uint32_t i = 0; i < mImportAnimNames.size(); ++i)
        {
            bool selected = mImportAnimSelections[i] != 0;
            if (ImGui::Checkbox(mImportAnimNames[i].c_str(), &selected))
            {
                mImportAnimSelections[i] = selected ? 1 : 0;
            }
        }
        ImGui::EndChild();

        ImGui::Separator();
        if (ImGui::Button("Import Selected"))
        {
            ImportAnimationsOptions opts;
            opts.mSourcePath = mImportAnimSourcePath;
            opts.mTargetDir = mImportAnimTargetDir;
            opts.mPrefix = mImportAnimPrefix;
            opts.mOverwriteExisting = mImportAnimOverwrite;
            opts.mUniqueNames = mImportAnimUnique;
            for (uint32_t i = 0; i < mImportAnimSelections.size(); ++i)
            {
                if (mImportAnimSelections[i]) opts.mAnimationIndices.push_back(i);
            }
            ImportAnimations(opts);
            mShowImportAnimModal = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Import All"))
        {
            ImportAnimationsOptions opts;
            opts.mSourcePath = mImportAnimSourcePath;
            opts.mTargetDir = mImportAnimTargetDir;
            opts.mPrefix = mImportAnimPrefix;
            opts.mOverwriteExisting = mImportAnimOverwrite;
            opts.mUniqueNames = mImportAnimUnique;
            ImportAnimations(opts);
            mShowImportAnimModal = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            mShowImportAnimModal = false;
        }

        ImGui::EndPopup();
    }

    if (!mShowImportAnimModal)
    {
        mImportAnimNames.clear();
        mImportAnimSelections.clear();
        mImportAnimSourcePath.clear();
        mImportAnimTargetDir = nullptr;
    }
}

void ActionManager::BeginRetargetAnimation(AssetStub* sourceClipStub)
{
    BeginRetargetAnimation(std::vector<AssetStub*>{ sourceClipStub });
}

void ActionManager::BeginRetargetAnimation(const std::vector<AssetStub*>& sourceClipStubs)
{
    std::vector<AssetStub*> clipStubs;
    for (AssetStub* stub : sourceClipStubs)
    {
        if (stub == nullptr ||
            stub->mType != SkeletalAnimationAsset::GetStaticType())
        {
            continue;
        }

        if (stub->mAsset == nullptr)
        {
            AssetManager::Get()->LoadAsset(*stub);
        }

        if (stub->mAsset != nullptr)
        {
            clipStubs.push_back(stub);
        }
    }

    if (clipStubs.empty())
    {
        LogWarning("Cannot retarget. Selected asset is not a SkeletalAnimationAsset.");
        return;
    }

    mRetargetClipStubs = std::move(clipStubs);
    mRetargetSrcAvatar = AssetRef();
    mRetargetDstAvatar = AssetRef();
    snprintf(mRetargetOutputName, sizeof(mRetargetOutputName),
             "%s_Retargeted", mRetargetClipStubs[0]->mAsset->GetName().c_str());
    snprintf(mRetargetSuffix, sizeof(mRetargetSuffix), "_Retargeted");
    mRetargetMode = 0;
    mRetargetOverwrite = false;
    mRetargetUnique = true;
    mShowRetargetModal = true;
    mRetargetModalJustOpened = true;
}

bool ActionManager::RetargetAnimation(const RetargetAnimationOptions& options)
{
    if (options.mSourceClipStub == nullptr ||
        options.mSourceAvatarStub == nullptr ||
        options.mTargetAvatarStub == nullptr)
    {
        LogWarning("RetargetAnimation: missing source clip / source avatar / target avatar.");
        return false;
    }

    if (options.mSourceClipStub->mAsset == nullptr)
        AssetManager::Get()->LoadAsset(*options.mSourceClipStub);
    if (options.mSourceAvatarStub->mAsset == nullptr)
        AssetManager::Get()->LoadAsset(*options.mSourceAvatarStub);
    if (options.mTargetAvatarStub->mAsset == nullptr)
        AssetManager::Get()->LoadAsset(*options.mTargetAvatarStub);

    SkeletalAnimationAsset* srcClip = options.mSourceClipStub->mAsset->As<SkeletalAnimationAsset>();
    HumanoidAvatarAsset* srcAvatar = options.mSourceAvatarStub->mAsset->As<HumanoidAvatarAsset>();
    HumanoidAvatarAsset* dstAvatar = options.mTargetAvatarStub->mAsset->As<HumanoidAvatarAsset>();
    if (srcClip == nullptr || srcAvatar == nullptr || dstAvatar == nullptr)
    {
        return false;
    }

    AssetDir* targetDir = options.mTargetDir ? options.mTargetDir : options.mSourceClipStub->mDirectory;
    if (targetDir == nullptr)
    {
        LogWarning("RetargetAnimation: no target directory.");
        return false;
    }

    std::string baseName = options.mOutputName.empty()
        ? (srcClip->GetName() + "_Retargeted")
        : options.mOutputName;
    for (char& c : baseName)
    {
        if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-'))
        {
            c = '_';
        }
    }

    std::string finalName = baseName;
    AssetStub* existing = AssetManager::Get()->GetAssetStub(finalName);
    if (existing != nullptr)
    {
        if (options.mOverwriteExisting && existing->mType == SkeletalAnimationAsset::GetStaticType())
        {
            AssetManager::Get()->PurgeAsset(finalName.c_str());
            existing = nullptr;
        }
        else if (options.mUniqueNames)
        {
            uint32_t suffix = 1;
            while (AssetManager::Get()->GetAssetStub(finalName) != nullptr)
            {
                finalName = baseName + "_" + std::to_string(suffix++);
            }
        }
        else
        {
            LogWarning("RetargetAnimation: '%s' already exists.", finalName.c_str());
            return false;
        }
    }

    SkeletalAnimationAsset::RetargetMode mode = (options.mMode == 1)
        ? SkeletalAnimationAsset::RetargetMode::ReferencePose
        : SkeletalAnimationAsset::RetargetMode::NameRemap;

    std::string diag;
    SkeletalAnimationAsset baked = SkeletalAnimationAsset::Retarget(
        *srcClip, *srcAvatar, *dstAvatar, mode, &diag);
    LogDebug("%s", diag.c_str());

    AssetStub* newStub = EditorAddUniqueAsset(finalName.c_str(), targetDir, SkeletalAnimationAsset::GetStaticType(), true);
    if (newStub == nullptr || newStub->mAsset == nullptr)
    {
        LogWarning("RetargetAnimation: failed to create asset '%s'.", finalName.c_str());
        return false;
    }

    SkeletalAnimationAsset* newClip = newStub->mAsset->As<SkeletalAnimationAsset>();
    newClip->SetClipName(baked.GetClipName());
    newClip->SetDuration(baked.GetDuration());
    newClip->SetTicksPerSecond(baked.GetTicksPerSecond());
    newClip->SetSourceRigName(baked.GetSourceRigName());
    newClip->GetSourceBoneNamesMutable() = std::move(baked.GetSourceBoneNamesMutable());
    newClip->GetSourceParentIndicesMutable() = std::move(baked.GetSourceParentIndicesMutable());
    newClip->GetSourceBindPoseMutable() = std::move(baked.GetSourceBindPoseMutable());
    newClip->GetChannelsMutable() = std::move(baked.GetChannelsMutable());
    newClip->GetEventTracksMutable() = std::move(baked.GetEventTracksMutable());

    newClip->SetDirtyFlag();
    AssetManager::Get()->SaveAsset(*newStub);

    LogDebug("RetargetAnimation: created '%s'.", finalName.c_str());
    return true;
}

void ActionManager::DrawRetargetAnimationModal()
{
    if (!mShowRetargetModal)
    {
        return;
    }

    if (mRetargetClipStubs.empty() || mRetargetClipStubs[0]->mAsset == nullptr)
    {
        mShowRetargetModal = false;
        mRetargetClipStubs.clear();
        return;
    }

    const bool batch = mRetargetClipStubs.size() > 1;

    // Regular Begin window, not BeginPopupModal. BeginPopupModal blocks input
    // to every other window — that breaks the asset browser drag-drop AND
    // the autocomplete dropdowns. A normal Begin window is "modal in look"
    // only: centered, focused on open, X close button. Users keep access to
    // the asset browser.
    //
    // Focus is forced ONCE on the frame the modal opens (mRetargetModalJustOpened),
    // not every frame. Continuous SetNextWindowFocus steals focus back from
    // any popup that opens inside the modal — combos, autocomplete, anything
    // popup-driven — so they snap shut the moment they appear.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 center = ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                           vp->WorkPos.y + vp->WorkSize.y * 0.5f);
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520.0f, 480.0f), ImGuiCond_Appearing);
    if (mRetargetModalJustOpened)
    {
        ImGui::SetNextWindowFocus();
        mRetargetModalJustOpened = false;
    }

    if (ImGui::Begin("Retarget Animation", &mShowRetargetModal,
                     ImGuiWindowFlags_NoSavedSettings))
    {
        // ---- Header ----
        if (batch)
        {
            ImGui::TextDisabled("Source clips");
            ImGui::SameLine();
            ImGui::Text("%zu selected", mRetargetClipStubs.size());

            if (ImGui::BeginChild("##RetargetClipList", ImVec2(0.0f, 110.0f), true))
            {
                for (AssetStub* clipStub : mRetargetClipStubs)
                {
                    SkeletalAnimationAsset* clip = clipStub->mAsset
                        ? clipStub->mAsset->As<SkeletalAnimationAsset>() : nullptr;
                    if (clip != nullptr)
                    {
                        ImGui::Text("%s", clip->GetName().c_str());
                        ImGui::SameLine();
                        ImGui::TextDisabled("%.2fs, %zu channels", clip->GetDurationSeconds(),
                                            clip->GetChannels().size());
                    }
                }
            }
            ImGui::EndChild();
        }
        else
        {
            ImGui::TextDisabled("Source clip");
            ImGui::SameLine();
            ImGui::Text("%s", mRetargetClipStubs[0]->mAsset->GetName().c_str());

            SkeletalAnimationAsset* srcClip = mRetargetClipStubs[0]->mAsset->As<SkeletalAnimationAsset>();
            if (srcClip != nullptr)
            {
                ImGui::TextDisabled("  %.2fs, %zu channels", srcClip->GetDurationSeconds(),
                                    srcClip->GetChannels().size());
            }
        }
        ImGui::Separator();

        // ---- Avatar pickers ----
        // Now that the modal is a regular Begin window (not BeginPopupModal),
        // input passes through to the asset browser AND to the autocomplete
        // dropdown — so AssetRefPicker works as designed. Drag-drop, X-clear,
        // type-to-filter, Inspect, Reveal, asset-color tint all functional.
        Polyphase::AssetRefPicker("Source Avatar", mRetargetSrcAvatar,
                                   HumanoidAvatarAsset::GetStaticType());
        Polyphase::AssetRefPicker("Target Avatar", mRetargetDstAvatar,
                                   HumanoidAvatarAsset::GetStaticType());

        // ---- Avatar validation panel ----
        // At-a-glance status for each avatar so the user can tell before
        // baking whether the result is going to be useful.
        auto ShowAvatarStatus = [](const char* label, AssetRef& ref)
        {
            HumanoidAvatarAsset* av = ref.Get<HumanoidAvatarAsset>();
            if (av == nullptr)
            {
                ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.4f, 1.0f),
                                   "  %s: not assigned", label);
                return;
            }

            uint32_t mapped = 0;
            for (uint32_t s = 0; s < (uint32_t)HumanoidBone::Count; ++s)
            {
                if (!av->GetBoneName((HumanoidBone)s).empty()) ++mapped;
            }
            std::vector<HumanoidBone> missing;
            std::vector<std::string> unknown;
            bool ok = av->Validate(&missing, &unknown);
            SkeletalMesh* refMesh = av->GetReferenceMesh();

            const ImVec4 green(0.4f, 0.9f, 0.4f, 1.0f);
            const ImVec4 yellow(0.9f, 0.8f, 0.3f, 1.0f);
            const ImVec4 red(1.0f, 0.4f, 0.4f, 1.0f);

            ImVec4 col = ok ? (mapped >= 10 ? green : yellow) : red;
            ImGui::TextColored(col, "  %s: mesh=%s, %u/%u slots%s%s",
                               label,
                               refMesh ? refMesh->GetName().c_str() : "<none>",
                               mapped, (uint32_t)HumanoidBone::Count,
                               ok ? "" : ", invalid bones!",
                               refMesh ? "" : " (tier-2 needs ref mesh)");
        };
        ShowAvatarStatus("Source", mRetargetSrcAvatar);
        ShowAvatarStatus("Target", mRetargetDstAvatar);
        ImGui::Separator();

        if (batch)
        {
            ImGui::InputText("Output Suffix", mRetargetSuffix, sizeof(mRetargetSuffix));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Each baked clip is named <source clip name> + suffix,\n"
                                  "and saved next to its source clip.");
            }
        }
        else
        {
            ImGui::InputText("Output Name", mRetargetOutputName, sizeof(mRetargetOutputName));
        }

        const char* modeNames[] = { "Tier 1 - Name remap (passthrough)", "Tier 2 - Reference-pose aware" };
        ImGui::Combo("Mode", &mRetargetMode, modeNames, IM_ARRAYSIZE(modeNames));
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(
                "Tier 1: copy keyframes verbatim, rename channels by slot.\n"
                "  Best for source/target rigs with identical proportions and\n"
                "  bone-axis conventions (e.g. Mixamo-to-Mixamo).\n\n"
                "Tier 2: world-space retarget through both rigs' bind poses.\n"
                "  Required for differently-proportioned rigs, or any rig pair\n"
                "  whose bones have different roll/axis conventions.\n"
                "  Both avatars MUST have a Reference Mesh assigned.");
        }

        ImGui::Checkbox("Overwrite existing", &mRetargetOverwrite);
        ImGui::SameLine();
        ImGui::Checkbox("Unique names", &mRetargetUnique);

        ImGui::Separator();

        bool canBake = (mRetargetSrcAvatar.Get() != nullptr) &&
                       (mRetargetDstAvatar.Get() != nullptr);

        if (!canBake)
        {
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.4f, 1.0f),
                               "Assign both source and target avatars to enable bake.");
        }

        if (!canBake) ImGui::BeginDisabled();
        if (ImGui::Button(batch ? "Bake All" : "Bake"))
        {
            // Resolve avatars back to their stubs for the action options.
            HumanoidAvatarAsset* srcAv = mRetargetSrcAvatar.Get<HumanoidAvatarAsset>();
            HumanoidAvatarAsset* dstAv = mRetargetDstAvatar.Get<HumanoidAvatarAsset>();
            AssetStub* srcAvStub = AssetManager::Get()->GetAssetStub(srcAv->GetName());
            AssetStub* dstAvStub = AssetManager::Get()->GetAssetStub(dstAv->GetName());

            // Walk by name, not by cached pointer: with Overwrite on, baking
            // one clip can purge another selected clip (e.g. Walk and
            // Walk_Retargeted both selected), so re-resolve each stub.
            std::vector<std::string> clipNames;
            for (AssetStub* clipStub : mRetargetClipStubs)
            {
                clipNames.push_back(clipStub->mName);
            }

            uint32_t numBaked = 0;
            for (const std::string& clipName : clipNames)
            {
                AssetStub* clipStub = AssetManager::Get()->GetAssetStub(clipName);
                if (clipStub == nullptr ||
                    clipStub->mType != SkeletalAnimationAsset::GetStaticType())
                {
                    continue;
                }

                RetargetAnimationOptions opts;
                opts.mSourceClipStub = clipStub;
                opts.mSourceAvatarStub = srcAvStub;
                opts.mTargetAvatarStub = dstAvStub;
                opts.mTargetDir = clipStub->mDirectory;
                opts.mOutputName = batch
                    ? (clipName + mRetargetSuffix)
                    : std::string(mRetargetOutputName);
                opts.mMode = mRetargetMode;
                opts.mOverwriteExisting = mRetargetOverwrite;
                opts.mUniqueNames = mRetargetUnique;
                if (RetargetAnimation(opts))
                {
                    ++numBaked;
                }
            }

            if (batch)
            {
                LogDebug("RetargetAnimation: baked %u of %zu clips.", numBaked, clipNames.size());
            }
            mShowRetargetModal = false;
        }
        if (!canBake) ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            mShowRetargetModal = false;
        }
    }
    ImGui::End();

    if (!mShowRetargetModal)
    {
        mRetargetClipStubs.clear();
        mRetargetSrcAvatar = AssetRef();
        mRetargetDstAvatar = AssetRef();
    }
}

void ActionManager::BeginReimportScene(AssetStub* sceneStub)
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot reimport scene. No project loaded.");
        return;
    }

    if (sceneStub == nullptr || sceneStub->mType != Scene::GetStaticType())
    {
        LogWarning("Cannot reimport scene. Invalid scene asset.");
        return;
    }

    GetEditorState()->mPendingReimportSceneStub = sceneStub;

    std::vector<std::string> filePaths = SYS_OpenFileDialog();
    HandleReimportSceneCallback(filePaths);
}

void ActionManager::BeginReimportAssetWithNewFile(AssetStub* stub)
{
    if (GetEngineState()->mProjectPath == "")
    {
        LogWarning("Cannot reimport asset. No project loaded.");
        return;
    }

    if (stub == nullptr || stub->mType == INVALID_TYPE_ID)
    {
        LogWarning("Cannot reimport asset. Invalid asset stub.");
        return;
    }

    if (stub->mEngineAsset)
    {
        LogWarning("Cannot reimport engine asset.");
        return;
    }

    // Scenes have a dedicated import-options modal flow.
    if (stub->mType == Scene::GetStaticType())
    {
        BeginReimportScene(stub);
        return;
    }

    std::vector<std::string> filePaths = SYS_OpenFileDialog();
    if (filePaths.empty() || filePaths[0].empty())
        return;

    const std::string newSourcePath = filePaths[0];

    size_t dotIdx = newSourcePath.find_last_of('.');
    if (dotIdx == std::string::npos)
    {
        LogWarning("Cannot reimport asset. Source file has no extension: %s", newSourcePath.c_str());
        return;
    }

    std::string extension = newSourcePath.substr(dotIdx);
    for (char& c : extension) c = (char)tolower((unsigned char)c);

    TypeId expected = stub->mType;
    bool extensionOk = false;

    if (expected == Texture::GetStaticType())
    {
        extensionOk = (extension == ".png" ||
                       extension == ".bmp" ||
                       extension == ".jpeg" ||
                       extension == ".jpg" ||
                       extension == ".tga");
    }
    else if (expected == StaticMesh::GetStaticType() ||
             expected == SkeletalMesh::GetStaticType())
    {
        extensionOk = (extension == ".dae" ||
                       extension == ".fbx" ||
                       extension == ".glb" ||
                       extension == ".gltf" ||
                       extension == ".obj");
    }
    else if (expected == SoundWave::GetStaticType())
    {
        extensionOk = (extension == ".wav");
    }
    else if (expected == Font::GetStaticType())
    {
        extensionOk = (extension == ".ttf" || extension == ".otf" || extension == ".woff" || extension == ".xml");
    }
    else
    {
        TypeId addonType = LookupImportExtension(extension);
        extensionOk = (addonType != INVALID_TYPE_ID && addonType == expected);
    }

    if (!extensionOk)
    {
        LogWarning("Cannot reimport asset. Source extension '%s' does not match asset type '%s'.",
                   extension.c_str(),
                   Asset::GetNameFromTypeId(expected));
        return;
    }

    AssetManager* assMan = AssetManager::Get();

    if (stub->mAsset == nullptr)
    {
        assMan->LoadAsset(*stub);
    }

    const uint64_t preservedUuid = stub->mUuid;
    const std::string preservedName = stub->mName;
    Asset* const oldAsset = stub->mAsset;

    Asset* newAsset = Asset::CreateInstance(expected);
    if (newAsset == nullptr)
    {
        LogError("Failed to create new asset instance for reimport.");
        return;
    }

    newAsset->SetName(preservedName);

    ImportOptions options;
    if (expected == StaticMesh::GetStaticType() ||
        expected == SkeletalMesh::GetStaticType())
    {
        options.SetOptionValue("meshIndex", 0);
    }

    bool success = newAsset->Import(newSourcePath, &options);
    if (!success)
    {
        LogError("Failed to reimport asset '%s' from %s",
                 preservedName.c_str(),
                 newSourcePath.c_str());
        delete newAsset;
        return;
    }

    // Restore stub identity onto the new asset (Import may have stamped fresh values).
    newAsset->SetName(preservedName);
    newAsset->SetUuid(preservedUuid);

    if (oldAsset != nullptr && GetEditorState()->GetInspectedObject() == oldAsset)
    {
        GetEditorState()->InspectObject(nullptr, true);
    }

#if ASSET_LIVE_REF_TRACKING
    if (oldAsset != nullptr)
    {
        AssetRef::ReplaceReferencesToAsset(oldAsset, newAsset);
    }
#endif

    if (oldAsset != nullptr)
    {
        oldAsset->Destroy();
        delete oldAsset;
    }
    stub->mAsset = newAsset;

    newAsset->SetDirtyFlag();
    assMan->SaveAsset(*stub);

    EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
    if (hookMgr != nullptr) hookMgr->FireOnAssetImported(stub->mName.c_str());

    LogDebug("Reimported asset '%s' from %s",
             preservedName.c_str(),
             newSourcePath.c_str());
}

void ActionManager::GenerateEmbeddedAssetFiles(std::vector<std::pair<AssetStub*, std::string> >& assets,
    std::vector<EmbeddedRawAssetEntry>& rawAssets,
    const char* headerPath,
    const char* sourcePath)
{
    FILE* headerFile = fopen(headerPath, "w");
    FILE* sourceFile = fopen(sourcePath, "w");

    OCT_ASSERT(headerFile != nullptr && sourceFile != nullptr);

    if (headerFile != nullptr && sourceFile != nullptr)
    {
        fprintf(headerFile, "#include <stdint.h>\n");
        fprintf(headerFile, "#include \"EmbeddedFile.h\"\n\n");

        fprintf(headerFile, "extern uint32_t gNumEmbeddedAssets;\n");
        fprintf(headerFile, "extern EmbeddedFile gEmbeddedAssets[];\n");
        fprintf(headerFile, "extern uint32_t gNumEmbeddedRawAssets;\n");
        fprintf(headerFile, "extern EmbeddedFile gEmbeddedRawAssets[];\n\n");
        fprintf(headerFile, "extern const char gEmbeddedConfig_Data[];\n\n");
        // Match the const-ness of the source-side definition at line ~5615
        // (`extern const uint32_t gEmbeddedConfig_Size = ...`). C++ links
        // `extern T` and `extern const T` as different symbols, so a const/non-const
        // mismatch here produced an LNK2001 in shipped builds.
        fprintf(headerFile, "extern const uint32_t gEmbeddedConfig_Size;\n\n");

        fprintf(sourceFile, "#include <stdint.h>\n");
        fprintf(sourceFile, "#include \"EmbeddedFile.h\"\n\n");

        std::string initializer;

        for (int32_t i = 0; i < int32_t(assets.size()); ++i)
        {
            AssetStub* stub = assets[i].first;
            const std::string& packPath = assets[i].second;

            // Build unique variable name using full relative path to avoid collisions
            // when assets with the same name exist in different directories
            std::string uniqueName;
            AssetDir* projDir = AssetManager::Get()->FindProjectDirectory();
            AssetDir* engDir = AssetManager::Get()->FindEngineDirectory();
            AssetDir* rootDir = stub->mEngineAsset ? engDir : projDir;
            AssetDir* dir = stub->mDirectory;
            std::vector<std::string> pathParts;
            while (dir != nullptr && dir != rootDir)
            {
                pathParts.push_back(dir->mName);
                dir = dir->mParentDir;
            }
            for (int j = (int)pathParts.size() - 1; j >= 0; --j)
            {
                uniqueName += pathParts[j] + "_";
            }
            uniqueName += stub->mName;

            std::string dataVarName = SanitizeCppIdentifier(uniqueName) + "_Data";
            uint32_t dataSize = 0;

            std::string sourceString;
            ConvertFileToByteString(
                packPath,
                dataVarName,
                sourceString,
                dataSize,
                mBuildState.mStaticContent);

            fprintf(sourceFile, "%s", sourceString.c_str());

            initializer += "{" + ("\"" + stub->mName + "\",") +
                                 (dataVarName + ",") +
                                 (std::to_string(dataSize) + ",") +
                                 (stub->mEngineAsset ? "true" : "false") +
                                 "}, \n";
        }

        fprintf(sourceFile, "\n\nuint32_t gNumEmbeddedAssets = %d;\n", uint32_t(assets.size()));

        if (assets.size() > 0)
        {
            fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedAssets[] = \n{\n");
            fprintf(sourceFile, "%s", initializer.c_str());
            fprintf(sourceFile, "\n};\n");
        }
        else
        {
            fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedAssets[] = { {} };\n");
        }

        // ---- Raw embedded assets (.mp4, .json, .png, …) ----
        // Lookup keys are projectDir-relative paths (forward slashes) to match
        // the canonicalisation the runtime VFS shim performs at SYS_OpenFile.
        // Hex-byte format is the same as the .oct path; warn on > 10 MB files
        // so devs notice compile-time blowup before it's a problem.
        {
            std::string rawInitializer;
            for (size_t i = 0; i < rawAssets.size(); ++i)
            {
                const EmbeddedRawAssetEntry& rawEntry = rawAssets[i];

                std::string rawDataVar = SanitizeCppIdentifier("RawAsset_" + std::to_string(i) + "_" + rawEntry.mLookupKey) + "_Data";
                uint32_t rawDataSize = 0;
                std::string rawSourceString;
                // Raw assets stay in the clear even in a Static build -- addon
                // code and UILoader open these with their own file I/O and never
                // see the decode.
                ConvertFileToByteString(
                    rawEntry.mAbsolutePath,
                    rawDataVar,
                    rawSourceString,
                    rawDataSize,
                    false);

                if (rawDataSize > 10u * 1024u * 1024u)
                {
                    LogWarning("Embedded raw asset '%s' is %.1f MB. The hex-byte embed format scales poorly past ~10 MB; expect long compile times.",
                               rawEntry.mLookupKey.c_str(), double(rawDataSize) / (1024.0 * 1024.0));
                }

                fprintf(sourceFile, "%s", rawSourceString.c_str());

                rawInitializer += "{\"" + rawEntry.mLookupKey + "\"," +
                                  rawDataVar + "," +
                                  std::to_string(rawDataSize) + "," +
                                  (rawEntry.mEngineAsset ? "true" : "false") +
                                  "},\n";
            }

            fprintf(sourceFile, "\n\nuint32_t gNumEmbeddedRawAssets = %d;\n", uint32_t(rawAssets.size()));
            if (rawAssets.size() > 0)
            {
                fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedRawAssets[] = \n{\n");
                fprintf(sourceFile, "%s", rawInitializer.c_str());
                fprintf(sourceFile, "\n};\n");
            }
            else
            {
                fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedRawAssets[] = { {} };\n");
            }

            // Static initializer: register the embedded raw asset table with
            // SystemUtils so SYS_LookupEmbeddedRawAsset / SYS_AcquireFileData
            // can resolve embedded paths at runtime. Editor builds never link
            // this file in, so registration only happens in shipped builds.
            fprintf(sourceFile, "\nvoid SYS_RegisterEmbeddedRawAssets(EmbeddedFile* table, uint32_t count);\n");
            fprintf(sourceFile, "namespace { struct EmbeddedRawAssetsRegistrar { EmbeddedRawAssetsRegistrar() { SYS_RegisterEmbeddedRawAssets(gEmbeddedRawAssets, gNumEmbeddedRawAssets); } }; static EmbeddedRawAssetsRegistrar sEmbeddedRawAssetsRegistrar; }\n");
        }

        {
            std::string sourceString;
            uint32_t dataSize = 0;
            // Config.ini is read during boot config parsing, well before the
            // asset system exists -- it must stay plain.
            ConvertFileToByteString(
                GetEngineState()->mProjectDirectory + "Config.ini",
                "gEmbeddedConfig_Data",
                sourceString,
                dataSize,
                false);

            fprintf(sourceFile, "%s", sourceString.c_str());

            fprintf(sourceFile, "extern const uint32_t gEmbeddedConfig_Size = %d;\n", dataSize);

        }

        fclose(headerFile);
        headerFile = nullptr;
        fclose(sourceFile);
        sourceFile = nullptr;
    }
}

void ActionManager::GenerateEmbeddedScriptFiles(
    std::vector<std::string> files,
    const char* headerPath,
    const char* sourcePath)
{
    FILE* headerFile = fopen(headerPath, "w");
    FILE* sourceFile = fopen(sourcePath, "w");

    OCT_ASSERT(headerFile != nullptr && sourceFile != nullptr);

    if (headerFile != nullptr && sourceFile != nullptr)
    {
        fprintf(headerFile, "#include <stdint.h>\n");
        fprintf(headerFile, "#include \"EmbeddedFile.h\"\n\n");

        fprintf(headerFile, "extern uint32_t gNumEmbeddedScripts;\n");
        fprintf(headerFile, "extern EmbeddedFile gEmbeddedScripts[];\n\n");

        fprintf(sourceFile, "#include <stdint.h>\n");
        fprintf(sourceFile, "#include \"EmbeddedFile.h\"\n\n");

        std::string initializer;

        // Dedup by class name — `luaClass` is derived from the bare filename
        // (e.g. "MainMenu") and is what becomes the C var `MainMenu_Data[]`
        // AND the registry key the runtime looks up. Two different .lua files
        // with the same basename (e.g. `Scripts/MainMenu.lua` + a video addon's
        // `Packages/.../ui/MainMenu.lua`) would otherwise emit two `MainMenu_Data[]`
        // definitions in EmbeddedScripts.cpp → C++ redefinition error → link fails.
        // It's also semantically ambiguous at runtime: only ONE Lua `MainMenu`
        // table can win the global slot, so the second registration is dead
        // anyway. Skip + warn so the build keeps going but the duplicate is
        // visible to the user.
        std::unordered_set<std::string> seenClasses;
        uint32_t emittedCount = 0;

        for (int32_t i = 0; i < int32_t(files.size()); ++i)
        {
            std::string luaFile = files[i];
            std::string luaClass = ScriptUtils::GetClassNameFromFileName(luaFile);

            if (!seenClasses.insert(luaClass).second)
            {
                LogWarning("EmbeddedScripts: duplicate class name '%s' from '%s' "
                           "— skipping. Rename one of the colliding .lua files or "
                           "move it out of the script search path. (Class names are "
                           "global; only the first registered copy is usable at runtime.)",
                           luaClass.c_str(), luaFile.c_str());
                continue;
            }

            Stream stream;

            // Handle special case for level
            stream.ReadFile(luaFile.c_str(), false);
            uint32_t size = uint32_t(stream.GetSize());
            char* data = stream.GetData();

            // Static Build: embedded scripts get wrapped too, else ticking both
            // Embedded and Static would leave readable Lua in the binary.
            // ScriptUtils::RunScript decodes these on the way back out.
            char* encoded = nullptr;
            uint32_t encodedSize = 0;

            if (mBuildState.mStaticContent &&
                data != nullptr &&
                ContentObfuscation::Encode(data, size, &encoded, &encodedSize))
            {
                data = encoded;
                size = encodedSize;
            }

            std::string sourceString;
            sourceString.reserve(2048);

            std::string fileDataVar = luaClass + "_Data";
            sourceString += "const char ";
            sourceString += fileDataVar;
            sourceString += "[] = \n{\n";

            for (uint32_t byte = 0; byte < size; ++byte)
            {
                char byteString[8] = {};
                sprintf(byteString, "'\\x%02X',", uint8_t(data[byte]));

                sourceString += byteString;

                if (byte % 8 == 7)
                {
                    sourceString += "\n";
                }
            }

            sourceString += "\n};\n\n";

            free(encoded);

            fprintf(sourceFile, "%s", sourceString.c_str());

            initializer += "{" + ("\"" + luaClass + "\",") +
                (fileDataVar + ",") +
                (std::to_string(size) + ",") +
                (/*engineFile ? "true" : */"false") +
                "}, \n";

            ++emittedCount;
        }

        fprintf(sourceFile, "\n\nuint32_t gNumEmbeddedScripts = %u;\n", emittedCount);

        if (emittedCount > 0)
        {
            fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedScripts[] = \n{\n");
            fprintf(sourceFile, "%s", initializer.c_str());
            fprintf(sourceFile, "\n};\n");
        }
        else
        {
            fprintf(sourceFile, "\n\nEmbeddedFile gEmbeddedScripts[] = { {} };\n");
        }

        fclose(headerFile);
        headerFile = nullptr;
        fclose(sourceFile);
        sourceFile = nullptr;
    }
}

void ActionManager::GatherScriptFiles(const std::string& dir, std::vector<std::string>& outFiles)
{
    // Recursively iterate through the Script directory and find .lua files.
    std::function<void(std::string)> searchDirectory = [&](std::string dirPath)
    {
        std::vector<std::string> subDirectories;
        DirEntry dirEntry = { };

        SYS_OpenDirectory(dirPath, dirEntry);

        while (dirEntry.mValid)
        {
            if (dirEntry.mDirectory)
            {
                // Ignore this directory and parent directory.
                if (dirEntry.mFilename[0] != '.')
                {
                    subDirectories.push_back(dirEntry.mFilename);
                }
            }
            else
            {
                const char* extension = strrchr(dirEntry.mFilename, '.');

                if (strcmp(dirEntry.mFilename, "LuaPanda.lua") != 0 &&
                    extension != nullptr &&
                    strcmp(extension, ".lua") == 0)
                {
                    std::string path = dirPath + dirEntry.mFilename;
                    outFiles.push_back(path);
                }
            }

            SYS_IterateDirectory(dirEntry);
        }

        SYS_CloseDirectory(dirEntry);

        // Discover files of subdirectories.
        for (uint32_t i = 0; i < subDirectories.size(); ++i)
        {
            std::string subDirPath = dirPath + subDirectories[i] + "/";
            searchDirectory(subDirPath);
        }
    };

    searchDirectory(dir);
}

void ActionManager::ObfuscatePackagedContent(const std::string& packagedDir)
{
    uint32_t fileCount = 0;
    uint32_t failCount = 0;

    // Deliberately extension-driven rather than driven off the cook lists: this
    // way it also catches whatever a build-target addon's CookAsset wrote, the
    // engine + project + package script copies, and the registry -- one pass, no
    // per-producer wiring.
    //
    // Everything not listed here stays readable on purpose. Config.ini and the
    // .octp are boot files; shaders and icons carry no user content; raw assets
    // (.png/.json/.mp4/.rcss) are read by addon code and UILoader that own their
    // own file I/O and would break with no useful diagnostic.
    std::function<void(std::string)> searchDirectory = [&](std::string dirPath)
    {
        std::vector<std::string> subDirectories;
        DirEntry dirEntry = { };

        SYS_OpenDirectory(dirPath, dirEntry);

        while (dirEntry.mValid)
        {
            if (dirEntry.mDirectory)
            {
                if (dirEntry.mFilename[0] != '.')
                {
                    subDirectories.push_back(dirEntry.mFilename);
                }
            }
            else
            {
                const char* extension = strrchr(dirEntry.mFilename, '.');

                const bool obfuscate =
                    (extension != nullptr && strcmp(extension, ".oct") == 0) ||
                    (extension != nullptr && strcmp(extension, ".lua") == 0) ||
                    (strcmp(dirEntry.mFilename, "AssetRegistry.txt") == 0);

                if (obfuscate)
                {
                    const std::string path = dirPath + dirEntry.mFilename;

                    if (ContentObfuscation::EncodeFileInPlace(path.c_str()))
                    {
                        ++fileCount;
                    }
                    else
                    {
                        ++failCount;
                        AppendBuildOutput("Warning: could not obfuscate " + path + "\n");
                    }
                }
            }

            SYS_IterateDirectory(dirEntry);
        }

        SYS_CloseDirectory(dirEntry);

        for (uint32_t i = 0; i < subDirectories.size(); ++i)
        {
            searchDirectory(dirPath + subDirectories[i] + "/");
        }
    };

    searchDirectory(packagedDir);

    AppendBuildOutput("Obfuscated " + std::to_string(fileCount) + " files.\n");

    if (failCount > 0)
    {
        AppendBuildOutput("Warning: " + std::to_string(failCount) +
                          " file(s) could not be obfuscated and shipped in the clear.\n");
    }
}

bool ActionManager::PackPackagedContent(const std::string& packagedDir,
                                        const std::string& projectName,
                                        bool contentIsEmbedded)
{
    std::vector<ContentPak::SourceFile> files;
    std::vector<std::string> discard;

    // Keys are stored package-relative with forward slashes -- exactly the form
    // the runtime asks with ("Game/Assets/T.oct", "Engine/Assets/T_White.oct",
    // "Game/Scripts/Player.lua"), so no path canonicalisation has to agree across
    // platforms at load time.
    std::function<void(std::string, std::string)> searchDirectory =
        [&](std::string dirPath, std::string relativePath)
    {
        std::vector<std::string> subDirectories;
        DirEntry dirEntry = { };

        SYS_OpenDirectory(dirPath, dirEntry);

        while (dirEntry.mValid)
        {
            if (dirEntry.mDirectory)
            {
                if (dirEntry.mFilename[0] != '.')
                {
                    subDirectories.push_back(dirEntry.mFilename);
                }
            }
            else
            {
                const char* extension = strrchr(dirEntry.mFilename, '.');

                // Shaders, the .octp and the registry go in too, so a packed
                // build ships as just the executable plus Content.pak. All are
                // read through Stream after the pak is mounted -- the .octp
                // inside LoadProject, and the Vulkan shaders via
                // ContentPak::List, since those are enumerated rather than named.
                //
                // Config.ini stays out: ReadEngineConfig runs before the mount
                // and falls back to the copy embedded in the executable.
                const bool isContent =
                    (extension != nullptr && strcmp(extension, ".oct") == 0) ||
                    (extension != nullptr && strcmp(extension, ".lua") == 0);

                const bool isSupport =
                    (extension != nullptr && strcmp(extension, ".vert") == 0) ||
                    (extension != nullptr && strcmp(extension, ".frag") == 0) ||
                    (extension != nullptr && strcmp(extension, ".comp") == 0) ||
                    (extension != nullptr && strcmp(extension, ".octp") == 0) ||
                    (strcmp(dirEntry.mFilename, "AssetRegistry.txt") == 0);

                if (isSupport || (isContent && !contentIsEmbedded))
                {
                    ContentPak::SourceFile entry;
                    entry.mKey = relativePath + dirEntry.mFilename;
                    entry.mSourcePath = dirPath + dirEntry.mFilename;
                    files.push_back(entry);
                }
                else if (isContent)
                {
                    // Already compiled into the executable as byte arrays, and
                    // LoadAsset prefers the embedded copy, so packing these too
                    // would ship every asset twice. The loose originals are dead
                    // weight either way -- drop them.
                    discard.push_back(dirPath + dirEntry.mFilename);
                }
            }

            SYS_IterateDirectory(dirEntry);
        }

        SYS_CloseDirectory(dirEntry);

        for (uint32_t i = 0; i < subDirectories.size(); ++i)
        {
            searchDirectory(dirPath + subDirectories[i] + "/",
                            relativePath + subDirectories[i] + "/");
        }
    };

    searchDirectory(packagedDir, "");

    if (files.empty())
    {
        AppendBuildOutput("Content Pak: nothing to pack.\n");
        return false;
    }

    const std::string pakPath = packagedDir + "Content.pak";
    uint32_t entryCount = 0;

    if (!ContentPak::Build(pakPath.c_str(), files, entryCount))
    {
        AppendBuildOutput("ERROR: Content Pak build failed; shipping loose content instead.\n");
        SYS_RemoveFile(pakPath.c_str());
        return false;
    }

    // Only prune once the pak is known good -- a half-written pak plus deleted
    // originals would ship an unbootable package.
    for (size_t i = 0; i < files.size(); ++i)
    {
        SYS_RemoveFile(files[i].mSourcePath.c_str());
    }
    for (size_t i = 0; i < discard.size(); ++i)
    {
        SYS_RemoveFile(discard[i].c_str());
    }

    AppendBuildOutput("Content Pak: packed " + std::to_string(entryCount) + " files into Content.pak.\n");

    if (!discard.empty())
    {
        AppendBuildOutput("Content Pak: skipped " + std::to_string(discard.size()) +
                          " file(s) already embedded in the executable.\n");
    }
    return true;
}

void ActionManager::ClearWorld()
{
    GetEditorState()->SetSelectedNode(nullptr);
    //SetActiveLevel(nullptr);
    GetWorld(0)->Clear();

    ResetUndoRedo();
}

void ActionManager::DeleteAllNodes()
{
    if (!IsPlayingInEditor())
    {
        GetEditorState()->SetSelectedNode(nullptr);

        if (GetWorld(0)->GetRootNode() != nullptr)
        {
            EXE_DeleteNode(GetWorld(0)->GetRootNode());
        }
    }

}

void ActionManager::RecaptureAndSaveAllScenes()
{
    std::unordered_map<std::string, AssetStub*>& assetMap = AssetManager::Get()->GetAssetMap();

    // This will load all assets!
    for (auto& pair : assetMap)
    {
        if (pair.second->mType == Scene::GetStaticType())
        {
            Asset* asset = AssetManager::Get()->LoadAsset(*pair.second);
            Scene* scene = static_cast<Scene*>(asset);
            OCT_ASSERT(scene != nullptr);

            NodePtr temp = scene->Instantiate();
            scene->Capture(temp.Get());

            temp->Destroy();
            temp = nullptr;

            AssetManager::Get()->SaveAsset(*pair.second);
        }
    }
}

void ActionManager::ResaveAllAssets()
{
    std::unordered_map<std::string, AssetStub*>& assetMap = AssetManager::Get()->GetAssetMap();

    // This action is really meant for doing project-wide data updates when adding new serialized data to an asset.
    // It is important that assets are only loaded once if the LoadStream() / WriteStream() funcs are different
    EditorProgress::Begin("Resave All Assets", "Preparing...", /*cancellable*/ true);

    const int total = (int)assetMap.size();
    int done = 0;
    for (auto& pair : assetMap)
    {
        if (EditorProgress::WasCancelled())
            break;

        const std::string& name = pair.second ? pair.second->mName : std::string();
        std::string label = std::string("Saving ") + name;
        EditorProgress::Step(label.c_str(), done, total);

        Asset* asset = AssetManager::Get()->LoadAsset(*pair.second);
        AssetManager::Get()->SaveAsset(*pair.second);
        ++done;
    }

    // Refsweep afterwards to drop any assets that lost all references during
    // resave. Skip when the user cancelled, since partial state could
    // mis-classify still-referenced assets.
    if (!EditorProgress::WasCancelled())
    {
        EditorProgress::SetStatus("Finalizing (RefSweep)...");
        AssetManager::Get()->RefSweep();
    }

    EditorProgress::End();
}

void ActionManager::SaveAllDirty()
{
    int32_t scriptsSaved = 0;
    int32_t scriptsLeft = GetScriptEditorWindow()->SaveAllUnsaved(&scriptsSaved);

    std::vector<AssetStub*> dirty = AssetManager::Get()->GatherDirtyAssets();

    if (!dirty.empty())
    {
        EditorProgress::Begin("Save All", "Preparing...");
        const int total = (int)dirty.size();
        for (int i = 0; i < total; ++i)
        {
            std::string label = std::string("Saving ") + dirty[i]->mName;
            EditorProgress::Step(label.c_str(), i, total);
            AssetManager::Get()->SaveAsset(*dirty[i]);

            EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
            if (hookMgr != nullptr) hookMgr->FireOnAssetSaved(dirty[i]->mName.c_str());
        }
        EditorProgress::End();
    }

    LogDebug("Save All: %d assets, %d scripts.", (int)dirty.size(), scriptsSaved);
    if (scriptsLeft > 0)
    {
        LogWarning("Save All: %d untitled script(s) need Save As in the Script Editor.", scriptsLeft);
    }
}

// One folder per editor run, so everything deleted in a sitting is together.
static const std::string& GetAssetTrashStamp()
{
    static std::string sStamp;
    if (sStamp.empty())
    {
        time_t now = time(nullptr);
        struct tm local = {};
#if PLATFORM_WINDOWS
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char buffer[32];
        strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &local);
        sStamp = buffer;
    }
    return sStamp;
}

// Moves a file or folder into <Project>/Intermediate/Trash/<stamp>/, keeping its
// path under the project. Returns false when it could not be moved.
static bool MoveToAssetTrash(const std::string& path)
{
    namespace fs = std::filesystem;

    const std::string& projectDir = GetEngineState()->mProjectDirectory;
    if (projectDir.empty())
        return false;

    std::error_code ec;
    fs::path source = fs::path(path).lexically_normal();
    if (!fs::exists(source, ec))
        return false;

    fs::path relative = source.lexically_relative(fs::path(projectDir).lexically_normal());
    if (relative.empty() || *relative.begin() == "..")
    {
        relative = source.has_filename() ? source.filename() : source.parent_path().filename();
    }

    fs::path target = fs::path(projectDir) / "Intermediate" / "Trash" / GetAssetTrashStamp() / relative;
    fs::create_directories(target.parent_path(), ec);
    fs::remove_all(target, ec);

    ec.clear();
    fs::rename(source, target, ec);
    if (ec)
    {
        // Another drive, or a file something still has open: copy, then remove.
        ec.clear();
        fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec)
            return false;
        fs::remove_all(source, ec);
    }

    return true;
}

void ActionManager::DeleteAsset(AssetStub* stub)
{
    if (stub != nullptr)
    {
        if (GetEditorState()->GetSelectedAssetStub() == stub)
        {
            GetEditorState()->SetSelectedAssetStub(nullptr);
        }

        if (GetEditorState()->GetInspectedObject() == stub->mAsset)
        {
            GetEditorState()->InspectObject(nullptr, true);
        }

        GetEditorState()->RemoveFromInspectHistory(stub->mAsset);

        std::string path = stub->mPath;
        std::string assetName = stub->mName;
        AssetManager::Get()->PurgeAsset(stub->mName.c_str());

        const std::string metaPath = path + ".meta";
        if (SYS_DoesFileExist(metaPath.c_str(), false))
        {
            MoveToAssetTrash(metaPath);
        }

        if (MoveToAssetTrash(path))
        {
            LogDebug("Deleted %s. A copy is in Intermediate/Trash/%s/.", assetName.c_str(), GetAssetTrashStamp().c_str());
        }
        else
        {
            LogWarning("Could not move %s to the project trash; it was deleted for good.", path.c_str());
            SYS_RemoveFile(path.c_str());
        }

        EditorUIHookManager* hookMgr = EditorUIHookManager::Get();
        if (hookMgr != nullptr) hookMgr->FireOnAssetDeleted(assetName.c_str());
    }
    else
    {
        LogWarning("Can't delete null asset stub.");
    }
}

static bool IsAssetDirOrDescendant(AssetDir* candidate, AssetDir* target)
{
    while (candidate != nullptr)
    {
        if (candidate == target)
            return true;
        candidate = candidate->mParentDir;
    }
    return false;
}

void ActionManager::DeleteAssetDir(AssetDir* dir)
{
    if (dir != nullptr &&
        dir->mParentDir != nullptr &&
        dir->mParentDir != AssetManager::Get()->GetRootDirectory())
    {
        // DeleteSubdirectory()/Purge() below recursively deletes dir and its
        // entire subtree. Scrub any cached pointers into that subtree first,
        // otherwise they dangle the moment we free the memory.
        EditorState* es = GetEditorState();
        for (int i = 0; i < (int)AssetBrowserTab::Count; ++i)
        {
            if (IsAssetDirOrDescendant(es->mTabCurrentDir[i], dir))
            {
                es->mTabCurrentDir[i] = nullptr;
            }
        }
        es->ClearAssetDirHistory();

        for (auto it = es->mRevealAssetExpandDirs.begin(); it != es->mRevealAssetExpandDirs.end(); )
        {
            if (IsAssetDirOrDescendant(*it, dir))
                it = es->mRevealAssetExpandDirs.erase(it);
            else
                ++it;
        }

        if (IsAssetDirOrDescendant(es->mMouseHoveredAssetDir, dir))
        {
            es->mMouseHoveredAssetDir = nullptr;
        }

        std::string path = dir->mPath;
        dir->mParentDir->DeleteSubdirectory(dir->mName.c_str());

        if (MoveToAssetTrash(path))
        {
            LogDebug("Deleted folder %s. A copy is in Intermediate/Trash/%s/.", path.c_str(), GetAssetTrashStamp().c_str());
        }
        else
        {
            LogWarning("Could not move %s to the project trash; it was deleted for good.", path.c_str());
            SYS_RemoveDirectory(path.c_str());
        }
    }
    else
    {
        LogWarning("Can't delete null asset dir.");
    }
}

bool ActionManager::DuplicateNodes(std::vector<Node*> srcNodes)
{
    bool duplicated = false;

    // Don't use a vector reference for nodes param because we are going to modify the vector anyway.
    std::vector<Node*> dupedNodes;
    RemoveRedundantDescendants(srcNodes);

    OCT_ASSERT(srcNodes.size() > 0);
    dupedNodes = EXE_SpawnNodes(srcNodes);

    if (dupedNodes.size() > 0 &&
        dupedNodes.size() == srcNodes.size())
    {
        duplicated = true;

        for (uint32_t i = 0; i < srcNodes.size(); ++i)
        {
            Node* srcNode = srcNodes[i];
            Node* newNode = dupedNodes[i];
            Node* parent = srcNode->GetParent();
            if (parent == nullptr)
            {
                parent = srcNode;
            }

            parent->AddChild(newNode);
        }

        GetEditorState()->SetSelectedNode(nullptr);

        for (uint32_t i = 0; i < dupedNodes.size(); ++i)
        {
            GetEditorState()->AddSelectedNode(dupedNodes[i], false);
        }
    }

    return duplicated;
}

void ActionManager::AttachSelectedNodesToSocket(Node* newParent, const char* socketName)
{
    if (newParent == nullptr || socketName == nullptr)
        return;

    if (newParent->IsSceneLinked())
    {
        LogWarning("Cannot add child to scene-linked node. Unlink the scene first.");
        return;
    }

    std::vector<Node*> selNodes = GetEditorState()->GetSelectedNodes();

    for (uint32_t i = 0; i < selNodes.size(); ++i)
    {
        Node* child = selNodes[i];

        if (child == newParent || newParent->GetParent() == child)
            continue;

        if (!child->IsNode3D())
        {
            LogWarning("Only Node3D-derived nodes can be attached to a socket.");
            continue;
        }

        ActionManager::Get()->EXE_AttachNode(child, newParent, -1, -1, socketName);

        // Reparenting breaks the scene link, matching AttachSelectedNodes.
        if (newParent->GetParent() != GetWorld(0)->GetRootNode())
        {
            newParent->SetScene(nullptr);
        }
    }
}

void ActionManager::AttachSelectedNodes(Node* newParent, int32_t boneIdx)
{
    if (newParent == nullptr)
        return;

    if (newParent->IsSceneLinked())
    {
        LogWarning("Cannot add child to scene-linked node. Unlink the scene first.");
        return;
    }

    std::vector<Node*> selNodes = GetEditorState()->GetSelectedNodes();

    if (selNodes.size() == 0)
        return;

    for (uint32_t i = 0; i < selNodes.size(); ++i)
    {
        Node* child = selNodes[i];
        Node* parent = newParent;

        if (child == parent)
            continue;

        if (parent->GetParent() == child)
            continue;

        int32_t boneIndex = -1;

        if (child->As<Node3D>())
        {
            boneIndex = child->As<Node3D>()->GetParentBoneIndex();
        }

        if (child->GetParent() != parent ||
            boneIdx != boneIndex)
        {
            // TODO: Do one EXE for all nodes so user doesn't have to CTRL+Z N times.
            ActionManager::Get()->EXE_AttachNode(child, parent, -1, boneIdx);

            // Reparenting components should break the scene link.
            // For now, you cannot override scene instance children
            if (newParent->GetParent() != GetWorld(0)->GetRootNode())
            {
                newParent->SetScene(nullptr);
            }
        }
    }

}

// ---------------------------
// --------- ACTIONS ---------
// ---------------------------

static void MarkEditSceneDirty()
{
    Scene* sceneToDirty = nullptr;
    EditScene* editScene = GetEditorState()->GetEditScene();
    if (editScene)
    {
        sceneToDirty = editScene->mSceneAsset.Get<Scene>();
    }

    if (sceneToDirty)
    {
        sceneToDirty->SetDirtyFlag();
    }
}
void Action::Execute()
{
    MarkEditSceneDirty();
}

void Action::Reverse()
{
    MarkEditSceneDirty();
}

// ---- PluginAction ----

PluginAction::PluginAction(const char* name, DoFn doFn, UndoFn undoFn,
                           FreeFn freeFn, void* userData)
    : mName(name ? name : "plugin")
    , mDoFn(doFn)
    , mUndoFn(undoFn)
    , mFreeFn(freeFn)
    , mUserData(userData)
{
}

PluginAction::~PluginAction()
{
    if (mFreeFn)
    {
        mFreeFn(mUserData);
    }
}

void PluginAction::Execute()
{
    Action::Execute();
    if (mDoFn) mDoFn(mUserData);
}

void PluginAction::Reverse()
{
    Action::Reverse();
    if (mUndoFn) mUndoFn(mUserData);
}

const char* PluginAction::GetName()
{
    return mName.c_str();
}

// ---- ActionGroup ----

ActionGroup::ActionGroup(const char* name)
    : mName(name ? name : "Group")
{
}

ActionGroup::~ActionGroup()
{
    for (Action* a : mChildren)
    {
        delete a;
    }
}

void ActionGroup::Add(Action* a)
{
    if (a) mChildren.push_back(a);
}

void ActionGroup::Execute()
{
    Action::Execute();
    for (Action* a : mChildren)
    {
        a->Execute();
    }
}

void ActionGroup::Reverse()
{
    Action::Reverse();
    // Reverse in REVERSE order so dependencies unwind correctly.
    for (auto it = mChildren.rbegin(); it != mChildren.rend(); ++it)
    {
        (*it)->Reverse();
    }
}

const char* ActionGroup::GetName()
{
    return mName.c_str();
}

ActionEditProperty::ActionEditProperty(
    void* owner,
    PropertyOwnerType ownerType,
    const std::string& propName,
    uint32_t index,
    Datum value)
{
    mOwner = owner;
    mOwnerType = ownerType;
    mPropertyName = propName;
    mIndex = index;
    mValue = value;

    // Keep a reference
    if (mOwnerType == PropertyOwnerType::Asset)
    {
        mReferencedAsset = (Asset*)mOwner;
    }
}

void ActionEditProperty::GatherProps(std::vector<Property>& props)
{
    if (mOwnerType == PropertyOwnerType::Node)
    {
        Node* node = (Node*)mOwner;
        node->GatherProperties(props);
    }
    else if (mOwnerType == PropertyOwnerType::Asset)
    {
        Asset* asset = (Asset*)mReferencedAsset.Get<Asset>();
        if (asset)
        {
            asset->GatherProperties(props);
        }
    }
    else if (mOwnerType == PropertyOwnerType::Global)
    {
        GatherGlobalProperties(props);
    }
}

Property* ActionEditProperty::FindProp(std::vector<Property>& props, const std::string& name)
{
    Property* prop = nullptr;

    for (uint32_t i = 0; i < props.size(); ++i)
    {
        if (props[i].mName == name)
        {
            prop = &props[i];
            break;
        }
    }

    return prop;
}

void ActionEditProperty::Execute()
{
    Action::Execute();

    std::vector<Property> sProps;
    GatherProps(sProps);

    Property* prop = FindProp(sProps, mPropertyName);

    if (prop != nullptr)
    {
        if (prop->IsVector() && !prop->IsExternal() && mIndex >= prop->GetCount())
        {
            // In the case of Asset properties, they will be nil if not set, thus
            // when we regather script properties at the start of this function, the count will not include
            // those nil values.
            mIndex = prop->GetCount();
            prop->SetCount(prop->GetCount() + 1);
        }

        // TODO-NODE: Support undo/redo for AddPropertyArray. Until then, don't set value on OOB elements.
        if (mIndex < prop->GetCount())
        {
            mPreviousValue.Destroy();
            mPreviousValue.SetType(prop->GetType());
            mPreviousValue.SetCount(1);
            mPreviousValue.SetValue(prop->GetValue(mIndex));

            prop->SetValue(mValue.mData.vp, mIndex, 1);

            // TODO-NODE: Delete this? Shouldn't be necessary anymore now that we are using Imgui
            //   and gathering properties every frame.
#if 0
            // Script properties are stored internally and propagated to scripts
            // so after setting the value we need to refresh property widgets.
                if (!prop->IsExternal())
                {
                    PanelManager::Get()->GetPropertiesPanel()->RefreshProperties();
            }
#endif
        }
    }
}

void ActionEditProperty::Reverse()
{
    Action::Reverse();

    std::vector<Property> sProps;
    GatherProps(sProps);

    Property* prop = FindProp(sProps, mPropertyName);

    if (prop != nullptr)
    {
        // TODO-NODE: Support undo/redo for AddPropertyArray. Until then, don't set value on OOB elements.
        if (prop->GetCount() > mIndex)
        {
            prop->SetValue(mPreviousValue.GetValue(0), mIndex, 1);
        }

        // TODO-NODE: Delete this? Shouldn't be necessary anymore now that we are using Imgui
        //   and gathering properties every frame.
#if 0
        // Script properties are stored internally and propagated to scripts
        // so after setting the value we need to refresh property widgets.
        if (!prop->IsExternal())
        {
            PanelManager::Get()->GetPropertiesPanel()->RefreshProperties();
        }
#endif
    }
}

ActionEditProperties::ActionEditProperties(
    const std::vector<void*>& owners,
    PropertyOwnerType ownerType,
    const std::string& propName,
    uint32_t index,
    Datum value,
    DatumType sourceType)
{
    mOwners = owners;
    mOwnerType = ownerType;
    mPropertyName = propName;
    mIndex = index;
    mValue = value;
    mSourceType = sourceType;

    // Mirror ActionEditProperty's asset-ref hold for any asset-typed targets so
    // the previous Asset stays alive until this action is destroyed (matters
    // for undo). Only Node owners are expected in the multi-select path today,
    // but keep the branch parallel to the single-target action for future
    // extension to multi-asset edits.
    if (mOwnerType == PropertyOwnerType::Asset)
    {
        mReferencedAssets.reserve(mOwners.size());
        for (void* o : mOwners)
        {
            mReferencedAssets.push_back(AssetRef((Asset*)o));
        }
    }
}

void ActionEditProperties::GatherPropsFor(void* owner, std::vector<Property>& props)
{
    if (mOwnerType == PropertyOwnerType::Node)
    {
        Node* node = (Node*)owner;
        if (node != nullptr)
        {
            node->GatherProperties(props);
        }
    }
    else if (mOwnerType == PropertyOwnerType::Asset)
    {
        Asset* asset = (Asset*)owner;
        if (asset != nullptr)
        {
            asset->GatherProperties(props);
        }
    }
    else if (mOwnerType == PropertyOwnerType::Global)
    {
        GatherGlobalProperties(props);
    }
}

void ActionEditProperties::Execute()
{
    Action::Execute();

    mPreviousValues.assign(mOwners.size(), Datum());
    mApplied.assign(mOwners.size(), false);

    for (uint32_t i = 0; i < mOwners.size(); ++i)
    {
        std::vector<Property> props;
        GatherPropsFor(mOwners[i], props);

        Property* prop = nullptr;
        for (uint32_t p = 0; p < props.size(); ++p)
        {
            if (props[p].mName == mPropertyName)
            {
                prop = &props[p];
                break;
            }
        }

        // Skip silently: property doesn't exist on this target.
        if (prop == nullptr)
            continue;

        // Skip silently: same name but different DatumType. SetValue would
        // misinterpret bytes across types.
        if (prop->GetType() != mSourceType)
            continue;

        // Parity with ActionEditProperty's OOB-extend branch for internal
        // vector-backed properties (e.g. Script asset arrays).
        uint32_t writeIndex = mIndex;
        if (prop->IsVector() && !prop->IsExternal() && writeIndex >= prop->GetCount())
        {
            writeIndex = prop->GetCount();
            prop->SetCount(prop->GetCount() + 1);
        }

        if (writeIndex >= prop->GetCount())
            continue;

        mPreviousValues[i].Destroy();
        mPreviousValues[i].SetType(prop->GetType());
        mPreviousValues[i].SetCount(1);
        mPreviousValues[i].SetValue(prop->GetValue(writeIndex));

        prop->SetValue(mValue.mData.vp, writeIndex, 1);
        mApplied[i] = true;
    }
}

void ActionEditProperties::Reverse()
{
    Action::Reverse();

    for (uint32_t i = 0; i < mOwners.size(); ++i)
    {
        if (!mApplied[i])
            continue;

        std::vector<Property> props;
        GatherPropsFor(mOwners[i], props);

        Property* prop = nullptr;
        for (uint32_t p = 0; p < props.size(); ++p)
        {
            if (props[p].mName == mPropertyName)
            {
                prop = &props[p];
                break;
            }
        }

        if (prop == nullptr)
            continue;

        if (prop->GetType() != mSourceType)
            continue;

        if (prop->GetCount() > mIndex)
        {
            prop->SetValue(mPreviousValues[i].GetValue(0), mIndex, 1);
        }
    }
}

ActionEditTransforms::ActionEditTransforms(
    const std::vector<Node3D*>& nodes,
    const std::vector<glm::mat4>& newTransforms)
{
    mNodes = nodes;
    mNewTransforms = newTransforms;

    OCT_ASSERT(mNodes.size() == mNewTransforms.size());
}

void ActionEditTransforms::Execute()
{
    Action::Execute();

    mPrevTransforms.clear();

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        mPrevTransforms.push_back(mNodes[i]->GetTransform());
        mNodes[i]->SetTransform(mNewTransforms[i]);
    }
}

void ActionEditTransforms::Reverse()
{
    Action::Reverse();

    OCT_ASSERT(mPrevTransforms.size() == mNodes.size());

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        mNodes[i]->SetTransform(mPrevTransforms[i]);
    }
}

ActionEditWidgetTransforms::ActionEditWidgetTransforms(
    const std::vector<Widget*>& widgets,
    const std::vector<WidgetTransformData>& newTransforms)
{
    mWidgets = widgets;
    mNewTransforms = newTransforms;

    OCT_ASSERT(mWidgets.size() == mNewTransforms.size());
}

void ActionEditWidgetTransforms::Execute()
{
    Action::Execute();

    mPrevTransforms.clear();

    for (uint32_t i = 0; i < mWidgets.size(); ++i)
    {
        WidgetTransformData prev;
        prev.mOffset = mWidgets[i]->GetOffset();
        prev.mSize = mWidgets[i]->GetSize();
        prev.mRotation = mWidgets[i]->GetRotation();
        mPrevTransforms.push_back(prev);

        mWidgets[i]->SetOffset(mNewTransforms[i].mOffset.x, mNewTransforms[i].mOffset.y);
        mWidgets[i]->SetSize(mNewTransforms[i].mSize.x, mNewTransforms[i].mSize.y);
        mWidgets[i]->SetRotation(mNewTransforms[i].mRotation);
    }
}

void ActionEditWidgetTransforms::Reverse()
{
    Action::Reverse();

    OCT_ASSERT(mPrevTransforms.size() == mWidgets.size());

    for (uint32_t i = 0; i < mWidgets.size(); ++i)
    {
        mWidgets[i]->SetOffset(mPrevTransforms[i].mOffset.x, mPrevTransforms[i].mOffset.y);
        mWidgets[i]->SetSize(mPrevTransforms[i].mSize.x, mPrevTransforms[i].mSize.y);
        mWidgets[i]->SetRotation(mPrevTransforms[i].mRotation);
    }
}

ActionSpawnNodes::ActionSpawnNodes(const std::vector<TypeId>& types)
{
    mSrcTypes = types;
}

ActionSpawnNodes::ActionSpawnNodes(const std::vector<const char*>& typeNames)
{
    mSrcTypeNames = typeNames;
}

ActionSpawnNodes::ActionSpawnNodes(const std::vector<SceneRef>& scenes)
{
    mSrcScenes = scenes;
}

ActionSpawnNodes::ActionSpawnNodes(const std::vector<Node*>& srcNodes)
{
    std::vector<Node*> trimmedSrcNodes = srcNodes;
    RemoveRedundantDescendants(trimmedSrcNodes);

    mSrcNodes.resize(trimmedSrcNodes.size());

    for (uint32_t i = 0; i < mSrcNodes.size(); ++i)
    {
        mSrcNodes[i] = ResolvePtr(trimmedSrcNodes[i]);
    }
}

void ActionSpawnNodes::Execute()
{
    Action::Execute();

    if (mNodes.size() == 0)
    {
        // First time executing this action. We need to create the nodes from the src data.
        if (mSrcTypes.size() > 0)
        {
            for (uint32_t i = 0; i < mSrcTypes.size(); ++i)
            {
                NodePtr newNode = Node::Construct(mSrcTypes[i]);
                OCT_ASSERT(newNode);
                if (newNode)
                {
                    newNode->OnSpawnedInEditor();
                }
                mNodes.push_back(newNode);
            }
        }
        else if (mSrcTypeNames.size() > 0)
        {
            for (uint32_t i = 0; i < mSrcTypeNames.size(); ++i)
            {
                NodePtr newNode = Node::Construct(mSrcTypeNames[i]);
                OCT_ASSERT(newNode);
                if (newNode)
                {
                    newNode->OnSpawnedInEditor();
                }
                mNodes.push_back(newNode);
            }
        }
        else if (mSrcScenes.size() > 0)
        {
            for (uint32_t i = 0; i < mSrcScenes.size(); ++i)
            {
                Scene* scene = mSrcScenes[i].Get<Scene>();
                if (scene != nullptr)
                {
                    NodePtr newNode = scene->Instantiate();
                    if (newNode != nullptr)
                    {
                        newNode->SetPersistentUuid(0);
                        newNode->EnsurePersistentUuid();
                        mNodes.push_back(newNode);
                    }
                }
                else
                {
                    LogError("Null scene in ActionSpawnNodes::Execute()");
                }
            }
        }
        else if (mSrcNodes.size() > 0)
        {
            for (uint32_t i = 0; i < mSrcNodes.size(); ++i)
            {
                OCT_ASSERT(mSrcNodes[i] != nullptr);

                NodePtr newNode = mSrcNodes[i]->Clone(true, true, true);
                OCT_ASSERT(newNode);
                mNodes.push_back(newNode);
            }
        }
        else
        {
            LogError("Invalid src data for ActionSpawnNodes!");
        }
    }
    else 
    {
        // Second time and beyond. Restore exiled nodes and attach to correct parents.
        for (uint32_t i = 0; i < mNodes.size(); ++i)
        {
            ActionManager::Get()->RestoreExiledNode(mNodes[i]);

            if (mParents[i] != nullptr)
            {
                mNodes[i]->Attach(mParents[i].Get());
            }
            else if (mWasRoot[i])
            {
                OCT_ASSERT(mNodes.size() == 1);
                OCT_ASSERT(GetWorld(0)->GetRootNode() == nullptr);
                GetWorld(0)->SetRootNode(mNodes[i].Get());
            }
        }
    }
}

void ActionSpawnNodes::Reverse()
{
    Action::Reverse();

    if (mParents.size() == 0)
    {
        // First time reversing, track the parents and parent scene-links.
        for (uint32_t i = 0; i < mNodes.size(); ++i)
        {
            Node* parent = mNodes[i]->GetParent();
            mParents.push_back(ResolvePtr(parent));
            mWasRoot.push_back(mNodes[i] == GetWorld(0)->GetRootNode());
        }
    }

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        if (mParents[i] != nullptr)
        {
            mNodes[i]->Detach();
        }
        else if (mWasRoot[i])
        {
            OCT_ASSERT(mNodes.size() == 1);
            GetWorld(0)->SetRootNode(nullptr);
        }
        // Otherwise it's already detached: whoever attached it did so with an ActionAttachNode
        // of their own, as the controller routes do, and undo has reversed that first.

        ActionManager::Get()->ExileNode(mNodes[i]);
    }
}

ActionDeleteNodes::ActionDeleteNodes(const std::vector<Node*>& nodes)
{
    std::vector<Node*> trimmedNodes = nodes;
    RemoveRedundantDescendants(trimmedNodes);

    mNodes.resize(trimmedNodes.size());
    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        mNodes[i] = ResolvePtr(trimmedNodes[i]);
    }

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        mParents.push_back(ResolvePtr(mNodes[i]->GetParent()));
        if (mParents[i] != nullptr)
        {
            int32_t childIdx = mParents[i]->FindChildIndex(mNodes[i].Get());
            OCT_ASSERT(childIdx != -1);
            mChildIndices.push_back(childIdx);

            Node3D* node3d = mNodes[i]->As<Node3D>();
            if (node3d != nullptr)
            {
                mBoneIndices.push_back(node3d->GetParentBoneIndex());
            }
            else
            {
                mBoneIndices.push_back(-1);
            }
        }
        else
        {
            // This must be the root node being deleted.
            OCT_ASSERT(mNodes.size() == 1);

            mChildIndices.push_back(-1);
            mBoneIndices.push_back(-1);
        }
    }
}

void ActionDeleteNodes::Execute()
{
    Action::Execute();

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        // Actor is already spawned at this point.
        OCT_ASSERT(mNodes[i]->GetWorld() != nullptr);

        if (IsPlayingInEditor())
        {
            mNodes[i]->Destroy();
        }
        else
        {
            if (mParents[i] != nullptr)
            {
                mNodes[i]->Detach();
            }
            else
            {
                // We must be deleting the root node
                OCT_ASSERT(mNodes.size() == 1);
                OCT_ASSERT(mNodes[i] == GetWorld(0)->GetRootNode());
                GetWorld(0)->SetRootNode(nullptr);
            }

            ActionManager::Get()->ExileNode(mNodes[i]);
        }
    }
}

void ActionDeleteNodes::Reverse()
{
    Action::Reverse();

    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        ActionManager::Get()->RestoreExiledNode(mNodes[i]);

        if (mParents[i] != nullptr)
        {
            if (mBoneIndices[i] >= 0 &&
                mParents[i]->As<SkeletalMesh3D>() &&
                mNodes[i]->As<Node3D>())
            {
                // This node was attached to a bone!
                mNodes[i]->As<Node3D>()->AttachToBone(
                    mParents[i]->As<SkeletalMesh3D>(),
                    mBoneIndices[i], 
                    false, 
                    mChildIndices[i]);
            }
            else
            {
                // Normal attachment
                mParents[i]->AddChild(mNodes[i].Get(), mChildIndices[i]);
            }
            // TODO: Support attaching to the correct bone. 
            // Probably need to add extra parameter to Attach() to include child index.
        }
        else
        {
            // Must have deleted the root node.
            OCT_ASSERT(mNodes.size() == 1);
            OCT_ASSERT(GetWorld(0)->GetRootNode() == nullptr);
            GetWorld(0)->SetRootNode(mNodes[i].Get());
        }
    }
}

ActionAttachNode::ActionAttachNode(Node* node, Node* newParent, int32_t childIndex, int32_t boneIndex, const char* socketName)
{
    mNode = ResolvePtr(node);
    mNewParent = ResolvePtr(newParent);
    mPrevParent = ResolvePtr(node->GetParent());
    mChildIndex = childIndex;
    mPrevChildIndex = node->GetParent() ? node->GetParent()->FindChildIndex(node) : -1;
    mBoneIndex = boneIndex;
    mPrevBoneIndex = node->IsNode3D() ? node->As<Node3D>()->GetParentBoneIndex() : -1;
    mSocketName = (socketName != nullptr) ? socketName : "";
    // Captures the socket OR bone name -- AttachToBone records the bone's name
    // too, so this restores either kind of attachment on undo.
    mPrevSocketName = node->IsNode3D() ? node->As<Node3D>()->GetAttachSocket() : "";
    OCT_ASSERT(mNode);
    OCT_ASSERT(mNewParent);
}

void ActionAttachNode::Execute()
{
    Action::Execute();

    Node3D* node3d = mNode->As<Node3D>();
    SkeletalMesh3D* skParent = (mNewParent != nullptr) ? mNewParent->As<SkeletalMesh3D>() : nullptr;

    if (!mSocketName.empty() && skParent != nullptr && node3d != nullptr)
    {
        node3d->AttachToSocket(skParent, mSocketName.c_str(), true, mChildIndex);
    }
    else if (mBoneIndex >= 0 && skParent != nullptr && node3d != nullptr)
    {
        node3d->AttachToBone(skParent, mBoneIndex, true, mChildIndex);
    }
    else
    {
       mNode->Attach(mNewParent.Get(), true, mChildIndex);
    }
}

void ActionAttachNode::Reverse()
{
    Action::Reverse();

    Node3D* node3d = mNode->As<Node3D>();
    SkeletalMesh3D* skPrevParent = (mPrevParent != nullptr) ? mPrevParent->As<SkeletalMesh3D>() : nullptr;

    if (!mPrevSocketName.empty() && skPrevParent != nullptr && node3d != nullptr)
    {
        node3d->AttachToSocket(skPrevParent, mPrevSocketName.c_str(), true, mPrevChildIndex);
    }
    else if (mPrevBoneIndex >= 0 && skPrevParent != nullptr && node3d != nullptr)
    {
        node3d->AttachToBone(skPrevParent, mPrevBoneIndex, true, mPrevChildIndex);
    }
    else
    {
        mNode->Attach(mPrevParent.Get(), true, mPrevChildIndex);
    }
}

ActionSetRootNode::ActionSetRootNode(Node* newRoot)
{
    mNewRoot = ResolvePtr(newRoot);
    mOldRoot = ResolvePtr(GetWorld(0)->GetRootNode());
    mNewRootParent = ResolvePtr(mNewRoot->GetParent());
    mNewRootChildIndex = mNewRootParent ? mNewRootParent->FindChildIndex(mNewRoot.Get()) : -1;

    OCT_ASSERT(mNewRoot != mOldRoot);
    OCT_ASSERT(mNewRoot != nullptr);
    OCT_ASSERT(mOldRoot != nullptr);
    OCT_ASSERT(mNewRootParent != nullptr && mNewRootChildIndex != -1);
}

void ActionSetRootNode::Execute()
{
    Action::Execute();

    mNewRoot->Detach(true);
    GetWorld(0)->SetRootNode(mNewRoot.Get());
    mOldRoot->Attach(mNewRoot.Get(), true);
    mOldRoot->SetScene(nullptr);
}

void ActionSetRootNode::Reverse()
{
    Action::Reverse();

    mOldRoot->Detach(true);
    GetWorld(0)->SetRootNode(mOldRoot.Get());
    mNewRoot->Attach(mNewRootParent.Get(), true, mNewRootChildIndex);
    mNewRoot->SetScene(nullptr);
}

ActionSetWorldRotation::ActionSetWorldRotation(Node3D* node, glm::quat rot)
{
    mNode = node;
    mNewRotation = rot;
    mPrevRotation = node->GetWorldRotationQuat();
    OCT_ASSERT(mNode);
}

void ActionSetWorldRotation::Execute()
{
    Action::Execute();

    mNode->SetWorldRotation(mNewRotation);
}

void ActionSetWorldRotation::Reverse()
{
    Action::Reverse();

    mNode->SetWorldRotation(mPrevRotation);
}

ActionSetWorldPosition::ActionSetWorldPosition(Node3D* node, glm::vec3 pos)
{
    mNode = node;
    mNewPosition = pos;
    mPrevPosition = node->GetWorldPosition();
    OCT_ASSERT(mNode);
}

void ActionSetWorldPosition::Execute()
{
    Action::Execute();

    mNode->SetWorldPosition(mNewPosition);
}

void ActionSetWorldPosition::Reverse()
{
    Action::Reverse();

    mNode->SetWorldPosition(mPrevPosition);
}

ActionSetWorldScale::ActionSetWorldScale(Node3D* node, glm::vec3 scale)
{
    mNode = node;
    mNewScale = scale;
    mPrevScale = node->GetWorldScale();
    OCT_ASSERT(mNode);
}

void ActionSetWorldScale::Execute()
{
    Action::Execute();

    mNode->SetWorldScale(mNewScale);
}

void ActionSetWorldScale::Reverse()
{
    Action::Reverse();

    mNode->SetWorldScale(mPrevScale);
}

ActionUnlinkScene::ActionUnlinkScene(Node* node)
{
    mNode = node;
    mScene = node->GetScene();
    OCT_ASSERT(mNode);
}

void ActionUnlinkScene::Execute()
{
    Action::Execute();

    mNode->BreakSceneLink();
}

void ActionUnlinkScene::Reverse()
{
    Action::Reverse();

    mNode->SetScene(mScene.Get<Scene>());
}

ActionResetScene::ActionResetScene(Node* node)
{
    mNode = node;
    mScene = node->GetScene();
    OCT_ASSERT(mNode);
    OCT_ASSERT(mScene != nullptr);

}

// Writes `values` onto `node`. Twice when it has a script: assigning the script in the
// first pass is what makes its fields exist for the second.
static void WriteNodeProperties(Node* node, const std::vector<Property>& values)
{
    std::vector<Property> props;
    node->GatherProperties(props);
    CopyPropertyValues(props, values);

    if (node->GetScript() != nullptr)
    {
        props.clear();
        node->GatherProperties(props);
        CopyPropertyValues(props, values);
    }
}

void ActionResetScene::Execute()
{
    Action::Execute();

    mSaved.clear();

    Scene* scene = mScene.Get<Scene>();
    if (scene == nullptr)
        return;

    // Every node of the instance is compared with a fresh copy of the linked scene
    // and put back to it wherever it differs.
    NodePtr defaultRoot = scene->Instantiate();
    if (defaultRoot == nullptr)
        return;

    auto revertNode = [&](Node* live, Node* def, bool isRoot)
    {
        std::vector<Property> liveProps;
        std::vector<Property> defProps;
        live->GatherProperties(liveProps);
        def->GatherProperties(defProps);

        std::vector<Property> toApply;
        for (Property& prop : liveProps)
        {
            if (prop.mType == DatumType::Function)
                continue;

            // Where an instance sits and what it is called belong to the scene that
            // places it, not to the linked scene.
            if (isRoot && (prop.mName == "Name" || prop.mName == "Position" || prop.mName == "Rotation"))
                continue;

            Property* defProp = FindProperty(defProps, prop.mName);
            if (defProp == nullptr || defProp->mType != prop.mType)
                continue;
            if (prop == *defProp)
                continue;

            SavedValue saved;
            saved.mNode = ResolveWeakPtr<Node>(live);
            saved.mValue.DeepCopy(prop, true);
            mSaved.push_back(saved);

            toApply.emplace_back();
            toApply.back().DeepCopy(*defProp, true);
        }

        if (!toApply.empty())
            WriteNodeProperties(live, toApply);
    };

    revertNode(mNode, defaultRoot.Get(), true);

    std::vector<Node*> descendants;
    mNode->Traverse([&](Node* node)
    {
        if (node != mNode)
            descendants.push_back(node);
        return true;
    });

    for (Node* node : descendants)
    {
        Node* def = FindSubSceneNode(defaultRoot.Get(), GetSubSceneNodeKey(mNode, node), FindRelativeNodePath(mNode, node));
        if (def != nullptr && def->GetType() == node->GetType())
            revertNode(node, def, false);
    }

    defaultRoot->Destroy();
}

void ActionResetScene::Reverse()
{
    Action::Reverse();

    // Put back each value the revert replaced, node by node.
    for (size_t i = 0; i < mSaved.size();)
    {
        Node* node = mSaved[i].mNode.Get();
        std::vector<Property> values;
        size_t j = i;
        for (; j < mSaved.size() && mSaved[j].mNode.Get() == node; ++j)
            values.push_back(mSaved[j].mValue);

        if (node != nullptr)
            WriteNodeProperties(node, values);
        i = j;
    }
}

ActionSetInstanceColors::ActionSetInstanceColors(const std::vector<ActionSetInstanceColorsData>& data)
{
    // Don't call this action with no color data to change.
    OCT_ASSERT(data.size() > 0);

    mData = data;

    mPrevData.resize(mData.size());
    for (uint32_t i = 0; i < data.size(); ++i)
    {
        mPrevData[i].mMesh3d = mData[i].mMesh3d;
        mPrevData[i].mColors = mData[i].mMesh3d->GetInstanceColors();
        mPrevData[i].mBakedLight = mData[i].mMesh3d->HasBakedLighting();
    }
}

void ActionSetInstanceColors::Execute()
{
    Action::Execute();

    for (uint32_t i = 0; i < mData.size(); ++i)
    {
        mData[i].mMesh3d->SetInstanceColors(mData[i].mColors, mData[i].mBakedLight);
    }
}

void ActionSetInstanceColors::Reverse()
{
    Action::Reverse();

    for (uint32_t i = 0; i < mPrevData.size(); ++i)
    {
        mPrevData[i].mMesh3d->SetInstanceColors(mPrevData[i].mColors, mPrevData[i].mBakedLight);
    }
}

ActionSetInstanceData::ActionSetInstanceData(InstancedMesh3D* instMesh, int32_t startIndex, const std::vector<MeshInstanceData>& data)
{
    mInstMesh = instMesh;
    mData = data;
    mStartIndex = startIndex;
    mData = data;

    if (mStartIndex < 0)
    {
        // Negative start index means set entire array of instance data
        mPrevData = mInstMesh->GetInstanceData();
    }
    else
    {
        // We are only setting a subset of the data
        for (int32_t i = mStartIndex; (i < (int32_t)mInstMesh->GetNumInstances()) && (i < mStartIndex + data.size()); ++i)
        {
            mPrevData.push_back(mInstMesh->GetInstanceData(i));
        }
    }
}

void ActionSetInstanceData::Execute()
{
    Action::Execute();

    if (mStartIndex < 0)
    {
        mInstMesh->SetInstanceData(mData);
    }
    else
    {
        // Remove X num of instance data
        int32_t removeEnd = int32_t(mStartIndex + mData.size());
        removeEnd = glm::min<uint32_t>(removeEnd, (int32_t)mInstMesh->GetNumInstances());
        for (int32_t i = removeEnd - 1; i >= mStartIndex; --i)
        {
            mInstMesh->RemoveInstanceData(i);
        }

        // Add X num of new instance data
        for (int32_t i = 0; i < mData.size(); ++i)
        {
            mInstMesh->AddInstanceData(mData[i], mStartIndex + i);
        }
    }
}

void ActionSetInstanceData::Reverse()
{
    Action::Reverse();

    if (mStartIndex < 0)
    {
        mInstMesh->SetInstanceData(mPrevData);
    }
    else
    {
        // Remove X num of instance data
        int32_t removeEnd = int32_t(mStartIndex + mPrevData.size());
        removeEnd = glm::min<uint32_t>(removeEnd, (int32_t)mInstMesh->GetNumInstances());
        for (int32_t i = removeEnd - 1; i >= mStartIndex; --i)
        {
            mInstMesh->RemoveInstanceData(i);
        }

        // Add X num of new instance data
        for (int32_t i = 0; i < mPrevData.size(); ++i)
        {
            mInstMesh->AddInstanceData(mPrevData[i], mStartIndex + i);
        }
    }
}

// ---------------------------------------------------------------------------
// ActionReplaceWithAsset
// ---------------------------------------------------------------------------

ActionReplaceWithAsset::ActionReplaceWithAsset(Asset* asset, const std::vector<Node*>& nodes)
{
    OCT_ASSERT(asset != nullptr);
    mAsset = asset;

    TypeId assetType = asset->GetType();

    if (assetType == StaticMesh::GetStaticType())
    {
        mMode = ReplaceMode::StaticMesh;
        for (Node* n : nodes)
        {
            StaticMesh3D* sm = n->As<StaticMesh3D>();
            if (sm)
            {
                mMeshNodes.push_back(sm);
                mPrevMeshes.push_back(StaticMeshRef(sm->GetStaticMesh()));
            }
        }
    }
    else if (assetType == MaterialLite::GetStaticType() ||
             assetType == MaterialBase::GetStaticType() ||
             assetType == MaterialInstance::GetStaticType())
    {
        mMode = ReplaceMode::Material;
        for (Node* n : nodes)
        {
            Mesh3D* mesh = n->As<Mesh3D>();
            if (mesh)
            {
                mMatNodes.push_back(mesh);
                mPrevMaterials.push_back(MaterialRef(mesh->GetMaterialOverride()));
            }
        }
    }
    else if (assetType == Scene::GetStaticType())
    {
        mMode = ReplaceMode::Scene;
        for (Node* n : nodes)
        {
            Node3D* node3d = n->As<Node3D>();
            if (node3d && node3d->GetParent())
            {
                SceneReplaceEntry entry;
                entry.mOriginal = ResolvePtr(n);
                entry.mParent = ResolvePtr(n->GetParent());
                entry.mChildIndex = n->GetParent()->FindChildIndex(n);
                mSceneEntries.push_back(entry);
            }
        }
    }
    else
    {
        LogWarning("ActionReplaceWithAsset: Unsupported asset type.");
        mMode = ReplaceMode::Invalid;
    }
}

void ActionReplaceWithAsset::Execute()
{
    Action::Execute();

    switch (mMode)
    {
    case ReplaceMode::StaticMesh:
    {
        StaticMesh* mesh = mAsset.Get<StaticMesh>();
        for (uint32_t i = 0; i < mMeshNodes.size(); ++i)
        {
            mMeshNodes[i]->SetStaticMesh(mesh);
        }
        break;
    }
    case ReplaceMode::Material:
    {
        Material* mat = mAsset.Get<Material>();
        for (uint32_t i = 0; i < mMatNodes.size(); ++i)
        {
            mMatNodes[i]->SetMaterialOverride(mat);
        }
        break;
    }
    case ReplaceMode::Scene:
    {
        Scene* scene = mAsset.Get<Scene>();
        if (scene == nullptr)
            break;

        for (uint32_t i = 0; i < mSceneEntries.size(); ++i)
        {
            SceneReplaceEntry& entry = mSceneEntries[i];

            if (entry.mSpawnedNode == nullptr)
            {
                // First execute: spawn and position
                NodePtr spawned = scene->Instantiate();
                if (spawned == nullptr)
                    continue;

                spawned->SetPersistentUuid(0);
                spawned->EnsurePersistentUuid();

                Node3D* orig3d = entry.mOriginal->As<Node3D>();
                Node3D* spawned3d = spawned->As<Node3D>();

                entry.mParent->AddChild(spawned.Get(), entry.mChildIndex);

                if (orig3d && spawned3d)
                {
                    spawned3d->SetWorldPosition(orig3d->GetWorldPosition());
                    spawned3d->SetWorldRotation(orig3d->GetWorldRotationQuat());
                    spawned3d->SetWorldScale(orig3d->GetWorldScale());
                }

                entry.mOriginal->Detach();
                ActionManager::Get()->ExileNode(entry.mOriginal);
                entry.mSpawnedNode = spawned;
            }
            else
            {
                // Re-execute: restore spawned, exile original
                ActionManager::Get()->RestoreExiledNode(entry.mSpawnedNode);
                entry.mParent->AddChild(entry.mSpawnedNode.Get(), entry.mChildIndex);

                entry.mOriginal->Detach();
                ActionManager::Get()->ExileNode(entry.mOriginal);
            }
        }
        break;
    }
    default:
        break;
    }
}

void ActionReplaceWithAsset::Reverse()
{
    Action::Reverse();

    switch (mMode)
    {
    case ReplaceMode::StaticMesh:
    {
        for (uint32_t i = 0; i < mMeshNodes.size(); ++i)
        {
            mMeshNodes[i]->SetStaticMesh(mPrevMeshes[i].Get<StaticMesh>());
        }
        break;
    }
    case ReplaceMode::Material:
    {
        for (uint32_t i = 0; i < mMatNodes.size(); ++i)
        {
            mMatNodes[i]->SetMaterialOverride(mPrevMaterials[i].Get<Material>());
        }
        break;
    }
    case ReplaceMode::Scene:
    {
        for (uint32_t i = 0; i < mSceneEntries.size(); ++i)
        {
            SceneReplaceEntry& entry = mSceneEntries[i];

            if (entry.mSpawnedNode != nullptr)
            {
                entry.mSpawnedNode->Detach();
                ActionManager::Get()->ExileNode(entry.mSpawnedNode);
            }

            ActionManager::Get()->RestoreExiledNode(entry.mOriginal);
            entry.mParent->AddChild(entry.mOriginal.Get(), entry.mChildIndex);
        }
        break;
    }
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// ActionReplaceWithInstancedMesh
// ---------------------------------------------------------------------------

ActionReplaceWithInstancedMesh::ActionReplaceWithInstancedMesh(const std::vector<Node*>& nodes, bool merge)
{
    // Collect valid StaticMesh3D nodes (excluding InstancedMesh3D)
    std::vector<StaticMesh3D*> validNodes;
    for (Node* n : nodes)
    {
        StaticMesh3D* sm = n->As<StaticMesh3D>();
        if (sm && !sm->IsInstancedMesh3D() && sm->GetStaticMesh() != nullptr)
        {
            validNodes.push_back(sm);
        }
    }

    if (merge)
    {
        // Group by mesh pointer: all nodes sharing a mesh become one InstancedMesh3D
        std::map<StaticMesh*, std::vector<StaticMesh3D*>> groups;
        for (StaticMesh3D* sm : validNodes)
        {
            groups[sm->GetStaticMesh()].push_back(sm);
        }

        for (auto& pair : groups)
        {
            GroupEntry group;
            StaticMesh3D* firstNode = pair.second[0];

            for (StaticMesh3D* sm : pair.second)
            {
                group.mOriginalNodes.push_back(ResolvePtr(sm));
                group.mOriginalParents.push_back(ResolvePtr(sm->GetParent()));
                group.mOriginalChildIndices.push_back(
                    sm->GetParent() ? sm->GetParent()->FindChildIndex(sm) : -1);
            }

            group.mInstancedParent = ResolvePtr(firstNode->GetParent());
            group.mInstancedChildIndex = firstNode->GetParent()
                ? firstNode->GetParent()->FindChildIndex(firstNode)
                : -1;

            mGroups.push_back(group);
        }
    }
    else
    {
        // 1:1 conversion: each StaticMesh3D becomes its own InstancedMesh3D
        for (StaticMesh3D* sm : validNodes)
        {
            GroupEntry group;
            group.mOriginalNodes.push_back(ResolvePtr(sm));
            group.mOriginalParents.push_back(ResolvePtr(sm->GetParent()));
            group.mOriginalChildIndices.push_back(
                sm->GetParent() ? sm->GetParent()->FindChildIndex(sm) : -1);

            group.mInstancedParent = ResolvePtr(sm->GetParent());
            group.mInstancedChildIndex = sm->GetParent()
                ? sm->GetParent()->FindChildIndex(sm)
                : -1;

            mGroups.push_back(group);
        }
    }
}

void ActionReplaceWithInstancedMesh::Execute()
{
    Action::Execute();

    if (mFirstExecute)
    {
        mFirstExecute = false;

        for (GroupEntry& group : mGroups)
        {
            // Create InstancedMesh3D
            NodePtr instNode = Node::Construct(InstancedMesh3D::GetStaticType());
            InstancedMesh3D* inst = instNode->As<InstancedMesh3D>();

            StaticMesh3D* firstSrc = group.mOriginalNodes[0]->As<StaticMesh3D>();
            inst->SetStaticMesh(firstSrc->GetStaticMesh());
            inst->SetMaterialOverride(firstSrc->GetMaterialOverride());
            inst->SetName(firstSrc->GetStaticMesh()->GetName() + "_Instanced");

            // Populate instance data from each source node
            for (uint32_t i = 0; i < group.mOriginalNodes.size(); ++i)
            {
                Node3D* src3d = group.mOriginalNodes[i]->As<Node3D>();
                if (src3d)
                {
                    MeshInstanceData data;
                    data.mPosition = src3d->GetPosition();
                    data.mRotation = src3d->GetWorldRotationEuler();
                    data.mScale = src3d->GetWorldScale();
                    inst->AddInstanceData(data);
                }
            }

            // Attach to parent
            if (group.mInstancedParent != nullptr)
            {
                group.mInstancedParent->AddChild(instNode.Get(), group.mInstancedChildIndex);
            }

            group.mInstancedNode = instNode;

            // Exile all original nodes
            for (uint32_t i = 0; i < group.mOriginalNodes.size(); ++i)
            {
                group.mOriginalNodes[i]->Detach();
                ActionManager::Get()->ExileNode(group.mOriginalNodes[i]);
            }
        }
    }
    else
    {
        // Re-execute: restore instanced nodes, exile originals
        for (GroupEntry& group : mGroups)
        {
            ActionManager::Get()->RestoreExiledNode(group.mInstancedNode);
            if (group.mInstancedParent != nullptr)
            {
                group.mInstancedParent->AddChild(group.mInstancedNode.Get(), group.mInstancedChildIndex);
            }

            for (uint32_t i = 0; i < group.mOriginalNodes.size(); ++i)
            {
                group.mOriginalNodes[i]->Detach();
                ActionManager::Get()->ExileNode(group.mOriginalNodes[i]);
            }
        }
    }

    // Select the first instanced mesh
    if (!mGroups.empty() && mGroups[0].mInstancedNode != nullptr)
    {
        GetEditorState()->SetSelectedNode(mGroups[0].mInstancedNode.Get());
    }
}

void ActionReplaceWithInstancedMesh::Reverse()
{
    Action::Reverse();

    for (GroupEntry& group : mGroups)
    {
        // Remove instanced node
        if (group.mInstancedNode != nullptr)
        {
            group.mInstancedNode->Detach();
            ActionManager::Get()->ExileNode(group.mInstancedNode);
        }

        // Restore originals
        for (uint32_t i = 0; i < group.mOriginalNodes.size(); ++i)
        {
            ActionManager::Get()->RestoreExiledNode(group.mOriginalNodes[i]);
            if (group.mOriginalParents[i] != nullptr)
            {
                group.mOriginalParents[i]->AddChild(
                    group.mOriginalNodes[i].Get(),
                    group.mOriginalChildIndices[i]);
            }
        }
    }

    // Select first original node
    if (!mGroups.empty() && !mGroups[0].mOriginalNodes.empty())
    {
        GetEditorState()->SetSelectedNode(mGroups[0].mOriginalNodes[0].Get());
    }
}

// ---------------------------------------------------------------------------
// ActionReplaceWithStaticMesh
// ---------------------------------------------------------------------------

ActionReplaceWithStaticMesh::ActionReplaceWithStaticMesh(const std::vector<Node*>& nodes)
{
    for (Node* n : nodes)
    {
        InstancedMesh3D* inst = n->As<InstancedMesh3D>();
        if (inst && inst->GetNumInstances() > 0)
        {
            SplitEntry entry;
            entry.mOriginalNode = ResolvePtr(n);
            entry.mOriginalParent = ResolvePtr(n->GetParent());
            entry.mOriginalChildIndex = n->GetParent()
                ? n->GetParent()->FindChildIndex(n)
                : -1;
            mEntries.push_back(entry);
        }
    }
}

void ActionReplaceWithStaticMesh::Execute()
{
    Action::Execute();

    if (mFirstExecute)
    {
        mFirstExecute = false;

        for (SplitEntry& entry : mEntries)
        {
            InstancedMesh3D* inst = entry.mOriginalNode->As<InstancedMesh3D>();
            StaticMesh* mesh = inst->GetStaticMesh();
            Material* mat = inst->GetMaterialOverride();

            for (uint32_t i = 0; i < inst->GetNumInstances(); ++i)
            {
                const MeshInstanceData& instData = inst->GetInstanceData(i);

                NodePtr newNode = Node::Construct(StaticMesh3D::GetStaticType());
                StaticMesh3D* sm = newNode->As<StaticMesh3D>();
                sm->SetStaticMesh(mesh);
                sm->SetMaterialOverride(mat);
                sm->SetName(mesh ? mesh->GetName() : "StaticMesh3D");

                // Compute world transform from instance data
                // InstancedMesh3D stores world-space transforms in instance data
                sm->SetWorldPosition(instData.mPosition);
                sm->SetWorldRotation(instData.mRotation);
                sm->SetWorldScale(instData.mScale);

                if (entry.mOriginalParent != nullptr)
                {
                    entry.mOriginalParent->AddChild(newNode.Get());
                }

                entry.mCreatedNodes.push_back(newNode);
            }

            // Exile original
            entry.mOriginalNode->Detach();
            ActionManager::Get()->ExileNode(entry.mOriginalNode);
        }
    }
    else
    {
        // Re-execute: restore created, exile originals
        for (SplitEntry& entry : mEntries)
        {
            for (uint32_t i = 0; i < entry.mCreatedNodes.size(); ++i)
            {
                ActionManager::Get()->RestoreExiledNode(entry.mCreatedNodes[i]);
                if (entry.mOriginalParent != nullptr)
                {
                    entry.mOriginalParent->AddChild(entry.mCreatedNodes[i].Get());
                }
            }

            entry.mOriginalNode->Detach();
            ActionManager::Get()->ExileNode(entry.mOriginalNode);
        }
    }

    // Select first created node
    if (!mEntries.empty() && !mEntries[0].mCreatedNodes.empty())
    {
        GetEditorState()->SetSelectedNode(mEntries[0].mCreatedNodes[0].Get());
    }
}

void ActionReplaceWithStaticMesh::Reverse()
{
    Action::Reverse();

    for (SplitEntry& entry : mEntries)
    {
        // Remove created nodes
        for (uint32_t i = 0; i < entry.mCreatedNodes.size(); ++i)
        {
            entry.mCreatedNodes[i]->Detach();
            ActionManager::Get()->ExileNode(entry.mCreatedNodes[i]);
        }

        // Restore original
        ActionManager::Get()->RestoreExiledNode(entry.mOriginalNode);
        if (entry.mOriginalParent != nullptr)
        {
            entry.mOriginalParent->AddChild(
                entry.mOriginalNode.Get(),
                entry.mOriginalChildIndex);
        }
    }

    // Select first original
    if (!mEntries.empty())
    {
        GetEditorState()->SetSelectedNode(mEntries[0].mOriginalNode.Get());
    }
}

// ---------------------------------------------------------------------------
// ActionParentSelectedWith
// ---------------------------------------------------------------------------

ActionParentSelectedWith::ActionParentSelectedWith(
    const std::vector<Node*>& nodes,
    TypeId newParentType,
    ArrayOrientation arrayOrientation)
    : mNewParentType(newParentType)
    , mArrayOrientation(arrayOrientation)
{
    for (Node* node : nodes)
    {
        mNodes.push_back(ResolvePtr(node));
        mPrevParents.push_back(ResolvePtr(node->GetParent()));
        mPrevChildIndices.push_back(
            node->GetParent() ? node->GetParent()->FindChildIndex(node) : -1);
        mPrevBoneIndices.push_back(
            node->IsNode3D() ? node->As<Node3D>()->GetParentBoneIndex() : -1);
    }
}

void ActionParentSelectedWith::Execute()
{
    Action::Execute();

    if (mNodes.empty())
        return;

    if (mFirstExecute)
    {
        mFirstExecute = false;

        // Find insertion point: use first selected node's parent and position
        Node* firstNode = mNodes[0].Get();
        Node* insertionParent = firstNode->GetParent();
        int32_t insertionIndex = insertionParent ?
            insertionParent->FindChildIndex(firstNode) : -1;

        // Create the new parent node
        mCreatedParent = Node::Construct(mNewParentType);
        mCreatedParent->SetName("Parent");

        // Configure ArrayWidget if needed
        if (ArrayWidget* arrayWidget = mCreatedParent->As<ArrayWidget>())
        {
            arrayWidget->SetOrientation(mArrayOrientation);
        }

        // Store where we're inserting
        mCreatedParentParent = ResolvePtr(insertionParent);
        mCreatedParentChildIndex = insertionIndex;

        // Insert new parent at the first node's position
        if (insertionParent)
        {
            insertionParent->AddChild(mCreatedParent.Get(), insertionIndex);
        }

        // Reparent all selected nodes under the new parent
        for (uint32_t i = 0; i < mNodes.size(); ++i)
        {
            mNodes[i]->Attach(mCreatedParent.Get(), true, -1);
        }
    }
    else
    {
        // Re-execute: restore from exile
        ActionManager::Get()->RestoreExiledNode(mCreatedParent);

        if (mCreatedParentParent)
        {
            mCreatedParentParent->AddChild(
                mCreatedParent.Get(),
                mCreatedParentChildIndex);
        }

        // Reparent nodes again
        for (uint32_t i = 0; i < mNodes.size(); ++i)
        {
            mNodes[i]->Attach(mCreatedParent.Get(), true, -1);
        }
    }

    // Select the new parent
    GetEditorState()->SetSelectedNode(mCreatedParent.Get());
}

void ActionParentSelectedWith::Reverse()
{
    Action::Reverse();

    // Restore each node to its original parent
    for (uint32_t i = 0; i < mNodes.size(); ++i)
    {
        if (mPrevBoneIndices[i] >= 0 &&
            mPrevParents[i] &&
            mPrevParents[i]->As<SkeletalMesh3D>() &&
            mNodes[i]->As<Node3D>())
        {
            mNodes[i]->As<Node3D>()->AttachToBone(
                mPrevParents[i]->As<SkeletalMesh3D>(),
                mPrevBoneIndices[i],
                true,
                mPrevChildIndices[i]);
        }
        else if (mPrevParents[i])
        {
            mPrevParents[i]->AddChild(mNodes[i].Get(), mPrevChildIndices[i]);
        }
    }

    // Remove and exile the created parent
    mCreatedParent->Detach();
    ActionManager::Get()->ExileNode(mCreatedParent);

    // Restore selection to first original node
    if (!mNodes.empty())
    {
        GetEditorState()->SetSelectedNode(mNodes[0].Get());
    }
}

// ---------------------------------------------------------------------------
// ActionReplaceNodeType
// ---------------------------------------------------------------------------

ActionReplaceNodeType::ActionReplaceNodeType(Node* oldNode, TypeId newType)
    : mOldNode(ResolvePtr(oldNode))
    , mNewType(newType)
{
    OCT_ASSERT(oldNode != nullptr);
    if (oldNode != nullptr)
    {
        mParent = ResolvePtr(oldNode->GetParent());
        mChildIndex = oldNode->GetParent() ? oldNode->GetParent()->FindChildIndex(oldNode) : -1;
        mSavedUuid = oldNode->GetPersistentUuid();
    }
}

void ActionReplaceNodeType::Execute()
{
    Action::Execute();

    if (mOldNode == nullptr || mParent == nullptr)
        return;

    if (mFirstExecute)
    {
        mFirstExecute = false;

        // Create the new node.
        mNewNode = Node::Construct(mNewType);
        if (mNewNode == nullptr)
        {
            LogError("ActionReplaceNodeType: failed to construct new node type.");
            return;
        }

        // Property-by-name copy from old to new. We cannot use Node::Copy because
        // it asserts same type; instead mirror the loop at Node.cpp:359-397 which
        // matches Property entries by (name, type) and silently drops anything the
        // dst class doesn't publish — exactly what we want for a type morph.
        std::vector<Property> srcProps;
        mOldNode->GatherProperties(srcProps);
        std::vector<Property> dstProps;
        mNewNode->GatherProperties(dstProps);

        for (uint32_t i = 0; i < srcProps.size(); ++i)
        {
            Property* srcProp = &srcProps[i];
            Property* dstProp = nullptr;
            for (uint32_t j = 0; j < dstProps.size(); ++j)
            {
                if (dstProps[j].mName == srcProp->mName &&
                    dstProps[j].mType == srcProp->mType)
                {
                    dstProp = &dstProps[j];
                    break;
                }
            }
            if (dstProp != nullptr)
            {
                if (dstProp->IsVector())
                {
                    dstProp->ResizeVector(srcProp->GetCount());
                }
                else if (dstProp->mCount != srcProp->mCount)
                {
                    continue;
                }
                dstProp->SetValue(srcProp->mData.vp, 0, srcProp->mCount);
            }
            // Script prop can dynamically change gathered props — re-gather after.
            if (srcProp->mName == "Script")
            {
                dstProps.clear();
                mNewNode->GatherProperties(dstProps);
            }
        }

        // Move all children from old to new, preserving order. Each iteration
        // pops the current first child of mOldNode; captured pointers persist
        // in mMovedChildren for undo.
        mMovedChildren.clear();
        const uint32_t numChildren = mOldNode->GetNumChildren();
        for (uint32_t i = 0; i < numChildren; ++i)
        {
            NodePtr childPtr = ResolvePtr(mOldNode->GetChild(0));
            Node* child = childPtr.Get();
            if (child == nullptr) break;
            child->Detach();
            mNewNode->AddChild(child, -1);
            mMovedChildren.push_back(childPtr);
        }
    }
    else
    {
        // Re-execute after undo: restore new from exile and re-move children.
        ActionManager::Get()->RestoreExiledNode(mNewNode);
        for (uint32_t i = 0; i < mMovedChildren.size(); ++i)
        {
            if (mMovedChildren[i])
            {
                mMovedChildren[i]->Detach();
                mNewNode->AddChild(mMovedChildren[i].Get(), -1);
            }
        }
    }

    // Detach old, transfer UUID (must be BEFORE add-child so world's uuid map
    // sees the new node claim the id), insert new at old's slot, exile old.
    mOldNode->Detach();
    mOldNode->SetPersistentUuid(0);
    mNewNode->SetPersistentUuid(mSavedUuid);
    mParent->AddChild(mNewNode.Get(), mChildIndex);
    ActionManager::Get()->ExileNode(mOldNode);

    GetEditorState()->SetSelectedNode(mNewNode.Get());
}

void ActionReplaceNodeType::Reverse()
{
    Action::Reverse();

    if (mOldNode == nullptr || mNewNode == nullptr || mParent == nullptr)
        return;

    // Move children back to old, in original order.
    for (uint32_t i = 0; i < mMovedChildren.size(); ++i)
    {
        if (mMovedChildren[i])
        {
            mMovedChildren[i]->Detach();
            mOldNode->AddChild(mMovedChildren[i].Get(), -1);
        }
    }

    // Detach new, restore old at slot, transfer UUID back.
    mNewNode->Detach();
    mNewNode->SetPersistentUuid(0);
    ActionManager::Get()->RestoreExiledNode(mOldNode);
    mOldNode->SetPersistentUuid(mSavedUuid);
    mParent->AddChild(mOldNode.Get(), mChildIndex);
    ActionManager::Get()->ExileNode(mNewNode);

    GetEditorState()->SetSelectedNode(mOldNode.Get());
}

// ---------------------------------------------------------------------------
// EXE_ methods for replace actions
// ---------------------------------------------------------------------------

void ActionManager::EXE_ReplaceSelectedWithAsset(Asset* asset, const std::vector<Node*>& nodes)
{
    if (asset == nullptr || nodes.empty())
    {
        LogWarning("EXE_ReplaceSelectedWithAsset: Invalid asset or empty node list.");
        return;
    }

    ActionReplaceWithAsset* action = new ActionReplaceWithAsset(asset, nodes);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_ReplaceWithInstancedMesh(const std::vector<Node*>& nodes, bool merge)
{
    if (nodes.empty())
        return;

    ActionReplaceWithInstancedMesh* action = new ActionReplaceWithInstancedMesh(nodes, merge);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_ReplaceWithStaticMesh(const std::vector<Node*>& nodes)
{
    if (nodes.empty())
        return;

    ActionReplaceWithStaticMesh* action = new ActionReplaceWithStaticMesh(nodes);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_ParentSelectedWith(
    const std::vector<Node*>& nodes,
    TypeId parentType,
    ArrayOrientation arrayOrientation)
{
    if (nodes.size() < 1)
    {
        LogWarning("Parent Selected With requires at least 1 selected node.");
        return;
    }

    // Check for scene-linked nodes
    for (Node* node : nodes)
    {
        if (node->IsSceneLinkedChild())
        {
            LogError("Cannot reparent scene-linked nodes. Unlink the scene first.");
            return;
        }
    }

    ActionParentSelectedWith* action = new ActionParentSelectedWith(
        nodes, parentType, arrayOrientation);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_ReplaceNodeType(Node* oldNode, TypeId newType)
{
    if (oldNode == nullptr)
    {
        LogWarning("EXE_ReplaceNodeType: oldNode is null.");
        return;
    }
    if (oldNode->GetType() == newType)
    {
        // Same type, no-op.
        return;
    }
    if (oldNode->IsSceneLinkedChild())
    {
        LogError("Cannot replace a scene-linked node's type. Unlink the scene first.");
        return;
    }
    if (oldNode->GetParent() == nullptr)
    {
        LogError("Cannot replace the root node's type.");
        return;
    }

    ActionReplaceNodeType* action = new ActionReplaceNodeType(oldNode, newType);
    ActionManager::Get()->ExecuteAction(action);
}

// ======= Timeline Actions =======

void ActionManager::EXE_TimelineAddTrack(Timeline* timeline, TypeId trackType)
{
    ActionTimelineAddTrack* action = new ActionTimelineAddTrack(timeline, trackType);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_TimelineRemoveTrack(Timeline* timeline, int32_t trackIndex)
{
    ActionTimelineRemoveTrack* action = new ActionTimelineRemoveTrack(timeline, trackIndex);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_TimelineAddClip(Timeline* timeline, int32_t trackIndex, TypeId clipType, float startTime, float duration)
{
    ActionTimelineAddClip* action = new ActionTimelineAddClip(timeline, trackIndex, clipType, startTime, duration);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_TimelineRemoveClip(Timeline* timeline, int32_t trackIndex, int32_t clipIndex)
{
    ActionTimelineRemoveClip* action = new ActionTimelineRemoveClip(timeline, trackIndex, clipIndex);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_TimelineMoveClip(Timeline* timeline, int32_t trackIndex, int32_t clipIndex, float oldStartTime, float newStartTime)
{
    ActionTimelineMoveClip* action = new ActionTimelineMoveClip(timeline, trackIndex, clipIndex, oldStartTime, newStartTime);
    ActionManager::Get()->ExecuteAction(action);
}

void ActionManager::EXE_TimelineBindTrack(Timeline* timeline, int32_t trackIndex, uint64_t oldUuid, uint64_t newUuid, const std::string& oldName, const std::string& newName)
{
    ActionTimelineBindTrack* action = new ActionTimelineBindTrack(timeline, trackIndex, oldUuid, newUuid, oldName, newName);
    ActionManager::Get()->ExecuteAction(action);
}

// Static storage for assets needing upgrade (used in both headless and editor modes)
static std::vector<AssetStub*> sAssetsNeedingUpgrade;

bool ActionManager::CheckProjectNeedsUpgrade()
{
    // Check if any assets in the project are using old versions that need upgrading
    // Specifically, check for assets < ASSET_VERSION_UUID_WITH_NAME_FALLBACK (13)
    // This ensures UUID references have name fallback for reliable loading

    sAssetsNeedingUpgrade.clear();

    std::unordered_map<std::string, AssetStub*>& assetMap = AssetManager::Get()->GetAssetMap();

    for (auto& pair : assetMap)
    {
        AssetStub* stub = pair.second;
        if (stub == nullptr || stub->mEngineAsset)
            continue;

        // Read the asset header to check version
        Stream stream;
        if (stub->mPath.empty())
            continue;

        stream.ReadFile(stub->mPath.c_str(), true, sizeof(uint32_t) * 3 + sizeof(uint8_t) + sizeof(uint64_t));
        if (stream.GetSize() == 0)
            continue;

        AssetHeader header = Asset::ReadHeader(stream);

        // Check if asset needs upgrade (version < 13)
        if (header.mVersion < ASSET_VERSION_UUID_WITH_NAME_FALLBACK)
        {
            sAssetsNeedingUpgrade.push_back(stub);
        }
    }

    if (sAssetsNeedingUpgrade.size() > 0)
    {
        // Only show modal in non-headless mode (headless mode auto-upgrades)
        if (!IsHeadless())
        {
            EditorState* editorState = GetEditorState();
            editorState->mAssetsNeedingUpgrade = sAssetsNeedingUpgrade;
            editorState->mShowProjectUpgradeModal = true;
        }
        LogWarning("Project has %d assets that need to be upgraded to the new UUID format.", (int)sAssetsNeedingUpgrade.size());
        return true;
    }

    return false;
}

void ActionManager::UpgradeProject()
{
    // Use static storage in headless mode, EditorState in editor mode
    std::vector<AssetStub*>& assetsToUpgrade = IsHeadless() ? sAssetsNeedingUpgrade : GetEditorState()->mAssetsNeedingUpgrade;

    if (assetsToUpgrade.empty())
    {
        LogDebug("No assets need upgrading.");
        if (!IsHeadless())
        {
            GetEditorState()->mProjectUpgradeInProgress = false;
        }
        return;
    }

    if (!IsHeadless())
    {
        GetEditorState()->mProjectUpgradeInProgress = true;
    }

    LogDebug("Upgrading %d assets to new format...", (int)assetsToUpgrade.size());

    uint32_t upgradedCount = 0;
    uint32_t failedCount = 0;

    for (AssetStub* stub : assetsToUpgrade)
    {
        if (stub == nullptr)
            continue;

        // Load the asset if not already loaded
        bool wasLoaded = (stub->mAsset != nullptr);
        if (!wasLoaded)
        {
            AssetManager::Get()->LoadAsset(*stub);
        }

        if (stub->mAsset == nullptr)
        {
            LogError("Failed to load asset for upgrade: %s", stub->mPath.c_str());
            failedCount++;
            continue;
        }

        // Save the asset (this will write the new format with UUID + name fallback)
        AssetManager::Get()->SaveAsset(*stub);
        upgradedCount++;

        LogDebug("Upgraded asset: %s", stub->mAsset->GetName().c_str());

        // Unload if it wasn't loaded before
        if (!wasLoaded)
        {
            AssetManager::Get()->UnloadAsset(*stub);
        }
    }

    assetsToUpgrade.clear();
    sAssetsNeedingUpgrade.clear();

    if (!IsHeadless())
    {
        GetEditorState()->mProjectUpgradeInProgress = false;
    }

    LogDebug("Project upgrade complete. Upgraded: %d, Failed: %d", upgradedCount, failedCount);
}

// ---------------------------------------------------------------------------
// ActionSetVoxels
// ---------------------------------------------------------------------------

ActionSetVoxels::ActionSetVoxels(Voxel3D* voxel, const std::vector<VoxelChange>& changes)
    : mVoxel(voxel), mChanges(changes)
{
}

void ActionSetVoxels::Execute()
{
    if (mVoxel == nullptr) return;

    for (const auto& c : mChanges)
    {
        mVoxel->SetVoxel(c.x, c.y, c.z, c.newValue);
    }
}

void ActionSetVoxels::Reverse()
{
    if (mVoxel == nullptr) return;

    for (const auto& c : mChanges)
    {
        mVoxel->SetVoxel(c.x, c.y, c.z, c.oldValue);
    }
}

// ---------------------------------------------------------------------------
// ActionSetTerrainHeights
// ---------------------------------------------------------------------------

ActionSetTerrainHeights::ActionSetTerrainHeights(Terrain3D* terrain, const std::vector<TerrainHeightChange>& changes)
    : mTerrain(terrain), mChanges(changes)
{
}

void ActionSetTerrainHeights::Execute()
{
    if (mTerrain == nullptr) return;

    for (const auto& c : mChanges)
    {
        mTerrain->SetHeight(c.x, c.z, c.newHeight);
        mTerrain->mSplatmap[c.z * mTerrain->GetResolutionX() + c.x] = c.newSplat;
    }
    mTerrain->MarkDirty();
}

void ActionSetTerrainHeights::Reverse()
{
    if (mTerrain == nullptr) return;

    for (const auto& c : mChanges)
    {
        mTerrain->SetHeight(c.x, c.z, c.oldHeight);
        mTerrain->mSplatmap[c.z * mTerrain->GetResolutionX() + c.x] = c.oldSplat;
    }
    mTerrain->MarkDirty();
}

void ActionManager::EXE_SetTerrainHeights(Terrain3D* terrain, const std::vector<TerrainHeightChange>& changes)
{
    ActionSetTerrainHeights* action = new ActionSetTerrainHeights(terrain, changes);
    ActionManager::Get()->ExecuteAction(action);
}

// ---------------------------------------------------------------------------
// ActionPaintTiles
// ---------------------------------------------------------------------------

ActionPaintTiles::ActionPaintTiles(TileMap2D* tileMapNode, const std::vector<TilePaintChange>& changes)
    : mTarget(tileMapNode), mChanges(changes)
{
}

void ActionPaintTiles::Execute()
{
    if (mTarget == nullptr) return;
    TileMap* tileMap = mTarget->GetTileMap();
    if (tileMap == nullptr) return;

    for (const auto& c : mChanges)
    {
        tileMap->SetCell(c.mCellX, c.mCellY, c.mNewCell, c.mLayer);
    }
    mTarget->MarkDirty();
}

void ActionPaintTiles::Reverse()
{
    if (mTarget == nullptr) return;
    TileMap* tileMap = mTarget->GetTileMap();
    if (tileMap == nullptr) return;

    for (const auto& c : mChanges)
    {
        tileMap->SetCell(c.mCellX, c.mCellY, c.mOldCell, c.mLayer);
    }
    mTarget->MarkDirty();
}

void ActionManager::EXE_PaintTiles(TileMap2D* tileMapNode, const std::vector<TilePaintChange>& changes)
{
    ActionPaintTiles* action = new ActionPaintTiles(tileMapNode, changes);
    ActionManager::Get()->ExecuteAction(action);
}

#endif
