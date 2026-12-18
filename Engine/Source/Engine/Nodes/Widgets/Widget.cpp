#include "Nodes/Widgets/Widget.h"
#include "System/SystemConstants.h"   // POLYPHASE_THREAD_LOCAL
#include "Renderer.h"
#include "InputDevices.h"
#include "Engine.h"
#include "Log.h"
#include "Maths.h"

#include "LuaBindings/Widget_Lua.h"

#include "Graphics/Graphics.h"

#if EDITOR
#include "EditorState.h"
#include "Viewport2d.h"
#include "GamePreview/GamePreview.h"
#endif

FORCE_LINK_DEF(Widget);
DEFINE_NODE(Widget, Node);

const char* Widget::sAnchorModeStrings[] =
{
    "Top Left",
    "Top Mid",
    "Top Right",
    "Mid Left",
    "Mid",
    "Mid Right",
    "Bottom Left",
    "Bottom Mid",
    "Bottom Right",

    "Top Stretch",
    "Mid Horizontal Stretch",
    "Bottom Stretch",

    "Left Stretch",
    "Mid Vertical Stretch",
    "Right Stretch",

    "Full Stretch",

    "Fill",
    "Fill Horizontal",
    "Fill Vertical"
};
static_assert(int32_t(AnchorMode::Count) == 19, "Need to update string conversion table");

bool Widget::HandlePropChange(Datum* datum, uint32_t index, const void* newValue)
{
    Property* prop = static_cast<Property*>(datum);

    OCT_ASSERT(prop != nullptr);
    Widget* widget = static_cast<Widget*>(prop->mOwner);
    bool success = false;

    if (prop->mName == "X")
    {
        widget->SetX(*(float*)newValue);
        success = true;
    }
    else if (prop->mName == "Y")
    {
        widget->SetY(*(float*)newValue);
        success = true;
    }
    else if (prop->mName == "Width")
    {
        widget->SetWidth(*(float*)newValue);
        success = true;
    }
    else if (prop->mName == "Height")
    {
        widget->SetHeight(*(float*)newValue);
        success = true;
    }
    else if (prop->mName == "Anchor")
    {
        widget->SetAnchorMode(*(AnchorMode*)newValue);
        success = true;
    }
    else if (prop->mName == "Color")
    {
        widget->SetColor(*(glm::vec4*)newValue);
        success = true;
    }

    widget->MarkDirty();

    return success;
}


Widget::Widget() :
    mTransform(1.0f),
    mColor(glm::vec4(1.0f, 1.0f, 1.0f, 1.0f)),
    mOffset(glm::vec2(0.0f, 0.0f)),
    mSize(glm::vec2(100.0f, 100.0f)),
    mPivot(glm::vec2(0.0f, 0.0f)),
    mScale(glm::vec2(1.0f, 1.0f)),
    mAbsoluteScale(glm::vec2(1.0f, 1.0f)),
    mRotation(0.0f),
    mAnchorMode(AnchorMode::TopLeft),
    mActiveMargins(0),
    mUseScissor(false),
    mOpacity(255)
{
    MarkDirty();

    SetName("Widget");

    mScissorRect = Rect(0.0f, 0.0f, LARGE_BOUNDS, LARGE_BOUNDS);
}

void Widget::Start()
{
    Node::Start();
}

void Widget::GatherProperties(std::vector<Property>& outProps)
{
    Node::GatherProperties(outProps);

    {
        SCOPED_CATEGORY("Widget");

        outProps.push_back(Property(DatumType::Byte, "Anchor", this, &mAnchorMode, 1, Widget::HandlePropChange, NULL_DATUM, int32_t(AnchorMode::Count), sAnchorModeStrings));
        outProps.push_back(Property(DatumType::Bool, "Scissor", this, &mUseScissor, 1, Widget::HandlePropChange));

        outProps.push_back(Property(DatumType::Vector2D, "Offset", this, &mOffset, 1, Widget::HandlePropChange));
        outProps.push_back(Property(DatumType::Vector2D, "Size", this, &mSize, 1, Widget::HandlePropChange));

        outProps.push_back(Property(DatumType::Color, "Color", this, &mColor, 1, Widget::HandlePropChange));
        outProps.push_back(Property(DatumType::Byte, "Opacity", this, &mOpacity, 1, Widget::HandlePropChange));
        outProps.push_back(Property(DatumType::Vector2D, "Pivot", this, &mPivot, 1, Widget::HandlePropChange));
        outProps.push_back(Property(DatumType::Vector2D, "Scale", this, &mScale, 1, Widget::HandlePropChange));
        outProps.push_back(Property(DatumType::Float, "Rotation", this, &mRotation, 1, Widget::HandlePropChange));
    }

    {
        SCOPED_CATEGORY("Tooltip");
        outProps.push_back(Property(DatumType::String, "Tooltip Name", this, &mTooltipName));
        outProps.push_back(Property(DatumType::String, "Tooltip Description", this, &mTooltipDescription));
    }
}

void Widget::SetVisible(bool visible)
{
    if (mVisible != visible)
    {
        Super::SetVisible(visible);

        // Because ticking is tied to visibility for widgets, we want to add
        // newly registered nodes to the World's newly registered list so that
        // it will tick before it is first rendered.
        if (mVisible && GetWorld() != nullptr)
        {
            GetWorld()->AddNewlyRegisteredNode(this);
        }
    }
}

void Widget::Render()
{
    GFX_SetScissor(int32_t(mScissorRect.mX + 0.5f),
        int32_t(mScissorRect.mY + 0.5f),
        int32_t(mScissorRect.mWidth + 0.5f),
        int32_t(mScissorRect.mHeight + 0.5f));
}

VertexType Widget::GetVertexType() const
{
    return VertexType::VertexUI;
}

// Refresh any data used for rendering based on this widget's state. Use dirty flag.
// Recursively update children.
void Widget::PrepareTick(std::vector<NodePtrWeak>& outTickNodes, bool game, bool recurse)
{
    // Widgets only tick when visible.
    if (IsVisible())
    {
        Node::PrepareTick(outTickNodes, game, recurse);
    }
    else
    {
        // Still want to start the widgets when they would have ticked
        if (game && !mHasStarted)
        {
            Start();
        }
    }
}

bool Widget::IsWidget() const
{
    return true;
}

Widget* Widget::GetParentWidget()
{
    return const_cast<Widget*>(const_cast<const Widget*>(this)->GetParentWidget());
}

const Widget* Widget::GetParentWidget() const
{
    const Widget* parentWidget = nullptr;
    const Node* parent = GetParent();

    if (parent && parent->IsWidget())
    {
        parentWidget = (const Widget*)parent;
    }

    return parentWidget;
}

Widget* Widget::GetChildWidget(int32_t index)
{
    Widget* childWidget = nullptr;
    Node* child = GetChild(index);

    if (child && child->IsWidget())
    {
        childWidget = (Widget*)child;
    }

    return childWidget;
}

void Widget::PreRender()
{
    if (IsDirty())
    {
        UpdateRect();
        UpdateColor();
    }
}

Rect Widget::GetRect()
{
    return mRect;
}

void Widget::SetX(float x)
{
    if (StretchX())
    {
        mOffset.x = PixelsToRatioX(x);
    }
    else
    {
        mOffset.x = x;
    }

    mActiveMargins &= (~MF_Left);
    MarkDirty();
}

void Widget::SetY(float y)
{
    if (StretchY())
    {
        mOffset.y = PixelsToRatioY(y);
    }
    else
    {
        mOffset.y = y;
    }

    mActiveMargins &= (~MF_Top);
    MarkDirty();
}

void Widget::SetWidth(float width)
{
    if (StretchX())
    {
        mSize.x = PixelsToRatioX(width);
    }
    else
    {
        mSize.x = width;
    }

    mActiveMargins &= (~MF_Right);
    MarkDirty();
}

void Widget::SetHeight(float height)
{
    if (StretchY())
    {
        mSize.y = PixelsToRatioY(height);
    }
    else
    {
        mSize.y = height;
    }

    mActiveMargins &= (~MF_Bottom);
    MarkDirty();
}


void Widget::SetXRatio(float x)
{
    if (StretchX())
    {
        mOffset.x = x;
    }
    else
    {
        mOffset.x = RatioToPixelsX(x);
    }

    mActiveMargins &= (~MF_Left);
    MarkDirty();
}

void Widget::SetYRatio(float y)
{
    if (StretchY())
    {
        mOffset.y = y;
    }
    else
    {
        mOffset.y = RatioToPixelsY(y);
    }

    mActiveMargins &= (~MF_Top);
    MarkDirty();
}

void Widget::SetWidthRatio(float width)
{
    if (StretchX())
    {
        mSize.x = width;
    }
    else
    {
        mSize.x = RatioToPixelsX(width);
    }

    mActiveMargins &= (~MF_Right);
    MarkDirty();
}

void Widget::SetHeightRatio(float height)
{
    if (StretchY())
    {
        mSize.y = height;
    }
    else
    {
        mSize.y = RatioToPixelsY(height);
    }

    mActiveMargins &= (~MF_Bottom);
    MarkDirty();
}

void Widget::SetLeftMargin(float left)
{
    mOffset.x = left;
    mActiveMargins |= MF_Left;
    MarkDirty();
}

void Widget::SetTopMargin(float top)
{
    mOffset.y = top;
    mActiveMargins |= MF_Top;
    MarkDirty();
}

void Widget::SetRightMargin(float right)
{
    mSize.x = right;
    mActiveMargins |= MF_Right;
    MarkDirty();
}

void Widget::SetBottomMargin(float bottom)
{
    mSize.y = bottom;
    mActiveMargins |= MF_Bottom;
    MarkDirty();
}


void Widget::SetPosition(float x, float y)
{
    SetX(x);
    SetY(y);
}

void Widget::SetDimensions(float width, float height)
{
    SetWidth(width);
    SetHeight(height);
}

void Widget::SetPosition(glm::vec2 position)
{
    SetPosition(position.x, position.y);
}

void Widget::SetDimensions(glm::vec2 dimensions)
{
    SetDimensions(dimensions.x, dimensions.y);
}

void Widget::SetRect(float x, float y, float width, float height)
{
    SetPosition(x, y);
    SetDimensions(width, height);
}

void Widget::SetRect(glm::vec2 position, glm::vec2 dimensions)
{
    SetPosition(position);
    SetDimensions(dimensions);
}

void Widget::SetRect(Rect rect)
{
    SetPosition(glm::vec2(rect.mX, rect.mY));
    SetDimensions(glm::vec2(rect.mWidth, rect.mHeight));
}

void Widget::SetRatios(float x, float y, float width, float height)
{
    SetXRatio(x);
    SetYRatio(y);
    SetWidthRatio(width);
    SetHeightRatio(height);
}

void Widget::SetMargins(float left, float top, float right, float bottom)
{
    SetLeftMargin(left);
    SetTopMargin(top);
    SetRightMargin(right);
    SetBottomMargin(bottom);
}

void Widget::SetOffset(float x, float y)
{
    mOffset.x = x;
    mOffset.y = y;
    MarkDirty();
}

glm::vec2 Widget::GetOffset() const
{
    return mOffset;
}

void Widget::SetSize(float x, float y)
{
    mSize.x = x;
    mSize.y = y;
    MarkDirty();
}

glm::vec2 Widget::GetSize() const
{
    return mSize;
}

AnchorMode Widget::GetAnchorMode() const
{
    return mAnchorMode;
}

void Widget::SetAnchorMode(AnchorMode anchorMode)
{
    if (mAnchorMode != anchorMode)
    {
        // When switching anchor mode, we must:
        // (1) Convert between pixel/percent offsets and sizes if stretching behavior changes.
        // (2) Handle Fill modes cleanly — Fill ignores mOffset/mSize on its filled axis, so
        //     we zero those (otherwise a FullStretch→FillHorizontal transition leaves
        //     mSize.x = parentWidth in pixels as a leftover ratio conversion, which is
        //     confusing in the Inspector). On the non-filled axis a Fill mode uses pixel
        //     semantics, so apply the standard ratio→pixel conversion.
        // (3) When LEAVING a Fill mode to a non-Fill mode, mSize on the previously-filled
        //     axis is 0 (invisible widget); restore it to a sensible value so the widget
        //     survives the transition.

        const bool oldStretchX = AnchorStretchesX(mAnchorMode);
        const bool oldStretchY = AnchorStretchesY(mAnchorMode);
        const bool newStretchX = AnchorStretchesX(anchorMode);
        const bool newStretchY = AnchorStretchesY(anchorMode);
        const bool oldFillsX = AnchorFillsX(mAnchorMode);
        const bool oldFillsY = AnchorFillsY(mAnchorMode);
        const bool newFillsX = AnchorFillsX(anchorMode);
        const bool newFillsY = AnchorFillsY(anchorMode);

        // ------ X axis ------
        // Standard pixel/ratio conversion only applies when neither side is Fill,
        // and the stretch-encoding actually changes.
        if (!oldFillsX && !newFillsX)
        {
            if (oldStretchX && !newStretchX)
            {
                mOffset.x = RatioToPixelsX(mOffset.x);
                mSize.x = RatioToPixelsX(mSize.x);
            }
            else if (!oldStretchX && newStretchX)
            {
                mOffset.x = PixelsToRatioX(mOffset.x);
                mSize.x = PixelsToRatioX(mSize.x);
            }
        }

        // Entering Fill on X: zero the ignored values.
        if (newFillsX && !oldFillsX)
        {
            mOffset.x = 0.0f;
            mSize.x = 0.0f;
        }
        // Leaving Fill on X: restore a sensible mSize.x for the new mode
        // (the widget was visually filling parent width, so use that).
        else if (oldFillsX && !newFillsX)
        {
            mSize.x = newStretchX ? 1.0f : GetParentWidth();
        }

        // ------ Y axis ------ (symmetric)
        if (!oldFillsY && !newFillsY)
        {
            if (oldStretchY && !newStretchY)
            {
                mOffset.y = RatioToPixelsY(mOffset.y);
                mSize.y = RatioToPixelsY(mSize.y);
            }
            else if (!oldStretchY && newStretchY)
            {
                mOffset.y = PixelsToRatioY(mOffset.y);
                mSize.y = PixelsToRatioY(mSize.y);
            }
        }

        if (newFillsY && !oldFillsY)
        {
            mOffset.y = 0.0f;
            mSize.y = 0.0f;
        }
        else if (oldFillsY && !newFillsY)
        {
            mSize.y = newStretchY ? 1.0f : GetParentHeight();
        }

        mAnchorMode = anchorMode;
        MarkDirty();
    }
}

bool Widget::AnchorStretchesX(AnchorMode mode) const
{
    return
        mode == AnchorMode::TopStretch ||
        mode == AnchorMode::MidHorizontalStretch ||
        mode == AnchorMode::BottomStretch ||
        mode == AnchorMode::FullStretch;
}

bool Widget::AnchorStretchesY(AnchorMode mode) const
{
    return
        mode == AnchorMode::LeftStretch ||
        mode == AnchorMode::MidVerticalStretch ||
        mode == AnchorMode::RightStretch ||
        mode == AnchorMode::FullStretch;
}

bool Widget::AnchorFillsX(AnchorMode mode) const
{
    return
        mode == AnchorMode::Fill ||
        mode == AnchorMode::FillHorizontal;
}

bool Widget::AnchorFillsY(AnchorMode mode) const
{
    return
        mode == AnchorMode::Fill ||
        mode == AnchorMode::FillVertical;
}

void Widget::SetParentRectOverride(const Rect& rect)
{
    mParentRectOverride = rect;
    mHasParentRectOverride = true;
    MarkDirty();
}

void Widget::ClearParentRectOverride()
{
    mHasParentRectOverride = false;
    MarkDirty();
}

glm::vec2 Widget::GetAnchorRatio() const
{
    glm::vec2 ratio = { 0.0f, 0.0f };

    switch (mAnchorMode)
    {
    case AnchorMode::TopLeft: ratio = { 0.0f, 0.0f }; break;
    case AnchorMode::TopMid: ratio = { 0.5f, 0.0f }; break;
    case AnchorMode::TopRight: ratio = { 1.0f, 0.0f }; break;
    case AnchorMode::MidLeft: ratio = { 0.0f, 0.5f }; break;
    case AnchorMode::Mid: ratio = { 0.5f, 0.5f }; break;
    case AnchorMode::MidRight: ratio = { 1.0f, 0.5f }; break;
    case AnchorMode::BottomLeft: ratio = { 0.0f, 1.0f }; break;
    case AnchorMode::BottomMid: ratio = { 0.5f, 1.0f }; break;
    case AnchorMode::BottomRight: ratio = { 1.0f, 1.0f }; break;

    case AnchorMode::TopStretch: ratio = { 0.5f, 0.0f }; break;
    case AnchorMode::MidHorizontalStretch: ratio = { 0.5f, 0.5f }; break;
    case AnchorMode::BottomStretch: ratio = { 0.5f, 1.0f }; break;

    case AnchorMode::LeftStretch: ratio = { 0.0f, 0.5f }; break;
    case AnchorMode::MidVerticalStretch: ratio = { 0.5f, 0.5f }; break;
    case AnchorMode::RightStretch: ratio = { 1.0f, 0.5f }; break;

    case AnchorMode::FullStretch: ratio = { 0.5f, 0.5f }; break;

    case AnchorMode::Fill: ratio = { 0.0f, 0.0f }; break;
    case AnchorMode::FillHorizontal: ratio = { 0.0f, 0.0f }; break;
    case AnchorMode::FillVertical: ratio = { 0.0f, 0.0f }; break;

    default: break;
    }

    return ratio;
}


float Widget::GetX() const
{
    if (FillsX())
    {
        return 0.0f;
    }
    else if (StretchX())
    {
        return (mActiveMargins & MF_Left) ?
            mOffset.x :
            GetParentWidth() * mSize.x;
    }
    else
    {
        return mOffset.x;
    }
}

float Widget::GetY() const
{
    if (FillsY())
    {
        return 0.0f;
    }
    else if (StretchY())
    {
        return (mActiveMargins & MF_Top) ?
            mOffset.y :
            GetParentHeight() * mSize.y;
    }
    else
    {
        return mOffset.y;
    }
}

float Widget::GetWidth() const
{
    if (FillsX())
    {
        // Inside an ArrayWidget a Fill child only owns its flex slot (stamped in screen
        // pixels by ArrayWidget::LayoutChildren), not the whole parent: report that, or
        // stretched descendants (a ScrollContainer page) size themselves to the full
        // array and run under the siblings after it.
        const Widget* parent = GetParentWidget();
        if (mHasParentRectOverride && parent != nullptr && parent->GetAbsoluteScale().x > 0.0f)
        {
            return mParentRectOverride.mWidth / parent->GetAbsoluteScale().x;
        }
        return GetParentWidth();
    }
    else if (StretchX())
    {
        return (mActiveMargins & MF_Right) ?
            GetParentWidth() - GetX() - mSize.x :
            GetParentWidth() * mSize.x;
    }
    else
    {
        return mSize.x;
    }
}

float Widget::GetHeight() const
{
    if (FillsY())
    {
        // See GetWidth: the ArrayWidget slot, not the whole parent.
        const Widget* parent = GetParentWidget();
        if (mHasParentRectOverride && parent != nullptr && parent->GetAbsoluteScale().y > 0.0f)
        {
            return mParentRectOverride.mHeight / parent->GetAbsoluteScale().y;
        }
        return GetParentHeight();
    }
    else if (StretchY())
    {
        return (mActiveMargins & MF_Bottom) ?
            GetParentHeight() - GetY() - mSize.y :
            GetParentHeight() * mSize.y;
    }
    else
    {
        return mSize.y;
    }
}

glm::vec2 Widget::GetPosition() const
{
    return { GetX(), GetY() };
}

glm::vec2 Widget::GetDimensions() const
{
    return { GetWidth(), GetHeight() };
}

#if EDITOR
// Returns true and fills outVp with a letterboxed sub-region of the raw editor
// viewport (viewport-local coords), sized to preserve GamePreview's current
// target aspect ratio. Also returns the letterbox scale factor so callers can
// multiply it into mAbsoluteScale for proportional pixel content scaling.
//
// Uses GamePreview::GetSelectedPreset{Width,Height}() rather than the live
// mCurrentWidth/Height so the letterbox stays active even when the GamePreview
// panel is closed. Cached per frame to avoid rebuilding the preset list once
// per widget.
bool Widget::ComputeGamePreviewLetterbox(glm::uvec4& outVp, glm::vec2& outExtraScale)
{
    EditorState* es = GetEditorState();
    if (es == nullptr)
        return false;
    if (Renderer::Get()->GetScreenIndex() != 0)
        return false;
    if (IsPlayingInEditor() && es->mPlayInGameWindow)
        return false;

    GamePreview* gp = GetGamePreview();
    if (gp == nullptr)
        return false;

    static uint32_t sCachedTgtW = 0;
    static uint32_t sCachedTgtH = 0;
    static uint32_t sCachedFrame = UINT32_MAX;
    const uint32_t curFrame = GetEngineState() ? GetEngineState()->mFrameNumber : 0;
    if (curFrame != sCachedFrame)
    {
        sCachedTgtW = gp->GetSelectedPresetWidth();
        sCachedTgtH = gp->GetSelectedPresetHeight();
        sCachedFrame = curFrame;
    }
    if (sCachedTgtW == 0 || sCachedTgtH == 0)
        return false;

    glm::uvec4 raw = Renderer::Get()->GetViewport();
    const float rawW = (float)raw.z;
    const float rawH = (float)raw.w;
    if (rawW <= 0.0f || rawH <= 0.0f)
        return false;

    const float tgtW = (float)sCachedTgtW;
    const float tgtH = (float)sCachedTgtH;
    const float scale = glm::min(rawW / tgtW, rawH / tgtH);
    const float boxW = tgtW * scale;
    const float boxH = tgtH * scale;
    const float offX = (rawW - boxW) * 0.5f;
    const float offY = (rawH - boxH) * 0.5f;

    outVp.x = (uint32_t)offX;
    outVp.y = (uint32_t)offY;
    outVp.z = (uint32_t)boxW;
    outVp.w = (uint32_t)boxH;
    outExtraScale = { scale, scale };
    return true;
}
#endif

void Widget::UpdateRect()
{
    Rect parentRect;

    Widget* parent = GetParentWidget();
    glm::uvec4 vp = Renderer::Get()->GetViewport();

#if EDITOR
    // Only apply the Viewport2D wrapper parent in the main editor viewport (screen 0).
    // When rendering to a secondary screen (e.g. Game Preview), root widgets should
    // use the second screen's viewport as their parent rect, not the Scene2D wrapper
    // which is sized for the editor viewport.
    if (GetEditorState()->GetEditorMode() == EditorMode::Scene2D &&
        Renderer::Get()->GetScreenIndex() == 0 &&
        !(IsPlayingInEditor() && GetEditorState()->mPlayInGameWindow))
    {
        Widget* wrapper = GetEditorState()->GetViewport2D()->GetWrapperWidget();
        if (parent == nullptr &&
            this != wrapper &&
            GetWorld() != nullptr)
        {
            parent = wrapper;
        }
    }
#endif

    if (parent != nullptr)
    {
        parentRect = parent->GetRect();
    }
    else
    {
        // parentRect is in viewport-LOCAL coords: (0, 0, vp.z, vp.w) by default,
        // or the letterbox sub-region within the viewport when GamePreview is active.
        glm::uvec4 usedVp = { 0, 0, vp.z, vp.w };
#if EDITOR
        glm::vec2 unused;
        ComputeGamePreviewLetterbox(usedVp, unused);
#endif
        parentRect.mX = (float)usedVp.x;
        parentRect.mY = (float)usedVp.y;
        parentRect.mWidth = (float)usedVp.z;
        parentRect.mHeight = (float)usedVp.w;
    }

    // Container-driven slot override — used as the effective parent rect.
    // Persists until the container clears it or the widget's parent changes
    // (see Widget::SetParent). Containers stamp it every time they lay out.
    if (mHasParentRectOverride)
    {
        parentRect = mParentRectOverride;
    }

    glm::vec2 anchorRatio = GetAnchorRatio();
    const bool fillX = FillsX();
    const bool fillY = FillsY();
    const bool stretchX = StretchX();
    const bool stretchY = StretchY();

    glm::vec2 anchorPos;
    anchorPos.x = parentRect.mX + anchorRatio.x * parentRect.mWidth;
    anchorPos.y = parentRect.mY + anchorRatio.y * parentRect.mHeight;

    mAbsoluteScale = mScale;
    if (parent != nullptr)
    {
        mAbsoluteScale *= parent->mAbsoluteScale;
    }
    else
    {
        mAbsoluteScale *= Renderer::Get()->GetGlobalUiScale();
#if EDITOR
        // Scale fixed-pixel content (SetSize, text glyphs, sprite Quads) from
        // GamePreview target-space to letterbox-space so a UI designed at
        // 1920x1080 keeps its proportions in a smaller editor viewport. The
        // multiply propagates to children via parent->mAbsoluteScale.
        glm::uvec4 tmpVp;
        glm::vec2 extraScale;
        if (ComputeGamePreviewLetterbox(tmpVp, extraScale))
        {
            mAbsoluteScale *= extraScale;
        }
#endif
    }

    if (fillX)
    {
        mRect.mX = parentRect.mX;
        mRect.mWidth = parentRect.mWidth;
    }
    else if (stretchX)
    {
        // Margin arm: mOffset.x / mSize.x are authored pixel margins. parentRect
        // is in rendered (scaled) space, so multiply the margin by mAbsoluteScale
        // to land in the same space. Without this, margins render at authored
        // pixel width regardless of viewport scale — LineEdit's title/input
        // margins would look "locked" or "loose" depending on the letterbox.
        mRect.mX = (mActiveMargins & MF_Left) ?
            (parentRect.mX + mOffset.x * mAbsoluteScale.x) :
            (parentRect.mX + parentRect.mWidth * mOffset.x);
        mRect.mWidth = (mActiveMargins & MF_Right) ?
            (parentRect.mX + parentRect.mWidth - mRect.mX - mSize.x * mAbsoluteScale.x) :
            (parentRect.mWidth * mSize.x);
    }
    else
    {
        mRect.mX = anchorPos.x + mOffset.x * mAbsoluteScale.x;
        mRect.mWidth = mSize.x * mAbsoluteScale.x;
    }

    if (fillY)
    {
        mRect.mY = parentRect.mY;
        mRect.mHeight = parentRect.mHeight;
    }
    else if (stretchY)
    {
        // See the X-axis comment above — same authored→scaled conversion for
        // MF_Top / MF_Bottom margins.
        mRect.mY = (mActiveMargins & MF_Top) ?
            (parentRect.mY + mOffset.y * mAbsoluteScale.y) :
            (parentRect.mY + parentRect.mHeight * mOffset.y);
        mRect.mHeight = (mActiveMargins & MF_Bottom) ?
            (parentRect.mY + parentRect.mHeight - mRect.mY - mSize.y * mAbsoluteScale.y) :
            (parentRect.mHeight * mSize.y);
    }
    else
    {
        mRect.mY = anchorPos.y + mOffset.y * mAbsoluteScale.y;
        mRect.mHeight = mSize.y * mAbsoluteScale.y;
    }

    if (mUseGameResolution)
    {
        float gameW = 0.0f;
        float gameH = 0.0f;
#if EDITOR
        GamePreview* gp = GetGamePreview();
        if (gp != nullptr && gp->GetCurrentWidth() > 0)
        {
            gameW = (float)gp->GetCurrentWidth();
            gameH = (float)gp->GetCurrentHeight();
        }
        else
#endif
        {
            gameW = (float)GetEngineState()->mWindowWidth;
            gameH = (float)GetEngineState()->mWindowHeight;
        }

        mRect.mWidth = gameW;
        mRect.mHeight = gameH;
    }

    // Apply pivot-based position shift so that the user-specified offset refers
    // to the pivot point on the widget rect, not the top-left corner. This matches
    // Unity RectTransform / Unreal UMG semantics. With default mPivot = (0, 0),
    // this is a no-op (backward compatible).
    mRect.mX -= mPivot.x * mRect.mWidth;
    mRect.mY -= mPivot.y * mRect.mHeight;

    glm::vec2 pivotPoint =
    {
        mRect.mX + mRect.mWidth * mPivot.x,
        mRect.mY + mRect.mHeight * mPivot.y
    };

    mTransform = glm::mat4(1.0f);
    mTransform = glm::translate(mTransform, { pivotPoint.x, pivotPoint.y });
    mTransform = glm::rotate(mTransform, mRotation * DEGREES_TO_RADIANS);
    mTransform = glm::translate(mTransform, { -pivotPoint.x, -pivotPoint.y });

    if (parent)
    {
        mTransform = parent->GetTransform() * mTransform;
    }

    // Udpate scissor
    if (mUseScissor)
    {
        mScissorRect = mRect;

        // In the case of the Editor, the viewport may be offset.
        mScissorRect.mX += float(vp.x);
        mScissorRect.mY += float(vp.y);

        // A root widget has no parent scissor to be clamped against below, so a
        // Canvas larger than the screen (400 wide on the 320-wide 3DS bottom
        // screen) handed the backend a scissor that ran off the framebuffer.
        if (parent == nullptr)
        {
            mScissorRect.Clamp(Rect((float)vp.x, (float)vp.y, (float)vp.z, (float)vp.w));
        }
    }
    else
    {
        // Default scissor is the raw viewport in framebuffer coords.
        glm::uvec4 scissorVp = vp;
#if EDITOR
        // For root widgets in the main Scene (3D) viewport, clip to the letterbox
        // sub-region so widgets that overshoot the target-space are clipped exactly
        // where GamePreview clips them (visual parity with the game).
        //
        // In Scene2D mode, the widget editor, we deliberately DO NOT clip — the user
        // wants to see and edit widgets that extend past the game area. A visible
        // border overlay (DrawGameViewBorder) shows where the game area is instead.
        if (parent == nullptr &&
            GetEditorState()->GetEditorMode() != EditorMode::Scene2D)
        {
            glm::uvec4 lbVp = { 0, 0, vp.z, vp.w };
            glm::vec2 unusedScale;
            if (ComputeGamePreviewLetterbox(lbVp, unusedScale))
            {
                scissorVp.x = vp.x + lbVp.x;
                scissorVp.y = vp.y + lbVp.y;
                scissorVp.z = lbVp.z;
                scissorVp.w = lbVp.w;
            }
        }
#endif
        mScissorRect = Rect((float)scissorVp.x, (float)scissorVp.y,
                            (float)scissorVp.z, (float)scissorVp.w);
    }

    if (parent)
    {
        Rect parentScissorRect = parent->GetScissorRect();
        mScissorRect.Clamp(parentScissorRect);
    }
}

void Widget::UpdateColor()
{
    // The inherited alpha is kept out of mColor: "Color" is saved and copied as a property,
    // and with the parents' alpha folded in, loading it through SetColor turned it into this
    // widget's own Opacity -- each level of a loaded menu got dimmer (0.88, 0.77, 0.68, ...).
    Widget* parent = GetParentWidget();
    float parentAlpha = parent ? parent->mEffectiveAlpha : 1.0f;
    float thisOpacity = GetOpacityFloat();
    mColor.a = thisOpacity;
    mEffectiveAlpha = parentAlpha * thisOpacity;
}



void Widget::SetFullScreen() {

    SetAnchorMode(AnchorMode::FullStretch);
    SetSize(1.0f, 1.0f);
    SetOffset(0, 0);


}
void Widget::Centered() {

    CenterPivot();
    SetOffset(0, 0);

}
void Widget::CenterPivot() {

    SetAnchorMode(AnchorMode::Mid);
	SetPivot({ 0.5f, 0.5f });
}


void Widget::FitInsideParent()
{
    if (IsDirty())
    {
        UpdateRect();
    }

    Rect parentRect;

    Widget* parent = GetParentWidget();
    if (parent != nullptr)
    {
        parentRect.mX = 0.0f;
        parentRect.mY = 0.0f;
        parentRect.mWidth = parent->GetWidth();
        parentRect.mHeight = parent->GetHeight();
    }
    else
    {
        // Fit to screen (or GamePreview letterbox sub-region when active).
        glm::uvec4 vp = Renderer::Get()->GetViewport();
        glm::uvec4 usedVp = { 0, 0, vp.z, vp.w };
#if EDITOR
        glm::vec2 unused;
        ComputeGamePreviewLetterbox(usedVp, unused);
#endif
        parentRect.mX = (float)usedVp.x;
        parentRect.mY = (float)usedVp.y;
        parentRect.mWidth = (float)usedVp.z;
        parentRect.mHeight = (float)usedVp.w;
    }

    if (mRect.mX < parentRect.mX)
        SetX(parentRect.mX);
    if (mRect.mY < parentRect.mY)
        SetY(parentRect.mY);
    if (mRect.Right() > parentRect.Right())
        SetX(parentRect.Right() - mRect.mWidth);
    if (mRect.Bottom() > parentRect.Bottom())
        SetY(parentRect.Bottom() - mRect.mHeight);
}

float Widget::GetParentWidth() const
{
    if (GetParentWidget())
        return GetParentWidget()->GetWidth();
#if EDITOR
    // When the letterbox is active in editor, return the *authored* target
    // width (e.g. 1920), not the scaled letterbox pixel width (e.g. 953).
    // Callers use this for ratio/pixel conversions and layout margins that
    // must live in authored coordinates — mAbsoluteScale bakes the scale in
    // at render time. Returning scaled pixels here caused container widgets
    // like LineEdit to see different "parent widths" between GamePreview
    // (scale=1) and Scene2D (scale=letterbox_scale) and lay out inconsistently.
    GamePreview* gp = GetGamePreview();
    if (gp != nullptr)
    {
        glm::uvec4 lbVp;
        glm::vec2 unused;
        if (ComputeGamePreviewLetterbox(lbVp, unused))
            return (float)gp->GetSelectedPresetWidth();
    }
#endif
    return Renderer::Get()->GetScreenResolution().x;
}

float Widget::GetParentHeight() const
{
    if (GetParentWidget())
        return GetParentWidget()->GetHeight();
#if EDITOR
    GamePreview* gp = GetGamePreview();
    if (gp != nullptr)
    {
        glm::uvec4 lbVp;
        glm::vec2 unused;
        if (ComputeGamePreviewLetterbox(lbVp, unused))
            return (float)gp->GetSelectedPresetHeight();
    }
#endif
    return Renderer::Get()->GetScreenResolution().y;
}

void Widget::SetColor(glm::vec4 color)
{
    mColor = color;
    SetOpacityFloat(color.a);
    MarkDirty();
}

glm::vec4 Widget::GetColor() const
{
    return glm::vec4(glm::vec3(mColor), mEffectiveAlpha);
}

void Widget::SetOpacity(uint8_t opacity)
{
    mOpacity = opacity;
    mColor.a = opacity / 255.0f;
    MarkDirty();
}

uint8_t Widget::GetOpacity() const
{
    return mOpacity;
}

void Widget::SetOpacityFloat(float opacity)
{
    uint8_t byteOpacity = uint8_t(glm::clamp(opacity * 255.0f, 0.0f, 255.0f) + 0.5f);
    SetOpacity(byteOpacity);
}

float Widget::GetOpacityFloat() const
{
    float floatOpacity = mOpacity / 255.0f;
    return floatOpacity;
}

bool Widget::ShouldHandleInput()
{
    return true;
}

void Widget::MarkDirty()
{
    for (uint32_t i = 0; i < MAX_FRAMES; ++i)
    {
        mDirty[i] = true;
    }

    // Don't recurse into children during/after destruction. SetParent(nullptr)
    // (called from Node::RemoveChild during teardown) lands here while the
    // owning Lua-GC sweep may have already finalised sibling/child wrappers,
    // leaving stale NodePtrs in our mChildren that point at freed Node memory.
    // Node::Deleter has the symmetric guard (`if (node->IsDestroyed()) return;`
    // at Node.cpp:150) for the same reason. Without this, exiting PIE while an
    // addon widget is held alive by the inspector reliably crashes inside
    // mChildren[i]->IsWidget() in the recursive MarkDirty below.
    if (IsDestroyed())
        return;

    // Depth guard against a cyclic widget tree. If a Widget's mChildren
    // contains itself or one of its ancestors (seen after bad scene loads
    // or a corrupted parent/child edit), this recursion never terminates
    // and blows the stack -- Renderer::DirtyAllWidgets calls MarkDirty on
    // the world root every frame, so a single cycle turns into a per-frame
    // crash. Cap recursion depth per outer entry via a thread-local counter
    // and bail with a log the first few times so the offending scene shows
    // up in the log without spamming forever.
    static POLYPHASE_THREAD_LOCAL uint32_t sMarkDirtyDepth = 0;
    static POLYPHASE_THREAD_LOCAL uint32_t sCycleWarnCount = 0;
    constexpr uint32_t kMarkDirtyDepthLimit = 512;

    if (sMarkDirtyDepth >= kMarkDirtyDepthLimit)
    {
        if (sCycleWarnCount < 4)
        {
            LogError("Widget::MarkDirty: recursion depth exceeded %u on '%s' "
                     "(cyclic mChildren?) -- bailing.",
                     kMarkDirtyDepthLimit,
                     GetName().c_str());
            sCycleWarnCount++;
        }
        return;
    }

    ++sMarkDirtyDepth;
    for (uint32_t i = 0; i < mChildren.size(); ++i)
    {
        Node* child = mChildren[i].Get();
        if (child != nullptr &&
            child != this &&
            !child->IsDestroyed() &&
            child->IsWidget())
        {
            static_cast<Widget*>(child)->MarkDirty();
        }
    }
    --sMarkDirtyDepth;
}

void Widget::MarkClean()
{
    mDirty[Renderer::Get()->GetFrameIndex()] = false;
}

bool Widget::IsDirty() const
{
    uint32_t frameIndex = Renderer::Get()->GetFrameIndex();
    return mDirty[frameIndex];
}

float Widget::InterfaceToNormalized(float interfaceCoord, float interfaceSize)
{
    return (interfaceCoord / interfaceSize) * 2.0f - 1.0f;
}

bool Widget::IsMouseInside(Rect rect)
{
    int32_t mouseX;
    int32_t mouseY;
    GetMousePosition(mouseX, mouseY);
    const bool containsMouse = rect.ContainsPoint((float)mouseX, (float)mouseY);

    return containsMouse;
}

bool Widget::ContainsMouse(bool testScissor) const
{
    Rect testRect = mRect;
    if (testScissor)
    {
        testRect.Clamp(mScissorRect);
    }

    return IsMouseInside(testRect);
}

bool Widget::ContainsPoint(int32_t x, int32_t y)
{
    Rect testRect = mRect;
    testRect.Clamp(mScissorRect);
    return testRect.ContainsPoint((float)x, (float)y);
}

void Widget::MoveToMousePosition()
{
    // Position at mouse location
    int32_t mouseX = 0;
    int32_t mouseY = 0;
    GetMousePosition(mouseX, mouseY);
    SetPosition((float) mouseX, (float) mouseY);
}

const glm::mat3& Widget::GetTransform()
{
    return mTransform;
}

void Widget::SetRotation(float degrees)
{
    mRotation = degrees;
    MarkDirty();
}

float Widget::GetRotation() const
{
    return mRotation;
}


void Widget::SetPivot(glm::vec2 pivot)
{
    mPivot = pivot;
    MarkDirty();
}

glm::vec2 Widget::GetPivot() const
{
    return mPivot;
}

void Widget::SetScale(glm::vec2 scale)
{
    mScale = scale;
    MarkDirty();
}

glm::vec2 Widget::GetScale() const
{
    return mScale;
}

bool Widget::IsScissorEnabled() const
{
    return mUseScissor;
}

void Widget::EnableScissor(bool enable)
{
    mUseScissor = enable;
}

Rect Widget::GetScissorRect() const
{
    return mScissorRect;
}

void Widget::SetUseGameResolution(bool use)
{
    mUseGameResolution = use;
    MarkDirty();
}

bool Widget::GetUseGameResolution() const
{
    return mUseGameResolution;
}

void Widget::SetParent(Node* parent)
{
    Node::SetParent(parent);
    // Any per-child slot from a previous container no longer applies.
    mHasParentRectOverride = false;
    MarkDirty();
}

float Widget::PixelsToRatioX(float x) const
{
    float parentWidth = GetParentWidth();
    return (parentWidth > 0.0) ? (x / parentWidth) : 0.0f;
}

float Widget::PixelsToRatioY(float y) const
{
    float parentHeight = GetParentHeight();
    return (parentHeight > 0.0) ? (y / parentHeight) : 0.0f;
}

float Widget::RatioToPixelsX(float x) const
{
    return (GetParentWidth() * x);
}

float Widget::RatioToPixelsY(float y) const
{
    return (GetParentHeight() * y);
}

void Widget::SetTooltipName(const std::string& name)
{
    mTooltipName = name;
}

const std::string& Widget::GetTooltipName() const
{
    return mTooltipName;
}

void Widget::SetTooltipDescription(const std::string& description)
{
    mTooltipDescription = description;
}

const std::string& Widget::GetTooltipDescription() const
{
    return mTooltipDescription;
}

bool Widget::HasTooltip() const
{
    return !mTooltipName.empty() || !mTooltipDescription.empty();
}
