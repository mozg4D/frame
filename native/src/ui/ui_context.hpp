#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "ui/svg_icons.hpp"
#include "ui/ui_renderer.hpp"

#include "core/ui_layout.hpp"

#include <string>
#include <vector>

namespace frame::gpu { struct WindowInputState; }

namespace frame::ui {

// Indexed actions compare both fields on release. Their item number is
// independent of the command id, including when the list grows or scrolls.
struct UiAction {
    u32 id;
    u32 index;
    constexpr UiAction(u32 command = 0, u32 item = 0) : id(command), index(item) {}
    constexpr bool operator==(const UiAction&) const = default;
    constexpr explicit operator bool() const { return id != 0; }
};

struct BoxStyle : LayoutStyle {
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

    bool    interactive         = false;
    bool    blocksViewportInput = false;
};

// Desktop paint adapter for the shared pixel layout and hit regions.
class UiContext {
public:
    UiContext() = default;

    UiContext(const UiContext&) = delete;
    UiContext& operator=(const UiContext&) = delete;

    void beginLayout(UiRenderer& renderer,
                     u32 viewportWidthPx,
                     u32 viewportHeightPx,
                     f32 effectiveScale);

    // Push/Pop Flexbox container; returns node index for post-layout rect/hover queries.
    u32 beginBox(const BoxStyle& style, UiAction actionId = 0);
    void endBox();

    // Leaf label measured via Frame glyph atlas at exact physical pixel size
    void addText(std::string text, FontKind font, f32 fontSizeDip, u32 colorRgba8);

    // Compact HTML Frame attribute/text button helper
    u32 addButton(std::string label, UiAction actionId, bool active = false, f32 fontSizeDip = 14.0f, f32 padXDip = 5.0f, f32 padYDip = 2.0f);

    // Exact HTML .tbtn / .tabbtn / .obj-lib-item crisp SVG icon button
    u32 addIconButton(IconId icon, UiAction actionId, bool active = false,
                      f32 widthDip = 32.0f, f32 heightDip = 32.0f,
                      f32 radiusDip = 6.0f, f32 opacity = 1.0f,
                      bool showActiveBox = true, bool cornerTriangle = false);

    // Solves Frame CSS Flexbox layout, performs hit-testing, and emits batched GPU quads.
    void endLayoutAndEmit(const gpu::WindowInputState& input);
    void field(std::string_view text, u32 color, FieldState* state = nullptr) {
        auto& node=nodes_[stack_.back()];
        node.field=state;
        node.isField=true;
        node.textColor=color;
        node.text=text;
    }

    // A virtual list can reuse the exact same item index during a
    // press. Consult the current binding only when arming or committing
    // the action, without adding owner records to every layout node.
    struct ActionOwner {
        Guid128 object{}, asset{};
        u64 revision = 0;
        u32 channel = kInvalidU32;
        bool operator==(const ActionOwner&) const = default;
    };
    void matchOwner(auto&& identify) {
        if (armedNow_) armedOwner_ = identify(armedAction_);
        else if ((clickedAction_ || rightClickedAction_ || doubleClickedAction_) &&
                 armedOwner_ != identify(armedAction_)) {
            clickedAction_ = rightClickedAction_ = doubleClickedAction_ = {};
        }
    }

    UiAction clickedAction() const { return clickedAction_; }
    UiAction pressedAction() const { return pressedAction_; }
    UiAction doubleClickedAction() const { return doubleClickedAction_; }
    UiAction rightClickedAction() const { return rightClickedAction_; }
    UiAction hoveredAction() const { return hoveredAction_; }
    bool  doubleClickedEmpty() const { return doubleClickedEmpty_; }
    bool  rightClickedEmpty() const { return rightClickedEmpty_; }
    bool  wantsMouse() const { return mouseOverUi_; }
    bool  blocksViewportAt(f32 x, f32 y) const;
    f32   scale() const { return scale_; }

    Vec4f nodeRectPx(u32 nodeIdx) const { return nodeIdx < nodes_.size() ? nodes_[nodeIdx].resolvedRect : Vec4f{}; }
    bool  isNodeHovered(u32 nodeIdx) const { return nodeIdx < nodes_.size() && nodes_[nodeIdx].hovered; }

private:
    struct Node {
        BoxStyle  style{};
        UiAction actionId = 0;
        bool      isText   = false;
        bool      isField  = false;
        FieldState* field = nullptr;
        std::string text;
        FontKind  font        = FontKind::Mono;
        f32       fontSizeDip = 14.0f;
        u32       textColor   = 0xFFFFFFFFu;
        Vec4f     resolvedRect{};
        bool      hovered     = false;
    };

    void paint(u32 idx);
    void resetNodes();

    Layout             layout_;
    UiRenderer*        renderer_ = nullptr;
    std::vector<Node>  nodes_;
    std::vector<PixelRect> hitRects_;
    std::vector<u32>   stack_;

    u32  viewW_         = 1;
    u32  viewH_         = 1;
    f32  scale_         = 1.0f;
    f32  mouseX_        = -1.0f;
    f32  mouseY_        = -1.0f;
    ActionOwner armedOwner_{};
    bool armedNow_ = false;
    UiAction armedAction_         = 0;
    UiAction clickedAction_       = 0;
    UiAction pressedAction_       = 0;
    UiAction doubleClickedAction_ = 0;
    UiAction rightClickedAction_  = 0;
    UiAction hoveredAction_       = 0;
    enum class Button { None, Left, Right };
    Button armed_             = Button::None;
    bool rightClickedEmpty_   = false;
    bool doubleClickedEmpty_  = false;
    bool mouseOverUi_         = false;
};

} // namespace frame::ui
