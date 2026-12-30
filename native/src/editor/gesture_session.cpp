#include "editor/gesture_session.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor::gesture {

bool PivotKeyState::onKeyDown(bool& pivotEdit, f64 nowSec) noexcept {
    if (held) return false;
    held           = true;
    stateBeforeKey = pivotEdit;
    gestureRan     = false;
    pendingRelease = false;
    downTimeSec    = nowSec;
    pivotEdit      = true;
    return true;
}

bool PivotKeyState::onKeyUp(bool& pivotEdit, bool dragging, f64 /*nowSec*/) noexcept {
    if (!held) return false;
    if (dragging) {
        pendingRelease = true;
        return false;
    }
    held           = false;
    pendingRelease = false;
    pivotEdit      = gestureRan ? stateBeforeKey : !stateBeforeKey;
    gestureRan     = false;
    return true;
}

bool PivotKeyState::onDragFinish(bool& pivotEdit) noexcept {
    if (!pendingRelease) return false;
    held           = false;
    pendingRelease = false;
    pivotEdit      = gestureRan ? stateBeforeKey : !stateBeforeKey;
    gestureRan     = false;
    return true;
}

bool PivotKeyState::onFocusLost(bool& pivotEdit) noexcept {
    if (!held && !pendingRelease) return false;
    pivotEdit      = stateBeforeKey;
    held           = false;
    pendingRelease = false;
    gestureRan     = false;
    return true;
}

f32 computeDragThresholdPx(const DragThresholdInput& in) noexcept {
    const f32 scale = std::max(in.uiScale, 0.5f);
    const bool plainMouseSpline =
        in.scope == comp_sel::Scope::Components &&
        in.isSpline &&
        !in.editPivot &&
        !in.ctrl &&
        !in.shift &&
        in.device == PointerDevice::Mouse;
    return (plainMouseSpline ? 2.0f : 6.0f) * scale;
}

void DragThresholdGate::arm(f32 x, f32 y, const DragThresholdInput& in) noexcept {
    armed       = true;
    crossed     = false;
    startX      = x;
    startY      = y;
    thresholdPx = computeDragThresholdPx(in);
}

bool DragThresholdGate::update(f32 x, f32 y) noexcept {
    if (!armed) return true;
    if (crossed) return true;
    const f32 dist = std::hypot(x - startX, y - startY);
    if (dist >= thresholdPx) {
        crossed = true;
        return true;
    }
    return false;
}

u32 ClickStackState::advanceOrReset(f64 xCss,
                                    f64 yCss,
                                    bool objectMode,
                                    bool isReplaceOp,
                                    bool linesOnly,
                                    bool allowCycle,
                                    u64 curViewKey,
                                    u64 curCameraKey,
                                    u64 curSceneKey,
                                    u64 curSelectKey,
                                    bool& outAdvanced) noexcept {
    comp_sel::ClickStackQuery q{};
    q.hasPrev       = hasLast && allowCycle;
    q.objectMode    = objectMode;
    q.isReplaceOp   = isReplaceOp;
    q.linesOnly     = linesOnly;
    q.cameraSame    = (viewKey == curViewKey) && (cameraKey == curCameraKey);
    q.sceneSame     = (sceneKey == curSceneKey);
    q.selectionSame = (selectKey == curSelectKey);
    q.x             = xCss;
    q.y             = yCss;
    q.prevX         = lastX;
    q.prevY         = lastY;

    if (comp_sel::shouldAdvanceClickStack(q)) {
        ++cycleIndex;
        outAdvanced = true;
    } else {
        cycleIndex  = 0u;
        outAdvanced = false;
    }
    hasLast   = allowCycle && objectMode && isReplaceOp && !linesOnly;
    lastX     = xCss;
    lastY     = yCss;
    viewKey   = curViewKey;
    cameraKey = curCameraKey;
    sceneKey  = curSceneKey;
    selectKey = curSelectKey;
    return cycleIndex;
}

void MarqueeState::begin(f32 x, f32 y, bool shiftDown, bool ctrlDown) noexcept {
    active        = true;
    addLatched    = shiftDown;
    toggleLatched = !shiftDown && ctrlDown;
    startX        = x;
    startY        = y;
    curX          = x;
    curY          = y;
}

comp_sel::SetOp MarqueeState::latchedOp() const noexcept {
    if (addLatched) return comp_sel::SetOp::Add;
    if (toggleLatched) return comp_sel::SetOp::Toggle;
    return comp_sel::SetOp::Replace;
}

bool MarqueeState::isTapFallback(f32 uiScale) const noexcept {
    const f32 tol = 3.0f * std::max(uiScale, 0.5f);
    return std::abs(curX - startX) < tol && std::abs(curY - startY) < tol;
}

Vec4f MarqueeState::normalizedRect() const noexcept {
    return {
        std::min(startX, curX),
        std::min(startY, curY),
        std::max(startX, curX),
        std::max(startY, curY)
    };
}

comp_sel::PointerAction resolvePointerPriorityEx(const PointerPriorityExInput& in) noexcept {
    if (in.base.toolActive) return comp_sel::PointerAction::ToolIntercept;
    // D6: Alt + explicit axis ScaleX/Y/Z (when !pivotEdit) invokes Skew instead of Marquee!
    if (in.base.isAltDown && in.hitGizmoScaleAxis && !in.pivotEdit) {
        return comp_sel::PointerAction::GizmoSkew;
    }
    return comp_sel::resolvePointerPriority(in.base);
}

} // namespace frame::editor::gesture
