#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "ui/ui_renderer.hpp"

#include <yoga/Yoga.h>

#include <string>
#include <vector>

namespace frame::ui {

enum class FlexDir : u8 { Row, Column };
enum class Align   : u8 { Stretch, Start, Center, End };
enum class Justify : u8 { Start, Center, End, SpaceBetween };

struct BoxStyle {
    FlexDir dir     = FlexDir::Column;
    Align   align   = Align::Stretch;
    Justify justify = Justify::Start;
    f32     widthDip   = -1.0f; // <0 = auto
    f32     heightDip  = -1.0f;
    f32     widthPct   = -1.0f;
    f32     heightPct  = -1.0f;
    f32     flexGrow   = 0.0f;
    f32     padX       = 0.0f;
    f32     padY       = 0.0f;
    f32     gap        = 0.0f;
    f32     posLeftDip = -1.0f; // >=0 enables absolute positioning
    f32     posTopDip  = -1.0f;
    f32     posRightDip  = -1.0f;
    f32     posBottomDip = -1.0f;

    u32     bgColor      = 0;
    u32     hoverBgColor = 0;
    u32     borderColor  = 0;
    f32     borderWidth  = 0.0f;
    f32     radiusDip    = 0.0f;
    bool    clipChildren = false;
    bool    interactive  = false;
    bool    blocksViewportInput = false;
};

// CSS-Flexbox-semantics declarative UI tree powered by Meta Yoga v3.2.1 + DirectWrite.
// Automatically scales all layout dimensions, radii, borders, and DirectWrite font rasterization
// by `effectiveScale = osDpiScale * userUiScale` (behaves identically to crisp HTML/CSS zoom!).
class YogaUiContext {
public:
    YogaUiContext();
    ~YogaUiContext();

    YogaUiContext(const YogaUiContext&) = delete;
    YogaUiContext& operator=(const YogaUiContext&) = delete;

    void beginLayout(UiRenderer& renderer,
                     u32 viewportWidthPx,
                     u32 viewportHeightPx,
                     f32 effectiveScale,
                     f32 mouseXPx,
                     f32 mouseYPx,
                     bool mouseClicked);

    // Push/Pop Flexbox container; returns index for optional hit testing.
    u32 beginBox(const BoxStyle& style, u32 actionId = 0);
    void endBox();

    // Leaf label measured via DirectWrite at exact physical pixel size
    void addText(std::string text, FontKind font, f32 fontSizeDip, u32 colorRgba8);

    // Button helper (Flexbox box + text + hover highlight + click trigger)
    bool addButton(std::string label, u32 actionId, bool active = false, f32 fontSizeDip = 12.5f);

    // Solves Yoga CSS Flexbox layout, performs hit-testing, and emits batched GPU quads.
    void endLayoutAndEmit();

    u32  clickedAction() const { return clickedAction_; }
    bool wantsMouse() const { return mouseOverUi_; }

private:
    struct Node {
        YGNodeRef yg = nullptr;
        BoxStyle  style{};
        u32       actionId = 0;
        bool      isText   = false;
        std::string text;
        FontKind  font     = FontKind::Sans;
        f32       fontSizeDip = 13.0f;
        u32       textColor   = 0xFFFFFFFFu;
        std::vector<u32> children;
    };

    void emitRecursive(u32 idx, f32 parentX, f32 parentY, Vec4f clipPx);
    void resetNodes();

    YGConfigRef        ygConfig_ = nullptr;
    UiRenderer*        renderer_ = nullptr;
    std::vector<Node>  nodes_;
    std::vector<u32>   stack_;

    u32  viewW_         = 1;
    u32  viewH_         = 1;
    f32  scale_         = 1.0f;
    f32  mouseX_        = -1.0f;
    f32  mouseY_        = -1.0f;
    bool mouseClicked_  = false;

    u32  clickedAction_ = 0;
    u32  hoveredAction_ = 0;
    bool mouseOverUi_   = false;
};

} // namespace frame::ui
