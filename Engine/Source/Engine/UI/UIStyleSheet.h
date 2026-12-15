#pragma once

#include "UI/UITypes.h"

#include <string>
#include <vector>

//------------------------------------------------------------
// CSS Selector
//------------------------------------------------------------

enum class CSSSelectorType : uint8_t
{
    Element,    // div, button, etc.  (specificity 1)
    Class,      // .classname         (specificity 10)
    Id          // #idname            (specificity 100)
};

// State named by a pseudo-class. Only buttons have states, and the styles for
// them are applied once at load like everything else: a :hover rule sets the
// button's hovered colour / texture, it is not re-evaluated every frame.
enum class CSSPseudoState : uint8_t
{
    None,
    Hover,      // :hover, :focus
    Pressed,    // :active, :pressed
    Locked      // :disabled, :locked
};

struct CSSSelector
{
    CSSSelectorType mType = CSSSelectorType::Element;
    std::string mValue;
    CSSPseudoState mState = CSSPseudoState::None;

    int32_t GetSpecificity() const;
};

//------------------------------------------------------------
// CSS Rule
//------------------------------------------------------------

struct CSSProperty
{
    std::string mName;
    CSSValue mValue;
};

struct CSSRule
{
    CSSSelector mSelector;
    std::vector<CSSProperty> mProperties;
};

//------------------------------------------------------------
// UIStyleSheet
//------------------------------------------------------------

class UIStyleSheet
{
public:

    void Parse(const std::string& cssSource);
    void ParseAndAppend(const std::string& cssSource);
    void Clear();

    void GetMatchingRules(
        const char* elementType,
        const char* className,
        const char* id,
        std::vector<const CSSRule*>& outRules) const;

    void ApplyStyles(
        Widget* widget,
        const char* elementType,
        const char* className,
        const char* id) const;

private:

    std::vector<CSSRule> mRules;

    static void SkipWhitespace(const char*& cursor);
    static void SkipComments(const char*& cursor);
    static void SkipWhitespaceAndComments(const char*& cursor);
    static std::string ReadIdentifier(const char*& cursor);
    static std::string ReadUntil(const char*& cursor, char delim);
};
