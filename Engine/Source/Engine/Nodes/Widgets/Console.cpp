#include "Nodes/Widgets/Console.h"
#include "Assets/Font.h"
#include "Renderer.h"
#include "Engine.h"

#include "AssetManager.h"
#include "Log.h"

FORCE_LINK_DEF(Console);
DEFINE_NODE(ConsoleOutputText, Text);
DEFINE_NODE(Console, Canvas);

void Console::Create()
{
    Super::Create();

    mFont = LoadAsset<Font>("F_RobotoMono16");

    mOutputCanvas = CreateChild<Canvas>("OutputCanvas");

    const uint32_t defaultNumLines = 5;
    SetNumOutputLines(defaultNumLines);

    SetAnchorMode(AnchorMode::FullStretch);
    SetRatios(0.0f, 0.0f, 1.0f, 1.0f);
    mOutputCanvas->SetAnchorMode(AnchorMode::FullStretch);
    mOutputCanvas->SetRatios(0.0f, 0.0f, 1.0f, 1.0f);

}

void Console::WriteOutput(const char* output, glm::vec4 color)
{
    // Anything that logs lands here, on its own thread: Crow workers, the async loader. The output
    // lines are child widgets, and moving one shifts SharedPtrs through the canvas's child list, so
    // the renderer can walk into an empty slot on the main thread. Only record the line here;
    // ApplyPendingOutput() touches the widgets, from Tick. Taking the log mutex is what guards the
    // list; it's recursive, and every LogX() already holds it.
    if (!IsShuttingDown() &&
        mNumOutputLines > 0)
    {
        LockLog();
        mPendingOutput.push_back({ output, color });
        while (mPendingOutput.size() > mNumOutputLines)
        {
            // Only the newest lines can show, and nothing drains this while the console is hidden.
            mPendingOutput.pop_front();
        }
        UnlockLog();
    }
}

void Console::ApplyPendingOutput()
{
    std::deque<PendingOutput> pending;

    LockLog();
    pending.swap(mPendingOutput);
    UnlockLog();

    for (const PendingOutput& line : pending)
    {
        uint32_t numChildren = mOutputCanvas->GetNumChildren();
        OCT_ASSERT(numChildren > 0);

        uint32_t lastIndex = numChildren - 1;

        ConsoleOutputText* text = (ConsoleOutputText*)mOutputCanvas->GetChild(lastIndex);
        mOutputCanvas->RemoveChild(lastIndex);
        text->SetText(line.mText.c_str());
        text->SetColor(line.mColor);
        text->SetVisible(true);
        text->mLifetime = mTextLifetime + mTextFadeTime;
        mOutputCanvas->AddChild(text, 0);
        MarkDirty();
    }
}

void Console::Tick(float deltaTime)
{
    TickCommon(deltaTime);
    Canvas::Tick(deltaTime);
}

void Console::EditorTick(float deltaTime)
{
    TickCommon(deltaTime);
    Canvas::EditorTick(deltaTime);
}

void Console::TickCommon(float deltaTime)
{
    ApplyPendingOutput();

    if (IsDirty())
    {
        // Update the output Text lines
        const float xPos = 0.0f;
        float yPos = 0.0f;
        for (uint32_t i = 0; i < mOutputCanvas->GetNumChildren(); ++i)
        {
            ConsoleOutputText* text = (ConsoleOutputText*)mOutputCanvas->GetChild(i);
            text->SetPosition(xPos, yPos);
            text->SetTextSize(mTextSize);
            text->SetFont(mFont.Get<Font>());

            yPos += mTextSize;
        }
    }

    // Update fade out
    for (uint32_t i = 0; i < mOutputCanvas->GetNumChildren(); ++i)
    {
        ConsoleOutputText* text = (ConsoleOutputText*)mOutputCanvas->GetChild(i);

        if (text->mLifetime > 0.0f)
        {
            text->mLifetime -= GetAppClock()->DeltaTime();

            if (text->mLifetime <= 0.0f)
            {
                text->mLifetime = 0.0f;
                text->SetVisible(false);
            }
            else if (text->mLifetime < mTextFadeTime)
            {
                // TODO: Fade out smoothly. Might want to add a Tint value to Text so we don't
                // have to update the entire text vertex buffer just to fade out...
            }
        }
    }
}

void Console::ProcessInput(const char* input)
{
    // TODO
}

void Console::SetNumOutputLines(uint32_t numLines)
{
    if (mNumOutputLines != numLines)
    {
        // Destroy old widgets
        for (int32_t i = (int32_t)mOutputCanvas->GetNumChildren() - 1; i >= 0 ; --i)
        {
            Widget* oldText = mOutputCanvas->GetChild(i)->As<Widget>();
            mOutputCanvas->RemoveChild(i);
            delete oldText;
        }

        mOutputLines.clear();

        for (uint32_t i = 0; i < numLines; ++i)
        {
            // Allocate Text widgets and parent them to this widget.
            char name[32];
            snprintf(name, 32, "Line%d", (int)i);
            SharedPtr<ConsoleOutputText> newText = ResolvePtr<ConsoleOutputText>(mOutputCanvas->CreateChild<ConsoleOutputText>(name));
            newText->SetText("");
            mOutputLines.push_back(newText);
        }

        mNumOutputLines = numLines;
        MarkDirty();
    }
}

void Console::SetTextSize(float size)
{
    mTextSize = size;
    MarkDirty();
}

void Console::SetFont(Font* font)
{
    mFont = font;
    MarkDirty();
}

void Console::SetTextLifetime(float lifetime)
{
    mTextLifetime = lifetime;
}

void Console::SetTextFadeTime(float fadeTime)
{
    mTextFadeTime = fadeTime;
}
