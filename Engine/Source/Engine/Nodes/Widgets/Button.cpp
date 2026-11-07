
#include "Nodes/Widgets/Button.h"
#include "Nodes/Widgets/Quad.h"
#include "Nodes/Widgets/Text.h"
#include "InputDevices.h"
#include "Engine.h"
#include "Renderer.h"
#include "Script.h"
#include "ScriptUtils.h"
#include "LuaBindings/Node_Lua.h"

#include <algorithm>
#include <cfloat>

FORCE_LINK_DEF(Button);
DEFINE_NODE(Button, Widget);

// Button that can be "selected" programmatically
// Will not become unhovered when mouse is off of it.
WeakPtr<Button> Button::sSelectedButton;
bool Button::sSelButtonChangedThisFrame = false;
bool Button::sFocusUpdatedThisFrame = false;
bool Button::sMouseMovedThisFrame = false;
float Button::sConfirmAllowedAt = 0.0f;
std::vector<Button*> Button::sButtons;

// A press that opened a screen, or one still landing as it opens, isn't meant for that screen.
static constexpr float kConfirmGraceSeconds = 0.25f;

static float FocusClock()
{
    return GetEngineState()->mRealElapsedTime;
}

static bool AnyGamepadJustDown(GamepadButtonCode button)
{
    for (int32_t i = 0; i < INPUT_MAX_GAMEPADS; ++i)
    {
        if (IsGamepadButtonJustDown(button, i))
        {
            return true;
        }
    }
    return false;
}

bool Button::sHandleMouseInput = true;
bool Button::sHandleGamepadInput = true;
bool Button::sHandleKeyboardInput = true;

Button* Button::GetSelectedButton()
{
    return sSelectedButton.Get();
}

void Button::SetSelectedButton(Button* button)
{
    if (sSelectedButton != button)
    {
        Button* oldSel = sSelectedButton.Get();
        sSelectedButton = ResolveWeakPtr<Button>(button);

        if (oldSel != nullptr)
        {
            oldSel->SetState(ButtonState::Normal);
            oldSel->MarkDirty();
        }

        if (sSelectedButton)
        {
            sSelectedButton->SetState(ButtonState::Hovered);
            sSelectedButton->MarkDirty();
        }

        sSelButtonChangedThisFrame = true;
    }
}

void Button::StaticUpdate()
{
    sSelButtonChangedThisFrame = false;
    sFocusUpdatedThisFrame = false;

    // A mouse left resting over a button mustn't fight the gamepad for the selection.
    static int32_t sLastMouseX = -1;
    static int32_t sLastMouseY = -1;
    int32_t mouseX = 0;
    int32_t mouseY = 0;
    INP_GetMousePosition(mouseX, mouseY);
    sMouseMovedThisFrame = sLastMouseX != -1 && (mouseX != sLastMouseX || mouseY != sLastMouseY);
    sLastMouseX = mouseX;
    sLastMouseY = mouseY;
}

bool Button::CanTakeFocus()
{
    return !IsDestroyed() && mState != ButtonState::Locked && IsVisible(true);
}

// Runs once a frame, from the first button to tick, so it only ever sees a game world.
void Button::UpdateFocus()
{
    if (sFocusUpdatedThisFrame)
    {
        return;
    }
    sFocusUpdatedThisFrame = true;

    Button* selected = sSelectedButton.Get();
    if (selected != nullptr && (selected->GetWorld() != GetWorld() || !selected->CanTakeFocus()))
    {
        SetSelectedButton(nullptr);
        selected = nullptr;
    }

    std::vector<Button*> candidates;
    for (Button* button : sButtons)
    {
        if (button->GetWorld() == GetWorld() && button->CanTakeFocus())
        {
            candidates.push_back(button);
        }
    }

    const bool padInput = sHandleGamepadInput;
    const bool keyInput = sHandleKeyboardInput;

    if (selected == nullptr)
    {
        Button* pick = nullptr;
        for (Button* button : candidates)
        {
            if (button->mDefaultFocus)
            {
                pick = button;
                break;
            }
        }

        // No default: the first push of a direction lands on the top left button.
        const bool navPressed =
            (padInput && (AnyGamepadJustDown(GAMEPAD_UP) || AnyGamepadJustDown(GAMEPAD_DOWN) || AnyGamepadJustDown(GAMEPAD_LEFT) || AnyGamepadJustDown(GAMEPAD_RIGHT) ||
                          AnyGamepadJustDown(GAMEPAD_L_UP) || AnyGamepadJustDown(GAMEPAD_L_DOWN) || AnyGamepadJustDown(GAMEPAD_L_LEFT) || AnyGamepadJustDown(GAMEPAD_L_RIGHT))) ||
            (keyInput && (IsKeyJustDown(POLYPHASE_KEY_UP) || IsKeyJustDown(POLYPHASE_KEY_DOWN) || IsKeyJustDown(POLYPHASE_KEY_LEFT) || IsKeyJustDown(POLYPHASE_KEY_RIGHT)));
        if (pick == nullptr && navPressed)
        {
            float best = FLT_MAX;
            for (Button* button : candidates)
            {
                if (button->IsDirty())
                {
                    button->UpdateRect();
                }
                const Rect rect = button->GetRect();
                const float score = rect.mY * 4.0f + rect.mX;
                if (score < best)
                {
                    best = score;
                    pick = button;
                }
            }
        }

        if (pick != nullptr)
        {
            SetSelectedButton(pick);
            sConfirmAllowedAt = glm::max(sConfirmAllowedAt, FocusClock() + kConfirmGraceSeconds);
        }
    }

    const bool cancelPressed = (padInput && AnyGamepadJustDown(GAMEPAD_B)) ||
                               (keyInput && IsKeyJustDown(POLYPHASE_KEY_ESCAPE));
    if (cancelPressed && FocusClock() >= sConfirmAllowedAt)
    {
        for (Button* button : candidates)
        {
            if (button->mCancelButton)
            {
                sConfirmAllowedAt = FocusClock() + kConfirmGraceSeconds;
                button->Activate();
                break;
            }
        }
    }
}

// The nearest focusable button that way, favouring one straight ahead. Screen y runs down.
Button* Button::FindNeighbor(glm::vec2 direction)
{
    auto center = [](Button* button)
    {
        if (button->IsDirty())
        {
            button->UpdateRect();
        }
        const Rect rect = button->GetRect();
        return glm::vec2(rect.mX + rect.mWidth * 0.5f, rect.mY + rect.mHeight * 0.5f);
    };

    const glm::vec2 from = center(this);
    Button* best = nullptr;
    float bestScore = FLT_MAX;
    for (Button* button : sButtons)
    {
        if (button == this || button->GetWorld() != GetWorld() || !button->CanTakeFocus())
        {
            continue;
        }
        const glm::vec2 delta = center(button) - from;
        const float along = glm::dot(delta, direction);
        const float across = fabsf(delta.x * direction.y - delta.y * direction.x);
        if (along < 1.0f)
        {
            continue;
        }
        const float score = along + across * 2.0f;
        if (score < bestScore)
        {
            bestScore = score;
            best = button;
        }
    }
    return best;
}

void Button::Navigate(WeakPtr<Button>& link, glm::vec2 direction)
{
    Button* target = link.IsValid() && link->CanTakeFocus() ? link.Get() : FindNeighbor(direction);
    if (target != nullptr)
    {
        SetSelectedButton(target);
    }
}

bool Button::HandlePropChange(Datum* datum, uint32_t index, const void* newValue)
{
    Property* prop = static_cast<Property*>(datum);

    OCT_ASSERT(prop != nullptr);
    Button* button = static_cast<Button*>(prop->mOwner);
    bool success = false;

    // GatherProperties registers Button's own "UV Scale"/"UV Offset" *and* re-exposes
    // the inner Quad's identically-named props via mQuad->GatherQuadProperties().
    // CopyPropertyValues finds the first dst by name+type and breaks, so on scene
    // load the saved value lands on Button.mUvScale but never reaches mQuad->mUvScale.
    // UpdateAppearance pushes the value down later, but only on a dirty PreRender --
    // forward explicitly here so the inner Quad is correct as soon as the property
    // is set (load, undo, scripted, inspector).
    if (button->mQuad != nullptr)
    {
        if (prop->mName == "UV Scale")       button->mQuad->SetUvScale(button->mUvScale);
        else if (prop->mName == "UV Offset") button->mQuad->SetUvOffset(button->mUvOffset);
    }

    button->MarkDirty();

    return success;
}

void Button::Create()
{
    Super::Create();

    SetName("Button");
    mUseScissor = true;

    sButtons.push_back(this);

    mQuad = CreateChild<Quad>("Quad");
    mText = CreateChild<Text>("Text");

    mQuad->SetAnchorMode(AnchorMode::FullStretch);
    mText->SetAnchorMode(AnchorMode::FullStretch);
    mQuad->SetRatios(0.0f, 0.0f, 1.0f, 1.0f);
    mText->SetRatios(0.0f, 0.0f, 1.0f, 1.0f);
    mQuad->SetTransient(true);
    mText->SetTransient(true);

    mText->SetHorizontalJustification(Justification::Center);
    mText->SetVerticalJustification(Justification::Center);
    mQuad->SetColor(mNormalColor);

#if EDITOR
    mQuad->mHiddenInTree = true;
    mText->mHiddenInTree = true;
#endif

    // Default dimensions
    SetDimensions(100, 30);
}

void Button::Destroy()
{
    sButtons.erase(std::remove(sButtons.begin(), sButtons.end(), this), sButtons.end());
    Super::Destroy();
}

void Button::GatherProperties(std::vector<Property>& props)
{
    Super::GatherProperties(props);

    {
        SCOPED_CATEGORY("Button");

        props.push_back(Property(DatumType::Asset, "Normal Texture", this, &mNormalTexture, 1, HandlePropChange, int32_t(Texture::GetStaticType())));
        props.push_back(Property(DatumType::Color, "Normal Color", this, &mNormalColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Asset, "Hovered Texture", this, &mHoveredTexture, 1, HandlePropChange, int32_t(Texture::GetStaticType())));
        props.push_back(Property(DatumType::Color, "Hovered Color", this, &mHoveredColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Asset, "Pressed Texture", this, &mPressedTexture, 1, HandlePropChange, int32_t(Texture::GetStaticType())));
        props.push_back(Property(DatumType::Color, "Pressed Color", this, &mPressedColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Asset, "Locked Texture", this, &mLockedTexture, 1, HandlePropChange, int32_t(Texture::GetStaticType())));
        props.push_back(Property(DatumType::Color, "Locked Color", this, &mLockedColor, 1, HandlePropChange));

        props.push_back(Property(DatumType::Vector2D, "UV Scale", this, &mUvScale, 1, HandlePropChange));
        props.push_back(Property(DatumType::Vector2D, "UV Offset", this, &mUvOffset, 1, HandlePropChange));
#if EDITOR
        static bool sFakeBtnCrop = false;
        props.push_back(Property(DatumType::Bool, "Crop Texture", this, &sFakeBtnCrop, 1, HandlePropChange));
        static bool sFakeBtnMatchAspect = false;
        props.push_back(Property(DatumType::Bool, "Match Texture Aspect", this, &sFakeBtnMatchAspect, 1, HandlePropChange));
        static bool sFakeBtnMatchSize = false;
        props.push_back(Property(DatumType::Bool, "Match Texture Size", this, &sFakeBtnMatchSize, 1, HandlePropChange));
#endif

        props.push_back(Property(DatumType::Bool, "Text State Color", this, &mUseTextStateColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Bool, "Quad State Color", this, &mUseQuadStateColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Bool, "Auto Size Text", this, &mAutoSizeText, 1, HandlePropChange));
        props.push_back(Property(DatumType::Bool, "Right Click Press", this, &mRightClickPress, 1, HandlePropChange));

        props.push_back(Property(DatumType::Bool, "Default Focus", this, &mDefaultFocus, 1, HandlePropChange));
        props.push_back(Property(DatumType::Bool, "Cancel Button", this, &mCancelButton, 1, HandlePropChange));
        props.push_back(Property(DatumType::Float, "Selected Border Width", this, &mSelectedBorderWidth, 1, HandlePropChange));
        props.push_back(Property(DatumType::Color, "Selected Border Color", this, &mSelectedBorderColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Node, "Nav Up", this, &mNavUp));
        props.push_back(Property(DatumType::Node, "Nav Down", this, &mNavDown));
        props.push_back(Property(DatumType::Node, "Nav Left", this, &mNavLeft));
        props.push_back(Property(DatumType::Node, "Nav Right", this, &mNavRight));
    }

    {
        SCOPED_CATEGORY("Text");
        props.push_back(Property(DatumType::Byte, "Text-Anchor", this, &mText->mAnchorMode, 1, Widget::HandlePropChange, NULL_DATUM, int32_t(AnchorMode::Count), Widget::sAnchorModeStrings));
        props.push_back(Property(DatumType::Vector2D, "Text-Offset", this, &mText->mOffset, 1, Widget::HandlePropChange));
        props.push_back(Property(DatumType::Vector2D, "Text-Size", this, &mText->mSize, 1, Widget::HandlePropChange));
        props.push_back(Property(DatumType::Color, "Text-Color", this, &mText->mColor, 1, HandlePropChange));
        mText->GatherTextProperties(props);
    }

    {
        SCOPED_CATEGORY("Quad");
        props.push_back(Property(DatumType::Color, "Quad-Color", this, &mQuad->mColor, 1, HandlePropChange));
        props.push_back(Property(DatumType::Byte, "Quad-Opacity", this, &mOpacity, 1, Widget::HandlePropChange));
        mQuad->GatherQuadProperties(props);
    }
}

void Button::Tick(float deltaTime)
{
    Super::Tick(deltaTime);

    UpdateFocus();

    if (IsDestroyed() || !IsVisible(true))
    {
        return;
    }

    if (sHandleMouseInput &&
        mState != ButtonState::Locked &&
        ShouldHandleInput())
    {
        // Need accurate Rect to detect if cursor is inside mouse
        // Was seeing issue where mouse at 0,0 would always overlap buttons that
        // were just spawned in.
        if (IsDirty())
        {
            UpdateRect();
        }

        bool containsMouse = ContainsMouse();
        const bool mouseDown = IsPointerDown(0) || (mRightClickPress && IsMouseButtonDown(MOUSE_RIGHT));
        const bool mouseJustDown = IsPointerJustDown(0) || (mRightClickPress && IsMouseButtonJustDown(MOUSE_RIGHT));
        const bool mouseJustUp = IsPointerJustUp(0) || (mRightClickPress && IsMouseButtonJustUp(MOUSE_RIGHT));

#if PLATFORM_3DS || PLATFORM_ANDROID
        if (!mouseJustUp && !IsPointerDown(0))
        {
            containsMouse = false;
        }
#endif

        // Resting under a parked cursor isn't hovering: gamepad and keys may have moved on.
        if (containsMouse && (sMouseMovedThisFrame || mouseDown || mouseJustUp))
        {
            SetSelectedButton(this);

            if (mouseJustUp &&
                mState == ButtonState::Pressed)
            {
                Activate();

                // Handle situation where activating the button
                // changed the selected button.
                if (GetSelectedButton() == this)
                {
                    SetState(ButtonState::Hovered);
                }
            }
            else if (mouseJustDown)
            {
                SetState(ButtonState::Pressed);
            }
            else if (!mouseDown)
            {
                SetState(ButtonState::Hovered);
            }
        }
        else if (sSelectedButton == this && mouseDown)
        {
            sSelectedButton->SetState(ButtonState::Hovered);
        }
    }

    if (sSelectedButton == this &&
        !sSelButtonChangedThisFrame)
    {
        const bool padInput = sHandleGamepadInput;
        const bool keyInput = sHandleKeyboardInput;

        const bool confirm = (padInput && AnyGamepadJustDown(GAMEPAD_A)) ||
                             (keyInput && (IsKeyJustDown(POLYPHASE_KEY_SPACE) || IsKeyJustDown(POLYPHASE_KEY_ENTER)));
        if (confirm && FocusClock() >= sConfirmAllowedAt)
        {
            sConfirmAllowedAt = FocusClock() + kConfirmGraceSeconds;
            Activate();
            if (IsDestroyed() || sSelectedButton != this)
            {
                return;
            }
        }

        // Each push moves once: these are just-down, and the stick has hysteresis.
        if ((padInput && (AnyGamepadJustDown(GAMEPAD_L_UP) || AnyGamepadJustDown(GAMEPAD_UP))) || (keyInput && IsKeyJustDown(POLYPHASE_KEY_UP)))
        {
            Navigate(mNavUp, glm::vec2(0.0f, -1.0f));
        }
        else if ((padInput && (AnyGamepadJustDown(GAMEPAD_L_DOWN) || AnyGamepadJustDown(GAMEPAD_DOWN))) || (keyInput && IsKeyJustDown(POLYPHASE_KEY_DOWN)))
        {
            Navigate(mNavDown, glm::vec2(0.0f, 1.0f));
        }
        else if ((padInput && (AnyGamepadJustDown(GAMEPAD_L_LEFT) || AnyGamepadJustDown(GAMEPAD_LEFT))) || (keyInput && IsKeyJustDown(POLYPHASE_KEY_LEFT)))
        {
            Navigate(mNavLeft, glm::vec2(-1.0f, 0.0f));
        }
        else if ((padInput && (AnyGamepadJustDown(GAMEPAD_L_RIGHT) || AnyGamepadJustDown(GAMEPAD_RIGHT))) || (keyInput && IsKeyJustDown(POLYPHASE_KEY_RIGHT)))
        {
            Navigate(mNavRight, glm::vec2(1.0f, 0.0f));
        }
    }
}

void Button::PreRender()
{
    Super::PreRender();

    if (IsDirty())
    {
        UpdateAppearance();
    }
}

void Button::UpdateAppearance()
{
    glm::vec4 stateColor = mNormalColor;
    Texture* quadTexture = mNormalTexture.Get<Texture>();

    switch (mState)
    {
    case ButtonState::Normal:
        quadTexture = mNormalTexture.Get<Texture>();
        stateColor = mNormalColor;
        break;
    case ButtonState::Hovered:
        quadTexture = mHoveredTexture.Get<Texture>();
        stateColor = mHoveredColor;
        break;
    case ButtonState::Pressed:
        quadTexture = mPressedTexture.Get<Texture>();
        stateColor = mPressedColor;
        break;
    case ButtonState::Locked:
        quadTexture = mLockedTexture.Get<Texture>();
        stateColor = mLockedColor;
        break;
    default:
        break;
    }

    // If a given state's texture is null, fall back to normal texture.
    // If that is still null, then it will be rendered as pure white.
    if (quadTexture == nullptr)
    {
        quadTexture = mNormalTexture.Get<Texture>();
    }

    mQuad->SetTexture(quadTexture);
    mQuad->SetUvScale(mUvScale);
    mQuad->SetUvOffset(mUvOffset);

    if (mUseQuadStateColor)
    {
        mQuad->SetColor(stateColor);
    }

    if (mUseTextStateColor)
    {
        mText->SetColor(stateColor);
    }

    const bool showBorder = IsSelected() && mSelectedBorderWidth > 0.0f;
    if (showBorder && !mSelectedBorderOn)
    {
        mRestBorderWidth = mQuad->GetBorderWidth();
        mRestBorderColor = mQuad->GetBorderColor();
        mQuad->SetBorderWidth(mSelectedBorderWidth);
        mQuad->SetBorderColor(mSelectedBorderColor);
        // A border grows outward, so the button's own scissor would crop it.
        mRestScissor = mUseScissor;
        mUseScissor = false;
        mSelectedBorderOn = true;
    }
    else if (!showBorder && mSelectedBorderOn)
    {
        mQuad->SetBorderWidth(mRestBorderWidth);
        mQuad->SetBorderColor(mRestBorderColor);
        mUseScissor = mRestScissor;
        mSelectedBorderOn = false;
    }

    if (mAutoSizeText)
    {
        const float textScaleFactor = 0.75f;
        const float textSize = textScaleFactor * GetHeight() * (1 - 2 * mTextPaddingRatio.y);
        mText->SetTextSize(textSize);
    }

    //mText->SetPosition(GetWidth() * mTextPaddingRatio.x, GetHeight() * mTextPaddingRatio.y);
}

bool Button::IsSelected() const
{
    return (Button::GetSelectedButton() == this);
}

ButtonState Button::GetState()
{
    return mState;
}

void Button::SetState(ButtonState newState)
{
    if (mState != newState)
    {
        mState = newState;
        MarkDirty();

        if (!IsDestroyed())
        {
            EmitSignal("StateChanged", { this });
            CallFunction("OnStateChanged", { this });
        }
    }
}

void Button::SetNormalTexture(Texture* texture)
{
    if (mNormalTexture != texture)
    {
        mNormalTexture = texture;
        MarkDirty();
    }
}

void Button::SetHoveredTexture(Texture* texture)
{
    if (mHoveredTexture != texture)
    {
        mHoveredTexture = texture;
        MarkDirty();
    }
}

void Button::SetPressedTexture(Texture* texture)
{
    if (mPressedTexture != texture)
    {
        mPressedTexture = texture;
        MarkDirty();
    }
}

void Button::SetLockedTexture(Texture* texture)
{
    if (mLockedTexture != texture)
    {
        mLockedTexture = texture;
        MarkDirty();
    }
}

Texture* Button::GetNormalTexture()
{
    return mNormalTexture.Get<Texture>();
}

Texture* Button::GetHoveredTexture()
{
    return mHoveredTexture.Get<Texture>();
}

Texture* Button::GetPressedTexture()
{
    return mPressedTexture.Get<Texture>();
}

Texture* Button::GetLockedTexture()
{
    return mLockedTexture.Get<Texture>();
}

void Button::SetNormalColor(glm::vec4 color)
{
    if (mNormalColor != color)
    {
        mNormalColor = color;
        MarkDirty();
    }
}

void Button::SetHoveredColor(glm::vec4 color)
{
    if (mHoveredColor != color)
    {
        mHoveredColor = color;
        MarkDirty();
    }
}

void Button::SetPressedColor(glm::vec4 color)
{
    if (mPressedColor != color)
    {
        mPressedColor = color;
        MarkDirty();
    }
}

void Button::SetLockedColor(glm::vec4 color)
{
    if (mLockedColor != color)
    {
        mLockedColor = color;
        MarkDirty();
    }
}

glm::vec4 Button::GetNormalColor()
{
    return mNormalColor;
}

glm::vec4 Button::GetHoveredColor()
{
    return mHoveredColor;
}

glm::vec4 Button::GetPressedColor()
{
    return mPressedColor;
}

glm::vec4 Button::GetLockedColor()
{
    return mLockedColor;
}

void Button::SetUseQuadStateColor(bool inUse)
{
    mUseQuadStateColor = inUse;
}

void Button::SetUseTextStateColor(bool inUse)
{
    mUseTextStateColor = inUse;
}

void Button::SetHandleMouse(bool inHandle)
{
    sHandleMouseInput = inHandle;
}

void Button::SetHandleGamepad(bool inHandle)
{
    sHandleGamepadInput = inHandle;
}

void Button::SetHandleKeyboard(bool inHandle)
{
    sHandleKeyboardInput = inHandle;
}

void Button::EnableRightClickPress(bool enable)
{
    mRightClickPress = enable;
}

bool Button::IsRightClickPressEnabled()
{
    return mRightClickPress;
}

void Button::SetTextString(const std::string& newTextString)
{
    mText->SetText(newTextString);
}

const std::string& Button::GetTextString() const
{
    return mText->GetText();
}

void Button::SetNavUp(Node* up)
{
    mNavUp = ResolveWeakPtr<Button>(up);
}

void Button::SetNavDown(Node* down)
{
    mNavDown = ResolveWeakPtr<Button>(down);
}

void Button::SetNavLeft(Node* left)
{
    mNavLeft = ResolveWeakPtr<Button>(left);
}

void Button::SetNavRight(Node* right)
{
    mNavRight = ResolveWeakPtr<Button>(right);
}

Node* Button::GetNavUp()
{
    return mNavUp.Get();
}

Node* Button::GetNavDown()
{
    return mNavDown.Get();
}

Node* Button::GetNavLeft()
{
    return mNavLeft.Get();
}

Node* Button::GetNavRight()
{
    return mNavRight.Get();
}

Text* Button::GetText()
{
    return mText;
}

Quad* Button::GetQuad()
{
    return mQuad;
}

void Button::Activate()
{
    EmitSignal("Activated", { this });
    CallFunction("OnActivated", { this });
}

void Button::SetUvScale(glm::vec2 scale)
{
    mUvScale = scale;
    MarkDirty();
}

glm::vec2 Button::GetUvScale() const
{
    return mUvScale;
}

void Button::SetUvOffset(glm::vec2 offset)
{
    mUvOffset = offset;
    MarkDirty();
}

glm::vec2 Button::GetUvOffset() const
{
    return mUvOffset;
}

#if EDITOR
#include "imgui.h"
#include "TextureCrop/TextureCropEditor.h"

bool Button::DrawCustomProperty(Property& prop)
{
    Texture* tex = mNormalTexture.Get<Texture>();

    if (prop.mName == "Crop Texture")
    {
        if (tex != nullptr)
        {
            if (ImGui::Button("Crop Texture"))
            {
                Button* self = this;
                GetTextureCropEditor()->Open(tex, mUvScale, mUvOffset,
                    [self](glm::vec2 scale, glm::vec2 offset) {
                        self->SetUvScale(scale);
                        self->SetUvOffset(offset);
                    });
            }
            GetTextureCropEditor()->DrawPopup();
        }
        return true;
    }

    if (prop.mName == "Match Texture Aspect")
    {
        if (tex != nullptr)
        {
            if (ImGui::Button("Match Texture Aspect"))
            {
                float texW = static_cast<float>(tex->GetWidth());
                float texH = static_cast<float>(tex->GetHeight());
                if (texW > 0.0f && texH > 0.0f)
                {
                    float texAR = texW / texH;
                    float widgetW = GetWidth();
                    float widgetH = GetHeight();
                    if (widgetW >= widgetH)
                        SetDimensions(widgetW, widgetW / texAR);
                    else
                        SetDimensions(widgetH * texAR, widgetH);
                }
            }
        }
        return true;
    }

    if (prop.mName == "Match Texture Size")
    {
        if (tex != nullptr)
        {
            if (ImGui::Button("Match Texture Size"))
            {
                SetDimensions(static_cast<float>(tex->GetWidth()),
                              static_cast<float>(tex->GetHeight()));
            }
        }
        return true;
    }

    return false;
}
#endif
