#include "ui/ui_context.hpp"
#include "gpu/win32_window.hpp"

#include <algorithm>
#include <cmath>

namespace frame::ui {

void UiContext::resetNodes() {
    nodes_.clear();
    hitRects_.clear();
    stack_.clear();
}

void UiContext::beginLayout(UiRenderer& renderer,
                            u32 viewportWidthPx,
                            u32 viewportHeightPx,
                            f32 effectiveScale) {
    resetNodes();
    renderer_            = &renderer;
    viewW_               = std::max(viewportWidthPx, 1u);
    viewH_               = std::max(viewportHeightPx, 1u);
    scale_               = std::clamp(effectiveScale, 0.5f, 3.0f);
    clickedAction_       = 0;
    pressedAction_       = 0;
    doubleClickedAction_ = 0;
    rightClickedAction_  = 0;
    hoveredAction_       = 0;
    doubleClickedEmpty_  = false;
    rightClickedEmpty_   = false;
    mouseOverUi_         = false;

    layout_.clear(scale_);
    beginBox({}, 0);
}

u32 UiContext::beginBox(const BoxStyle& style, UiAction actionId) {
    const u32 idx = layout_.append(stack_.empty() ? kInvalidU32 : stack_.back(), style);
    auto& n = nodes_.emplace_back();
    n.style = style;
    n.actionId = actionId;
    stack_.push_back(idx);
    return idx;
}

void UiContext::endBox() {
    if (stack_.size() > 1) stack_.pop_back();
}

void UiContext::addText(std::string text, FontKind font, f32 fontSizeDip, u32 colorRgba8) {
    const f32 pxSize = fontSizeDip * scale_;
    const Vec2f measured = renderer_->textAtlas().measureUtf8(text, font, pxSize);

    BoxStyle style{};
    style.widthDip = std::ceil(measured.x) / scale_;
    style.heightDip = std::ceil(measured.y) / scale_;
    style.flexShrink = 0;
    const auto idx = beginBox(style);
    endBox();
    auto& n = nodes_[idx];
    n.isText      = true;
    n.text        = std::move(text);
    n.font        = font;
    n.fontSizeDip = fontSizeDip;
    n.textColor   = colorRgba8;
}

u32 UiContext::addButton(std::string label, UiAction actionId, bool active, f32 fontSizeDip, f32 padXDip, f32 padYDip) {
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
    const auto look=choiceAppearance(active,false);
    s.bgColor=look.background;
    s.hoverBgColor=choiceAppearance(active,true).background;
    s.borderColor=look.border;
    const u32 id = beginBox(s, actionId);
    addText(std::move(label), FontKind::Mono, fontSizeDip,
            active ? packRgba8(0xFF, 0xFF, 0xFF, 255) : palette::kTextEdit);
    endBox();
    return id;
}

u32 UiContext::addIconButton(IconId icon, UiAction actionId, bool active,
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
    const auto style = buttonAppearance(active && showActiveBox,false);
    s.bgColor = style.background;
    s.hoverBgColor = buttonAppearance(active && showActiveBox,true).background;
    s.borderColor = style.border;
    s.borderWidth = style.width;
    const u32 id = beginBox(s, actionId);
    endBox();
    return id;
}

void UiContext::endLayoutAndEmit(const gpu::WindowInputState& input) {
    const bool cancel = input.focusLost || input.keyPressed == VK_ESCAPE || input.touchPanning;
    const bool pressed = !cancel && (input.leftJustPressed || input.leftDoubleJustPressed);
    const bool rightPressed = !cancel && input.rightJustPressed;
    const bool hover = input.mouseInside || pressed || rightPressed || input.leftClicked || input.leftDoubleClicked || input.rightClicked;
    mouseX_ = hover ? input.mouseX : -1.0f;
    mouseY_ = hover ? input.mouseY : -1.0f;
    layout_.solve(static_cast<f32>(viewW_), static_cast<f32>(viewH_));
    for (u32 i=0; i<nodes_.size(); ++i) paint(i);

    armedNow_ = pressed || rightPressed;
    if (armedNow_) {
        // Motion and release can arrive before the next layout. Hit the
        // original point using the same stacking and clipping as paint().
        armed_ = pressed ? Button::Left : Button::Right;
        armedAction_ = hoveredAction_;
        if (input.leftJustReleased || input.rightJustReleased || input.mouseDeltaX || input.mouseDeltaY || input.dragged) {
            armedAction_ = 0;
            for (size_t i = nodes_.size(); i-- > 0;) {
                const auto& n = nodes_[i];
                if (n.style.interactive && n.actionId &&
                    layout_.target(static_cast<u32>(i)).contains(input.pressStartX, input.pressStartY)) {
                    armedAction_ = n.actionId;
                    break;
                }
            }
        }
        if (pressed) pressedAction_ = armedAction_;
    }
    if (!cancel && armedAction_ == hoveredAction_) {
        if (armed_ == Button::Left && input.leftJustReleased) {
            if (input.leftDoubleClicked) {
                doubleClickedAction_ = armedAction_;
                doubleClickedEmpty_ = !armedAction_;
            } else if (input.leftClicked) clickedAction_ = armedAction_;
        } else if (armed_ == Button::Right && input.rightClicked) {
            rightClickedAction_ = armedAction_;
            rightClickedEmpty_ = !armedAction_;
        }
    }
    if (cancel || !(armed_ == Button::Right ? input.rightDown : input.leftDown)) armed_ = Button::None;
}

bool UiContext::blocksViewportAt(f32 x, f32 y) const {
    for (const auto& r : hitRects_) if (r.contains(x,y)) return true;
    return false;
}

void UiContext::paint(u32 idx) {
    Node& n = nodes_[idx];
    const auto& r = layout_.rect(idx);
    const auto& clip = layout_.clip(idx);
    const Vec4f rect{r.x,r.y,r.z,r.w};
    const Vec4f clipPx{clip.x,clip.y,clip.z,clip.w};
    n.resolvedRect = rect;

    if (n.isText) {
        renderer_->pushText(n.text, rect.x, rect.y, clipPx, n.font, n.fontSizeDip * scale_, n.textColor);
        return;
    }

    const auto target = layout_.target(idx);
    const bool inside = target.contains(mouseX_, mouseY_);
    n.hovered = inside;
    if (n.style.blocksViewportInput || n.style.interactive) {
        hitRects_.push_back(target);
        mouseOverUi_ |= inside;
    }

    u32 bg = n.style.bgColor;
    if (inside && n.style.interactive) {
        if (n.style.hoverBgColor != 0) bg = n.style.hoverBgColor;
        if (n.actionId != 0) hoveredAction_ = n.actionId;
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

    if (n.isField) {
        FieldState inactive;
        inactive.multiline=true;
        auto& field=n.field ? *n.field : inactive;
        field.pointer={mouseX_,mouseY_};
        const auto p=field.multiline ? std::round(4.f*scale_) : 0.f;
        const auto x=p*.5f;
        renderer_->pushField(n.text,field,{rect.x+x,rect.y+p,rect.z-x,rect.w-p},clipPx,14.f*scale_,n.textColor);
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
}

} // namespace frame::ui
