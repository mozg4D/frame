#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "ui/svg_icons.hpp"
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
    bool    wrap    = false;

    f32     widthDip     = -1.0f; // <0 = auto
    f32     heightDip    = -1.0f;
    f32     minWidthDip  = -1.0f;
    f32     minHeightDip = -1.0f;
    f32     widthPct     = -1.0f;
    f32     heightPct    = -1.0f;
    f32     flexBasisDip = -1.0f; // >=0 sets explicit YGNodeStyleSetFlexBasis (use 0 for equal 1fr columns!)
    f32     flexGrow     = 0.0f;
    f32     flexShrink   = 1.0f;
    f32     padX         = 0.0f;
    f32     padY         = 0.0f;
    f32     padLeft      = -1.0f;
    f32     padRight     = -1.0f;
    f32     padTop       = -1.0f;
    f32     padBottom    = -1.0f;
    f32     gap          = 0.0f;
    f32     posLeftDip   = -1.0f; // >=0 enables absolute positioning
    f32     posTopDip    = -1.0f;
    f32     posRightDip  = -1.0f;
    f32     posBottomDip = -1.0f;
    f32     marginLeft   = 0.0f;
    f32     marginRight  = 0.0f;
    f32     marginTop    = 0.0f;
    f32     marginBottom = 0.0f;

    u32     bgColor          = 0;
    u32     hoverBgColor     = 0;
    u32     borderColor      = 0;
    u32     hoverBorderColor = 0;
    f32     hoverBorderWidth = 0.0f;
    u32     borderTopColor   = 0; // Optional 1px top inset accent (Frame active tab)
    f32     borderWidth      = 0.0f;
    f32     radiusDip        = 0.0f;
    bool    topOnlyRadius    = false;
    u32     textureSrv       = kInvalidU32; // Optional bindless texture swatch

    bool    hasIcon        = false;
    IconId  icon           = IconId::NewFile;
    f32     iconOpacity    = 1.0f;
    u32     iconTint       = 0xFFFFFFFFu;
    u32     hoverIconTint  = 0;
    bool    cornerTriangle = false; // #btnRender::after bottom-right triangle

    bool    hasChecker     = false;
    u32     checkerBColor  = 0;
    f32     checkerCellDip = 8.0f;

    bool    clipChildren        = false;
    f32     scrollOffsetYDip    = 0.0f; // Vertical scroll offset applied to children inside clipped container
    bool    interactive         = false;
    bool    blocksViewportInput = false;
};

// CSS-Flexbox-semantics declarative UI tree powered by Meta Yoga v3.2.1 + DirectWrite + Direct2D SVG Atlas.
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
                     bool mouseClicked,
                     bool mouseJustPressed = false,
                     bool mouseDoubleClicked = false,
                     bool mouseRightClicked = false);

    // Push/Pop Flexbox container; returns node index for post-layout rect/hover queries.
    u32 beginBox(const BoxStyle& style, u32 actionId = 0);
    void endBox();

    // Leaf label measured via DirectWrite at exact physical pixel size
    void addText(std::string text, FontKind font, f32 fontSizeDip, u32 colorRgba8);

    // Compact HTML Frame attribute/text button helper
    u32 addButton(std::string label, u32 actionId, bool active = false, f32 fontSizeDip = 14.0f, f32 padXDip = 5.0f, f32 padYDip = 2.0f);

    // Exact HTML .tbtn / .tabbtn / .obj-lib-item crisp SVG icon button
    u32 addIconButton(IconId icon, u32 actionId, bool active = false,
                      f32 widthDip = 32.0f, f32 heightDip = 32.0f,
                      f32 radiusDip = 6.0f, f32 opacity = 1.0f,
                      bool showActiveBox = true, bool cornerTriangle = false);

    // Solves Yoga CSS Flexbox layout, performs hit-testing, and emits batched GPU quads.
    void endLayoutAndEmit();

    u32   clickedAction() const { return clickedAction_; }
    u32   pressedAction() const { return pressedAction_; }
    u32   doubleClickedAction() const { return doubleClickedAction_; }
    u32   rightClickedAction() const { return rightClickedAction_; }
    u32   hoveredAction() const { return hoveredAction_; }
    bool  wantsMouse() const { return mouseOverUi_; }
    bool  blocksViewportAt(f32 x, f32 y) const;
    f32   scale() const { return scale_; }

    Vec4f nodeRectPx(u32 nodeIdx) const { return nodeIdx < nodes_.size() ? nodes_[nodeIdx].resolvedRect : Vec4f{}; }
    bool  isNodeHovered(u32 nodeIdx) const { return nodeIdx < nodes_.size() && nodes_[nodeIdx].hovered; }

private:
    struct Node {
        YGNodeRef yg = nullptr;
        BoxStyle  style{};
        u32       actionId = 0;
        bool      isText   = false;
        std::string text;
        FontKind  font        = FontKind::Mono;
        f32       fontSizeDip = 14.0f;
        u32       textColor   = 0xFFFFFFFFu;
        Vec4f     resolvedRect{};
        bool      hovered     = false;
        std::vector<u32> children;
    };

    void emitRecursive(u32 idx, f32 parentX, f32 parentY, Vec4f clipPx);
    void resetNodes();

    YGConfigRef        ygConfig_ = nullptr;
    UiRenderer*        renderer_ = nullptr;
    std::vector<Node>  nodes_;
    std::vector<Vec4f> hitRects_;
    std::vector<u32>   stack_;

    u32  viewW_         = 1;
    u32  viewH_         = 1;
    f32  scale_         = 1.0f;
    f32  mouseX_        = -1.0f;
    f32  mouseY_        = -1.0f;
    bool mouseClicked_  = false;
    bool mousePressed_  = false;
    bool mouseDblClick_ = false;
    bool mouseRClick_   = false;

    u32  clickedAction_       = 0;
    u32  pressedAction_       = 0;
    u32  doubleClickedAction_ = 0;
    u32  rightClickedAction_  = 0;
    u32  hoveredAction_       = 0;
    bool mouseOverUi_         = false;
};

} // namespace frame::ui
