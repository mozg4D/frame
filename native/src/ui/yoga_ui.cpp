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
    hitRects_.clear();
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
                                bool mouseDoubleClicked,
                                bool mouseRightClicked) {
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
    mouseRClick_         = mouseRightClicked;
    clickedAction_       = 0;
    pressedAction_       = 0;
    doubleClickedAction_ = 0;
    rightClickedAction_  = 0;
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
    if (style.wrap) YGNodeStyleSetFlexWrap(n.yg, YGWrapWrap);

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

    if (style.widthDip >= 0.0f)     YGNodeStyleSetWidth(n.yg, std::round(style.widthDip * scale_));
    if (style.heightDip >= 0.0f)    YGNodeStyleSetHeight(n.yg, std::round(style.heightDip * scale_));
    if (style.minWidthDip >= 0.0f)  YGNodeStyleSetMinWidth(n.yg, std::round(style.minWidthDip * scale_));
    if (style.minHeightDip >= 0.0f) YGNodeStyleSetMinHeight(n.yg, std::round(style.minHeightDip * scale_));
    if (style.widthPct >= 0.0f)     YGNodeStyleSetWidthPercent(n.yg, style.widthPct);
    if (style.heightPct >= 0.0f)    YGNodeStyleSetHeightPercent(n.yg, style.heightPct);
    if (style.flexBasisDip >= 0.0f) YGNodeStyleSetFlexBasis(n.yg, std::round(style.flexBasisDip * scale_));
    if (style.flexGrow > 0.0f)      YGNodeStyleSetFlexGrow(n.yg, style.flexGrow);
    YGNodeStyleSetFlexShrink(n.yg, style.flexShrink);

    if (style.padX > 0.0f) YGNodeStyleSetPadding(n.yg, YGEdgeHorizontal, std::round(style.padX * scale_));
    if (style.padY > 0.0f) YGNodeStyleSetPadding(n.yg, YGEdgeVertical, std::round(style.padY * scale_));
    if (style.padLeft >= 0.0f)   YGNodeStyleSetPadding(n.yg, YGEdgeLeft, std::round(style.padLeft * scale_));
    if (style.padRight >= 0.0f)  YGNodeStyleSetPadding(n.yg, YGEdgeRight, std::round(style.padRight * scale_));
    if (style.padTop >= 0.0f)    YGNodeStyleSetPadding(n.yg, YGEdgeTop, std::round(style.padTop * scale_));
    if (style.padBottom >= 0.0f) YGNodeStyleSetPadding(n.yg, YGEdgeBottom, std::round(style.padBottom * scale_));
    if (style.gap > 0.0f)  YGNodeStyleSetGap(n.yg, YGGutterAll, std::round(style.gap * scale_));
    if (style.marginLeft != 0.0f)   YGNodeStyleSetMargin(n.yg, YGEdgeLeft,   std::round(style.marginLeft * scale_));
    if (style.marginRight != 0.0f)  YGNodeStyleSetMargin(n.yg, YGEdgeRight,  std::round(style.marginRight * scale_));
    if (style.marginTop != 0.0f)    YGNodeStyleSetMargin(n.yg, YGEdgeTop,    std::round(style.marginTop * scale_));
    if (style.marginBottom != 0.0f) YGNodeStyleSetMargin(n.yg, YGEdgeBottom, std::round(style.marginBottom * scale_));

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
    // Matches index.html .attr-btn / .attr-btn.on
    BoxStyle s{};
    s.dir         = FlexDir::Row;
    s.align       = Align::Center;
    s.justify     = Justify::Center;
    s.padX        = padXDip;
    s.padY        = padYDip;
    s.radiusDip   = 5.0f;
    s.borderWidth = active ? 1.0f : 0.0f;
    s.flexShrink  = 0.0f;
    s.interactive = true;
    s.blocksViewportInput = true;
    if (active) {
        s.bgColor      = palette::kBgActiveBtn;  // #293747
        s.hoverBgColor = palette::kBgActiveBtn;
        s.borderColor  = palette::kBorderActive; // #6681ad
    } else {
        s.bgColor      = packRgba8(0x1A, 0x1A, 0x1A, 255); // #1a1a1a
        s.hoverBgColor = packRgba8(0x33, 0x33, 0x33, 255); // #333333
        s.borderColor  = 0;
    }
    const u32 id = beginBox(s, actionId);
    addText(std::move(label), FontKind::Mono, fontSizeDip,
            active ? packRgba8(0xFF, 0xFF, 0xFF, 255) : palette::kTextEdit);
    endBox();
    return id;
}

u32 YogaUiContext::addIconButton(IconId icon, u32 actionId, bool active,
                                 f32 widthDip, f32 heightDip, f32 radiusDip, f32 opacity,
                                 bool showActiveBox, bool cornerTriangle) {
    // Matches index.html .tbtn / .tbtn:hover / .tbtn.on
    BoxStyle s{};
    s.dir            = FlexDir::Row;
    s.align          = Align::Center;
    s.justify        = Justify::Center;
    s.widthDip       = widthDip;
    s.heightDip      = heightDip;
    s.radiusDip      = radiusDip;
    s.flexShrink     = 0.0f;
    s.interactive    = true;
    s.blocksViewportInput = true;
    s.hasIcon        = true;
    s.icon           = icon;
    s.iconOpacity    = opacity;
    s.cornerTriangle = cornerTriangle;
    if (active && showActiveBox) {
        s.bgColor      = palette::kBgActiveBtn;  // #293747
        s.hoverBgColor = palette::kBgActiveBtn;
        s.borderColor  = palette::kBorderActive; // #6681ad
        s.borderWidth  = 1.0f;
    } else {
        s.bgColor      = 0;
        s.hoverBgColor = palette::kBgHover; // #4d4d4d
        s.borderWidth  = 0.0f;
    }
    const u32 id = beginBox(s, actionId);
    endBox();
    return id;
}

void YogaUiContext::endLayoutAndEmit() {
    if (nodes_.empty()) return;
    YGNodeCalculateLayout(nodes_[0].yg, static_cast<f32>(viewW_), static_cast<f32>(viewH_), YGDirectionLTR);

    const Vec4f fullClip{0.0f, 0.0f, static_cast<f32>(viewW_), static_cast<f32>(viewH_)};
    emitRecursive(0, 0.0f, 0.0f, fullClip);
}

bool YogaUiContext::blocksViewportAt(f32 x, f32 y) const {
    for (const auto& r : hitRects_)
        if (x >= r.x && x <= r.z && y >= r.y && y <= r.w) return true;
    return false;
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

    if (n.style.blocksViewportInput || n.style.interactive) {
        hitRects_.push_back({std::max(rect.x, clipPx.x), std::max(rect.y, clipPx.y),
                             std::min(rect.z, clipPx.z), std::min(rect.w, clipPx.w)});
        mouseOverUi_ |= inside;
    }

    u32 bg = n.style.bgColor;
    if (inside && n.style.interactive) {
        if (n.style.hoverBgColor != 0) bg = n.style.hoverBgColor;
        if (n.actionId != 0) {
            hoveredAction_ = n.actionId;
            if (mouseClicked_)  clickedAction_       = n.actionId;
            if (mousePressed_)  pressedAction_       = n.actionId;
            if (mouseDblClick_) doubleClickedAction_ = n.actionId;
            if (mouseRClick_)   rightClickedAction_  = n.actionId;
        }
    }

    u32 effBorderCol = n.style.borderColor;
    f32 effBorderDip = n.style.borderWidth;
    if (inside && n.style.interactive && n.style.hoverBorderWidth > 0.0f) {
        effBorderCol = n.style.hoverBorderColor;
        effBorderDip = n.style.hoverBorderWidth;
    }
    const f32 borderPx = effBorderDip > 0.0f ? std::max(1.0f, std::round(effBorderDip * scale_)) : 0.0f;
    const f32 topBorderPx = std::max(1.0f, std::round(1.0f * scale_));
    if (n.style.hasChecker) {
        renderer_->pushCheckerRect(rect, clipPx, bg != 0 ? bg : palette::kBgDark,
                                   n.style.checkerBColor != 0 ? n.style.checkerBColor : palette::kBgCheckerB,
                                   n.style.checkerCellDip * scale_, n.style.radiusDip * scale_);
    } else if (n.style.textureSrv != kInvalidU32) {
        renderer_->pushTextureRect(rect, clipPx, n.style.textureSrv, n.style.radiusDip * scale_, effBorderCol, borderPx);
    } else if ((bg & 0xFF000000u) != 0 || borderPx > 0.0f || (n.style.borderTopColor & 0xFF000000u) != 0) {
        renderer_->pushRect(rect, clipPx, bg, n.style.radiusDip * scale_, effBorderCol, borderPx,
                            n.style.topOnlyRadius, n.style.borderTopColor, topBorderPx);
    }

    if (n.style.hasIcon) {
        const u32 iconTint = (inside && n.style.interactive && n.style.hoverIconTint != 0u)
                                 ? n.style.hoverIconTint
                                 : n.style.iconTint;
        renderer_->pushIcon(n.style.icon, rect, clipPx, n.style.iconOpacity, iconTint);
    }

    if (n.style.cornerTriangle) {
        // Matches index.html #btnRender::after bottom-right 9x9 triangle (#c5c5c5)
        const f32 pad = std::round(2.0f * scale_);
        const f32 sz  = std::round(9.0f * scale_);
        const Vec2f p0{rect.z - pad, rect.w - pad};
        const Vec2f p1{rect.z - pad - sz, rect.w - pad};
        const Vec2f p2{rect.z - pad, rect.w - pad - sz};
        renderer_->pushTriangle(p0, p1, p2, clipPx, packRgba8(0xC5, 0xC5, 0xC5, 255));
    }

    Vec4f childClip = clipPx;
    if (n.style.clipChildren) {
        childClip.x = std::max(clipPx.x, rect.x);
        childClip.y = std::max(clipPx.y, rect.y);
        childClip.z = std::min(clipPx.z, rect.z);
        childClip.w = std::min(clipPx.w, rect.w);
    }

    const f32 childY = y - std::round(n.style.scrollOffsetYDip * scale_);
    for (u32 childIdx : n.children) {
        emitRecursive(childIdx, x, childY, childClip);
    }
}

} // namespace frame::ui
