#if EDITOR

#include "EditorExtras.h"
#include "AssetInsight/AssetDatabase.h"
#include "TilePaint/TilePicker.h"

#include "AssetManager.h"
#include "Asset.h"
#include "Assets/Texture.h"
#include "Assets/MaterialLite.h"
#include "Assets/StaticMesh.h"
#include "Assets/SoundWave.h"

#include "imgui.h"

namespace EditorExtras
{

// A tooltip for the hovered asset row: the picture for a texture (or a material's
// first texture), and the numbers that matter for meshes and sounds.
//
// Only a texture is loaded for this, and only the one under the cursor. Everything
// else shows details when it happens to be in memory already.
void DrawAssetHoverPreview(AssetStub* stub)
{
    if (stub == nullptr || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        return;

    Texture* texture = nullptr;
    if (stub->mType == Texture::GetStaticType())
    {
        if (stub->mAsset == nullptr)
            AssetManager::Get()->LoadAsset(*stub);
        texture = stub->mAsset ? stub->mAsset->As<Texture>() : nullptr;
    }
    else if (stub->mAsset != nullptr)
    {
        if (MaterialLite* material = stub->mAsset->As<MaterialLite>())
            texture = material->GetTexture(0);
    }

    ImGui::BeginTooltip();
    ImGui::Text("%s", stub->mName.c_str());
    ImGui::TextDisabled("%s", GetAssetTypeName(stub->mType));

    if (texture != nullptr)
    {
        void* id = TilePicker::GetOrCreateImTextureID("AssetHoverPreview", texture);
        const float w = (float)texture->GetWidth();
        const float h = (float)texture->GetHeight();
        if (id != nullptr && w > 0.0f && h > 0.0f)
        {
            const float fit = 192.0f / (w > h ? w : h);
            ImGui::Image((ImTextureID)id, ImVec2(w * fit, h * fit));
        }
        ImGui::Text("%u x %u", texture->GetWidth(), texture->GetHeight());
    }
    else if (stub->mAsset != nullptr)
    {
        if (StaticMesh* mesh = stub->mAsset->As<StaticMesh>())
            ImGui::Text("%u vertices, %u triangles", mesh->GetNumVertices(), mesh->GetNumFaces());
        else if (SoundWave* wave = stub->mAsset->As<SoundWave>())
            ImGui::Text("%.1f s, %u Hz, %u ch%s", wave->GetDuration(), wave->GetSampleRate(), wave->GetNumChannels(),
                        wave->IsStreaming() ? ", streaming" : "");
    }

    ImGui::EndTooltip();
}

}

#endif
