#if EDITOR

#include "MeasureTool.h"

#include "EditorState.h"
#include "Viewport3d.h"

#include "Nodes/3D/Camera3d.h"
#include "World.h"
#include "Line.h"
#include "Engine.h"
#include "Maths.h"

#include "imgui.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace MeasureTool
{

static bool sActive = false;
static std::vector<glm::vec3> sPoints;

static const glm::vec4 kLineColor(1.0f, 0.85f, 0.25f, 1.0f);

bool IsActive()
{
    return sActive;
}

void End()
{
    if (sActive)
        GetEditorState()->mSuppressNextSelectionClick = false;
    sActive = false;
    sPoints.clear();
}

void Toggle()
{
    if (sActive)
    {
        End();
        return;
    }

    sActive = true;
    sPoints.clear();
}

static float InterfaceScale()
{
    const float scale = GetEngineConfig()->mEditorInterfaceScale;
    return scale == 0.0f ? 1.0f : scale;
}

static bool PickPoint(glm::vec3& outPoint)
{
    Camera3D* camera = GetEditorState()->GetEditorCamera();
    if (camera == nullptr)
        return false;

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const int32_t x = (int32_t)(mouse.x * InterfaceScale());
    const int32_t y = (int32_t)(mouse.y * InterfaceScale());

    RayTestResult hit;
    camera->TraceScreenToWorld(x, y, ColGroupAll, hit);
    if (hit.mHitNode != nullptr)
    {
        outPoint = hit.mHitPosition;
        return true;
    }

    // Nothing with collision under the cursor: use the ground plane.
    glm::vec3 origin;
    glm::vec3 direction;
    if (camera->GetProjectionMode() == ProjectionMode::ORTHOGRAPHIC)
    {
        origin = camera->ScreenToWorldPosition(x, y);
        direction = camera->GetForwardVector();
    }
    else
    {
        origin = camera->GetWorldPosition();
        direction = glm::normalize(camera->ScreenToWorldPosition(x, y) - origin);
    }

    if (std::fabs(direction.y) < 1e-5f)
        return false;

    const float t = -origin.y / direction.y;
    if (t <= 0.0f)
        return false;

    outPoint = origin + direction * t;
    return true;
}

void Update()
{
    if (!sActive)
        return;

    if (IsPlayingInEditor() || ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        End();
        return;
    }

    Viewport3D* viewport = GetEditorState()->GetViewport3D();
    const bool overViewport = viewport != nullptr && viewport->ShouldHandleInput();

    // A click places a point instead of changing the selection.
    GetEditorState()->mSuppressNextSelectionClick = overViewport;

    if (overViewport && !ImGuizmo::IsOver())
    {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            glm::vec3 point;
            if (PickPoint(point))
                sPoints.push_back(point);
        }
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !sPoints.empty())
        {
            sPoints.pop_back();
        }
    }

    // Debug lines expire on their own, so they are re-added every frame.
    World* world = GetWorld(0);
    if (world != nullptr)
    {
        for (size_t i = 1; i < sPoints.size(); ++i)
            world->AddLine(Line(sPoints[i - 1], sPoints[i], kLineColor, 0.1f));
    }
}

static bool ToScreen(Camera3D* camera, const glm::vec3& world, ImVec2& out)
{
    // Points behind the camera project to nonsense.
    if (glm::dot(world - camera->GetWorldPosition(), camera->GetForwardVector()) <= 0.0f &&
        camera->GetProjectionMode() != ProjectionMode::ORTHOGRAPHIC)
    {
        return false;
    }

    const glm::vec3 screen = camera->WorldToScreenPosition(world);
    out = ImVec2(screen.x / InterfaceScale(), screen.y / InterfaceScale());
    return true;
}

static void Label(ImDrawList* draw, const ImVec2& pos, const char* text)
{
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 min(pos.x - size.x * 0.5f - 4.0f, pos.y - size.y * 0.5f - 2.0f);
    const ImVec2 max(pos.x + size.x * 0.5f + 4.0f, pos.y + size.y * 0.5f + 2.0f);
    draw->AddRectFilled(min, max, IM_COL32(20, 20, 24, 220), 3.0f);
    draw->AddText(ImVec2(min.x + 4.0f, min.y + 2.0f), IM_COL32(255, 220, 90, 255), text);
}

void Draw()
{
    if (!sActive)
        return;

    Camera3D* camera = GetEditorState()->GetEditorCamera();
    if (camera == nullptr)
        return;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    char text[96];
    float total = 0.0f;

    for (size_t i = 0; i < sPoints.size(); ++i)
    {
        ImVec2 screen;
        if (ToScreen(camera, sPoints[i], screen))
            draw->AddCircleFilled(screen, 4.0f, IM_COL32(255, 220, 90, 255));

        if (i > 0)
        {
            const float length = glm::length(sPoints[i] - sPoints[i - 1]);
            total += length;

            ImVec2 mid;
            if (ToScreen(camera, (sPoints[i] + sPoints[i - 1]) * 0.5f, mid))
            {
                snprintf(text, sizeof(text), "%.3f", length);
                Label(draw, mid, text);
            }
        }

        // The angle between the segments that meet at an inner point.
        if (i > 0 && i + 1 < sPoints.size())
        {
            const glm::vec3 a = Maths::SafeNormalize(sPoints[i - 1] - sPoints[i]);
            const glm::vec3 b = Maths::SafeNormalize(sPoints[i + 1] - sPoints[i]);
            const float degrees = glm::degrees(std::acos(glm::clamp(glm::dot(a, b), -1.0f, 1.0f)));
            if (ToScreen(camera, sPoints[i], screen))
            {
                snprintf(text, sizeof(text), "%.1f deg", degrees);
                Label(draw, ImVec2(screen.x, screen.y - 16.0f), text);
            }
        }
    }

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (sPoints.size() >= 2)
        snprintf(text, sizeof(text), "Measure: %.3f units over %d segments   (right-click removes a point, Esc ends)",
                 total, (int32_t)sPoints.size() - 1);
    else
        snprintf(text, sizeof(text), "Measure: click points in the viewport   (Esc ends)");

    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 min(viewport->Pos.x + (viewport->Size.x - size.x) * 0.5f - 10.0f,
                     viewport->Pos.y + viewport->Size.y - size.y - 40.0f);
    draw->AddRectFilled(min, ImVec2(min.x + size.x + 20.0f, min.y + size.y + 8.0f), IM_COL32(20, 20, 24, 230), 4.0f);
    draw->AddText(ImVec2(min.x + 10.0f, min.y + 4.0f), IM_COL32(255, 220, 90, 255), text);
}

}

#endif
