#include "ui/yoga_ui.hpp"

#include <algorithm>
#include <cmath>

namespace frame::ui {

YogaUiContext::YogaUiContext() {
    ygConfig_ = YGConfigNew();
    YGConfigSetPointScaleFactor(ygConfig_, 1.0f); // Exact physical pixels for crisp 1px borders
}

YogaUiContext::~YogaUiContext() {
    resetNodes();
    if (ygConfig_) YGConfigFree(ygConfig_);
}

void YogaUiContext::resetNodes() {
    for (auto& n : nodes_) {
        if (n.yg) YGNodeFree(n.yg);
    }
    nodes_.clear();
    stack_.clear();
}

void YogaUiContext::beginLayout(UiRenderer& renderer,
                                u32 viewportWidthPx,
                                u32 viewportHeightPx,
                                f32 effectiveScale,
                                f32 mouseXPx,
                                f32 mouseYPx,
                                bool mouseClicked,
                                bool mouseJustPressed,
                                bool mouseDoubleClicked) {
    resetNodes();
    renderer_            = &renderer;
    viewW_               = std::max(viewportWidthPx, 1u);
    viewH_               = std::max(viewportHeightPx, 1u);
    scale_               = std::clamp(effectiveScale, 0.5f, 3.0f);
    mouseX_              = mouseXPx;
    mouseY_              = mouseYPx;
    mouseClicked_        = mouseClicked;
    mousePressed_        = mouseJustPressed;
    mouseDblClick_       = mouseDoubleClicked;
    clickedAction_       = 0;
    pressedAction_       = 0;
    doubleClickedAction_ = 0;
    hoveredAction_       = 0;
    mouseOverUi_         = false;

    BoxStyle rootStyle{};
    rootStyle.dir = FlexDir::Column;
    u32 rootIdx = beginBox(rootStyle, 0);
    YGNodeStyleSetWidth(nodes_[rootIdx].yg, static_cast<f32>(viewW_));
    YGNodeStyleSetHeight(nodes_[rootIdx].yg, static_cast<f32>(viewH_));
}

u32 YogaUiContext::beginBox(const BoxStyle& style, u32 actionId) {
    const u32 idx = static_cast<u32>(nodes_.size());
    Node n{};
    n.yg       = YGNodeNewWithConfig(ygConfig_);
    n.style    = style;
    n.actionId = actionId;

    YGNodeStyleSetFlexDirection(n.yg, style.dir == FlexDir::Row ? YGFlexDirectionRow : YGFlexDirectionColumn);

    switch (style.align) {
    case Align::Stretch: YGNodeStyleSetAlignItems(n.yg, YGAlignStretch); break;
    case Align::Start:   YGNodeStyleSetAlignItems(n.yg, YGAlignFlexStart); break;
    case Align::Center:  YGNodeStyleSetAlignItems(n.yg, YGAlignCenter); break;
    case Align::End:     YGNodeStyleSetAlignItems(n.yg, YGAlignFlexEnd); break;
    }

    switch (style.justify) {
    case Justify::Start:        YGNodeStyleSetJustifyContent(n.yg, YGJustifyFlexStart); break;
    case Justify::Center:       YGNodeStyleSetJustifyContent(n.yg, YGJustifyCenter); break;
    case Justify::End:          YGNodeStyleSetJustifyContent(n.yg, YGJustifyFlexEnd); break;
    case Justify::SpaceBetween: YGNodeStyleSetJustifyContent(n.yg, YGJustifySpaceBetween); break;
    }

    if (style.widthDip >= 0.0f)  YGNodeStyleSetWidth(n.yg, std::round(style.widthDip * scale_));
    if (style.heightDip >= 0.0f) YGNodeStyleSetHeight(n.yg, std::round(style.heightDip * scale_));
    if (style.widthPct >= 0.0f)  YGNodeStyleSetWidthPercent(n.yg, style.widthPct);
    if (style.heightPct >= 0.0f) YGNodeStyleSetHeightPercent(n.yg, style.heightPct);
    if (style.flexGrow > 0.0f)   YGNodeStyleSetFlexGrow(n.yg, style.flexGrow);
    YGNodeStyleSetFlexShrink(n.yg, style.flexShrink);

    if (style.padX > 0.0f) YGNodeStyleSetPadding(n.yg, YGEdgeHorizontal, std::round(style.padX * scale_));
    if (style.padY > 0.0f) YGNodeStyleSetPadding(n.yg, YGEdgeVertical, std::round(style.padY * scale_));
    if (style.gap > 0.0f)  YGNodeStyleSetGap(n.yg, YGGutterAll, std::round(style.gap * scale_));

    const bool absPos = style.posLeftDip >= 0.0f || style.posTopDip >= 0.0f ||
                        style.posRightDip >= 0.0f || style.posBottomDip >= 0.0f;
    if (absPos) {
        YGNodeStyleSetPositionType(n.yg, YGPositionTypeAbsolute);
        if (style.posLeftDip >= 0.0f)   YGNodeStyleSetPosition(n.yg, YGEdgeLeft, std::round(style.posLeftDip * scale_));
        if (style.posTopDip >= 0.0f)    YGNodeStyleSetPosition(n.yg, YGEdgeTop, std::round(style.posTopDip * scale_));
        if (style.posRightDip >= 0.0f)  YGNodeStyleSetPosition(n.yg, YGEdgeRight, std::round(style.posRightDip * scale_));
        if (style.posBottomDip >= 0.0f) YGNodeStyleSetPosition(n.yg, YGEdgeBottom, std::round(style.posBottomDip * scale_));
    }

    nodes_.push_back(std::move(n));
    if (!stack_.empty()) {
        const u32 parentIdx = stack_.back();
        const size_t childSlot = YGNodeGetChildCount(nodes_[parentIdx].yg);
        YGNodeInsertChild(nodes_[parentIdx].yg, nodes_[idx].yg, childSlot);
        nodes_[parentIdx].children.push_back(idx);
    }
    stack_.push_back(idx);
    return idx;
}

void YogaUiContext::endBox() {
    if (stack_.size() > 1) stack_.pop_back();
}

void YogaUiContext::addText(std::string text, FontKind font, f32 fontSizeDip, u32 colorRgba8) {
    const f32 pxSize = fontSizeDip * scale_;
    const Vec2f measured = renderer_->textAtlas().measureUtf8(text, font, pxSize);

    const u32 idx = static_cast<u32>(nodes_.size());
    Node n{};
    n.yg          = YGNodeNewWithConfig(ygConfig_);
    n.isText      = true;
    n.text        = std::move(text);
    n.font        = font;
    n.fontSizeDip = fontSizeDip;
    n.textColor   = colorRgba8;

    YGNodeStyleSetWidth(n.yg, std::ceil(measured.x));
    YGNodeStyleSetHeight(n.yg, std::ceil(measured.y));
    YGNodeStyleSetFlexShrink(n.yg, 0.0f);

    nodes_.push_back(std::move(n));
    if (!stack_.empty()) {
        const u32 parentIdx = stack_.back();
        const size_t childSlot = YGNodeGetChildCount(nodes_[parentIdx].yg);
        YGNodeInsertChild(nodes_[parentIdx].yg, nodes_[idx].yg, childSlot);
        nodes_[parentIdx].children.push_back(idx);
    }
}

u32 YogaUiContext::addButton(std::string label, u32 actionId, bool active, f32 fontSizeDip, f32 padXDip, f32 padYDip) {
    BoxStyle s{};
    s.dir         = FlexDir::Row;
    s.align       = Align::Center;
    s.justify     = Justify::Center;
    s.padX        = padXDip;
    s.padY        = padYDip;
    s.radiusDip   = 5.0f;
    s.borderWidth = 1.0f;
    s.flexShrink  = 0.0f;
    s.interactive = true;
    s.blocksViewportInput = true;
    if (active) {
        s.bgColor      = packRgba8(42, 122, 178, 235);
        s.hoverBgColor = packRgba8(52, 138, 198, 245);
        s.borderColor  = packRgba8(92, 188, 248, 255);
    } else {
        s.bgColor      = packRgba8(36, 40, 48, 225);
        s.hoverBgColor = packRgba8(52, 58, 70, 238);
        s.borderColor  = packRgba8(74, 82, 96, 210);
    }
    const u32 id = beginBox(s, actionId);
    addText(std::move(label), FontKind::Sans, fontSizeDip,
            active ? packRgba8(248, 252, 255, 255) : packRgba8(216, 222, 234, 255));
    endBox();
    return id;
}

void YogaUiContext::endLayoutAndEmit() {
    if (nodes_.empty()) return;
    YGNodeCalculateLayout(nodes_[0].yg, static_cast<f32>(viewW_), static_cast<f32>(viewH_), YGDirectionLTR);

    const Vec4f fullClip{0.0f, 0.0f, static_cast<f32>(viewW_), static_cast<f32>(viewH_)};
    emitRecursive(0, 0.0f, 0.0f, fullClip);
}

void YogaUiContext::emitRecursive(u32 idx, f32 parentX, f32 parentY, Vec4f clipPx) {
    Node& n = nodes_[idx];
    const f32 x = parentX + YGNodeLayoutGetLeft(n.yg);
    const f32 y = parentY + YGNodeLayoutGetTop(n.yg);
    const f32 w = YGNodeLayoutGetWidth(n.yg);
    const f32 h = YGNodeLayoutGetHeight(n.yg);
    const Vec4f rect{x, y, x + w, y + h};
    n.resolvedRect = rect;

    if (n.isText) {
        renderer_->pushText(n.text, x, y, clipPx, n.font, n.fontSizeDip * scale_, n.textColor);
        return;
    }

    const bool inside = (mouseX_ >= rect.x && mouseX_ <= rect.z && mouseY_ >= rect.y && mouseY_ <= rect.w &&
                         mouseX_ >= clipPx.x && mouseX_ <= clipPx.z && mouseY_ >= clipPx.y && mouseY_ <= clipPx.w);
    n.hovered = inside;

    if (inside && (n.style.blocksViewportInput || n.style.interactive)) {
        mouseOverUi_ = true;
    }

    u32 bg = n.style.bgColor;
    if (inside && n.style.interactive) {
        if (n.style.hoverBgColor != 0) bg = n.style.hoverBgColor;
        if (n.actionId != 0) {
            hoveredAction_ = n.actionId;
            if (mouseClicked_)  clickedAction_       = n.actionId;
            if (mousePressed_)  pressedAction_       = n.actionId;
            if (mouseDblClick_) doubleClickedAction_ = n.actionId;
        }
    }

    const f32 borderPx = n.style.borderWidth > 0.0f ? std::max(1.0f, std::round(n.style.borderWidth * scale_)) : 0.0f;
    if (n.style.textureSrv != kInvalidU32) {
        renderer_->pushTextureRect(rect, clipPx, n.style.textureSrv, n.style.radiusDip * scale_, n.style.borderColor, borderPx);
    } else if ((bg & 0xFF000000u) != 0 || borderPx > 0.0f) {
        renderer_->pushRect(rect, clipPx, bg, n.style.radiusDip * scale_, n.style.borderColor, borderPx);
    }

    Vec4f childClip = clipPx;
    if (n.style.clipChildren) {
        childClip.x = std::max(clipPx.x, rect.x);
        childClip.y = std::max(clipPx.y, rect.y);
        childClip.z = std::min(clipPx.z, rect.z);
        childClip.w = std::min(clipPx.w, rect.w);
    }

    for (u32 childIdx : n.children) {
        emitRecursive(childIdx, x, y, childClip);
    }
}

} // namespace frame::ui
