#include "UI/UIStyleSheet.h"
#include "Nodes/Widgets/Widget.h"
#include "Log.h"

#include <cstring>
#include <cctype>
#include <algorithm>

//------------------------------------------------------------
// CSSSelector
//------------------------------------------------------------

int32_t CSSSelector::GetSpecificity() const
{
    int32_t specificity = 0;

    switch (mType)
    {
    case CSSSelectorType::Id:      specificity = 100; break;
    case CSSSelectorType::Class:   specificity = 10; break;
    case CSSSelectorType::Element: specificity = 1; break;
    default: break;
    }

    // A pseudo-class counts like a class, as in CSS.
    if (mState != CSSPseudoState::None)
        specificity += 10;

    return specificity;
}

//------------------------------------------------------------
// UIStyleSheet - parsing helpers
//------------------------------------------------------------

void UIStyleSheet::SkipWhitespace(const char*& cursor)
{
    while (*cursor && isspace((unsigned char)*cursor))
        cursor++;
}

void UIStyleSheet::SkipComments(const char*& cursor)
{
    if (cursor[0] == '/' && cursor[1] == '*')
    {
        cursor += 2;
        while (*cursor && !(cursor[0] == '*' && cursor[1] == '/'))
            cursor++;
        if (*cursor) cursor += 2; // skip */
    }
}

void UIStyleSheet::SkipWhitespaceAndComments(const char*& cursor)
{
    while (*cursor)
    {
        SkipWhitespace(cursor);
        if (cursor[0] == '/' && cursor[1] == '*')
            SkipComments(cursor);
        else
            break;
    }
}

std::string UIStyleSheet::ReadIdentifier(const char*& cursor)
{
    std::string result;
    while (*cursor && (isalnum((unsigned char)*cursor) || *cursor == '-' || *cursor == '_'))
    {
        result += *cursor;
        cursor++;
    }
    return result;
}

std::string UIStyleSheet::ReadUntil(const char*& cursor, char delim)
{
    std::string result;
    while (*cursor && *cursor != delim)
    {
        result += *cursor;
        cursor++;
    }
    return result;
}

//------------------------------------------------------------
// UIStyleSheet - parsing
//------------------------------------------------------------

void UIStyleSheet::Parse(const std::string& cssSource)
{
    Clear();
    ParseAndAppend(cssSource);
}

void UIStyleSheet::ParseAndAppend(const std::string& cssSource)
{
    const char* cursor = cssSource.c_str();

    while (*cursor)
    {
        SkipWhitespaceAndComments(cursor);
        if (!*cursor) break;

        // Parse the selector list: one or more simple selectors separated by
        // commas, each optionally followed by a pseudo-class (.btn:hover).
        // Anything else (descendant, child or compound selectors, unknown
        // pseudo-classes) is not supported; the whole rule is skipped with a
        // warning rather than applied to the wrong elements.
        std::vector<CSSSelector> selectors;
        bool supported = true;
        const char* selectorStart = cursor;

        while (*cursor && *cursor != '{')
        {
            CSSSelector selector;

            if (*cursor == '#')
            {
                cursor++; // skip #
                selector.mType = CSSSelectorType::Id;
                selector.mValue = ReadIdentifier(cursor);
            }
            else if (*cursor == '.')
            {
                cursor++; // skip .
                selector.mType = CSSSelectorType::Class;
                selector.mValue = ReadIdentifier(cursor);
            }
            else if (isalpha((unsigned char)*cursor) || *cursor == '_')
            {
                selector.mType = CSSSelectorType::Element;
                selector.mValue = ReadIdentifier(cursor);
            }

            if (selector.mValue.empty())
            {
                supported = false;
                break;
            }

            if (*cursor == ':')
            {
                cursor++; // skip :
                std::string pseudo = ReadIdentifier(cursor);

                if (pseudo == "hover" || pseudo == "focus")
                    selector.mState = CSSPseudoState::Hover;
                else if (pseudo == "active" || pseudo == "pressed")
                    selector.mState = CSSPseudoState::Pressed;
                else if (pseudo == "disabled" || pseudo == "locked")
                    selector.mState = CSSPseudoState::Locked;
                else
                {
                    supported = false;
                    break;
                }
            }

            SkipWhitespaceAndComments(cursor);

            if (*cursor == ',')
            {
                selectors.push_back(selector);
                cursor++; // skip ,
                SkipWhitespaceAndComments(cursor);

                if (*cursor == '{')
                {
                    // Trailing comma
                    supported = false;
                }
                continue;
            }

            if (*cursor == '{')
            {
                selectors.push_back(selector);
                break;
            }

            // Something follows the simple selector that is not understood.
            supported = false;
            break;
        }

        // Find the block, whatever the selector looked like.
        while (*cursor && *cursor != '{') cursor++;

        if (!supported || selectors.empty())
        {
            std::string text(selectorStart, cursor);
            while (!text.empty() && isspace((unsigned char)text.back()))
                text.pop_back();
            LogWarning("UIStyleSheet: unsupported selector '%s', rule skipped. Supported: tag, .class, #id, "
                       "comma lists, and :hover / :active / :disabled on buttons.", text.c_str());
            selectors.clear();
        }

        if (!*cursor) break;
        cursor++; // skip '{'

        // Parse property block
        CSSRule rule;

        while (*cursor)
        {
            SkipWhitespaceAndComments(cursor);
            if (*cursor == '}') { cursor++; break; }
            if (!*cursor) break;

            // Read property name (may start with -- for custom props)
            std::string propName;
            if (cursor[0] == '-' && cursor[1] == '-')
            {
                propName += '-'; cursor++;
                propName += '-'; cursor++;
                propName += ReadIdentifier(cursor);
            }
            else
            {
                propName = ReadIdentifier(cursor);
            }

            SkipWhitespace(cursor);

            // Expect ':'
            if (*cursor != ':')
            {
                // Skip to next ';' or '}'
                while (*cursor && *cursor != ';' && *cursor != '}') cursor++;
                if (*cursor == ';') cursor++;
                continue;
            }
            cursor++; // skip ':'

            SkipWhitespace(cursor);

            // Read value (everything until ';' or '}')
            std::string valueStr;
            while (*cursor && *cursor != ';' && *cursor != '}')
            {
                valueStr += *cursor;
                cursor++;
            }
            if (*cursor == ';') cursor++;

            // Trim trailing whitespace from value
            while (!valueStr.empty() && isspace((unsigned char)valueStr.back()))
                valueStr.pop_back();

            if (!propName.empty() && !valueStr.empty())
            {
                CSSProperty prop;
                prop.mName = propName;
                prop.mValue = ParseCSSGenericValue(valueStr.c_str());

                if (prop.mValue.IsValid())
                {
                    rule.mProperties.push_back(prop);
                }
            }
        }

        if (!rule.mProperties.empty())
        {
            for (const CSSSelector& selector : selectors)
            {
                CSSRule copy = rule;
                copy.mSelector = selector;
                mRules.push_back(std::move(copy));
            }
        }
    }
}

void UIStyleSheet::Clear()
{
    mRules.clear();
}

//------------------------------------------------------------
// UIStyleSheet - matching
//------------------------------------------------------------

static bool ClassListContains(const char* classList, const std::string& target)
{
    if (!classList || classList[0] == '\0') return false;

    const char* p = classList;
    while (*p)
    {
        while (*p && isspace((unsigned char)*p)) p++;
        const char* start = p;
        while (*p && !isspace((unsigned char)*p)) p++;

        if ((size_t)(p - start) == target.size() &&
            strncmp(start, target.c_str(), target.size()) == 0)
        {
            return true;
        }
    }
    return false;
}

void UIStyleSheet::GetMatchingRules(
    const char* elementType,
    const char* className,
    const char* id,
    std::vector<const CSSRule*>& outRules) const
{
    for (const CSSRule& rule : mRules)
    {
        bool match = false;

        switch (rule.mSelector.mType)
        {
        case CSSSelectorType::Element:
            if (elementType && strcmp(elementType, rule.mSelector.mValue.c_str()) == 0)
                match = true;
            break;

        case CSSSelectorType::Class:
            if (ClassListContains(className, rule.mSelector.mValue))
                match = true;
            break;

        case CSSSelectorType::Id:
            if (id && strcmp(id, rule.mSelector.mValue.c_str()) == 0)
                match = true;
            break;
        }

        if (match)
        {
            outRules.push_back(&rule);
        }
    }

    // Sort by specificity (lowest first, so later = higher priority). Stable, so
    // between rules of equal specificity the one written later wins.
    std::stable_sort(outRules.begin(), outRules.end(),
        [](const CSSRule* a, const CSSRule* b)
        {
            return a->mSelector.GetSpecificity() < b->mSelector.GetSpecificity();
        });
}

void UIStyleSheet::ApplyStyles(
    Widget* widget,
    const char* elementType,
    const char* className,
    const char* id) const
{
    std::vector<const CSSRule*> matchingRules;
    GetMatchingRules(elementType, className, id, matchingRules);

    for (const CSSRule* rule : matchingRules)
    {
        CSSPseudoState state = rule->mSelector.mState;

        for (const CSSProperty& prop : rule->mProperties)
        {
            if (state == CSSPseudoState::None)
            {
                ApplyCSSProperty(widget, elementType, prop.mName, prop.mValue);
                continue;
            }

            // A state rule only means something on a button, where it maps onto
            // the per-state colour and texture the Button already has.
            if (widget == nullptr || !widget->Is("Button"))
                continue;

            const char* stateName =
                (state == CSSPseudoState::Hover) ? "hovered" :
                (state == CSSPseudoState::Pressed) ? "pressed" : "locked";

            if (prop.mName == "background-color" || prop.mName == "bg-color")
            {
                ApplyCSSProperty(widget, elementType, std::string("--") + stateName + "-color", prop.mValue);
            }
            else if (prop.mName == "background-image")
            {
                ApplyCSSProperty(widget, elementType, std::string("--") + stateName + "-texture", prop.mValue);
            }
            // Other properties cannot change per state and are ignored.
        }
    }
}
