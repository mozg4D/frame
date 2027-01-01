#include "editor/gesture_session.hpp"
#include "core/ui_controls.hpp"

#include <algorithm>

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
    if (in.use == ThresholdUse::Click)
        return ui::clickTravelPx(in.device == PointerDevice::Touch) * scale;
    const bool plainMouseSpline =
        in.scope == comp_sel::Scope::Components &&
        in.isSpline &&
        !in.editPivot &&
        !in.ctrl &&
        !in.shift &&
        in.device == PointerDevice::Mouse;
    if (plainMouseSpline) return 2.0f * scale;
    return (in.use == ThresholdUse::Control ? 4.0f : 6.0f) * scale;
}

GizmoPress routeGizmoPress(bool axisScale, bool alt, bool pivotEdit, bool marqueeTool) noexcept {
    if (marqueeTool) return GizmoPress::Marquee;
    if (alt) return axisScale && !pivotEdit ? GizmoPress::Skew : GizmoPress::Marquee;
    return axisScale ? GizmoPress::Scale : GizmoPress::CheckControls;
}

} // namespace frame::editor::gesture
