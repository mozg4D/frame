#pragma once

#include "core/types.hpp"
#include "editor/component_selection.hpp"

namespace frame::editor::gesture {

// Unified P / L pivot-edit key state machine (D15: guarantees blur/focusLost rollback).
struct PivotKeyState {
    bool held           = false;
    bool stateBeforeKey = false;
    bool gestureRan     = false;
    bool pendingRelease = false;
    f64  downTimeSec    = 0.0;

    // Forces pivotEdit=true while held; records prior state.
    bool onKeyDown(bool& pivotEdit, f64 nowSec = 0.0) noexcept;
    // If dragging, defers restoration until onDragFinish; otherwise restores if a gesture ran else toggles!
    bool onKeyUp(bool& pivotEdit, bool dragging, f64 nowSec = 0.0) noexcept;
    // Marks that an active transform gesture consumed this hold.
    void markGesture() noexcept { if (held) gestureRan = true; }
    // Resolves deferred key-up after drag ends or cancels.
    bool onDragFinish(bool& pivotEdit) noexcept;
    // D15: Window blur / focusLost always resets held key and restores stateBeforeKey cleanly.
    bool onFocusLost(bool& pivotEdit) noexcept;
};

// Distinguish dragging a control from dragging the transform gizmo.
// Click travel is inclusive. A drag starts at the returned distance.
enum class ThresholdUse : u8 { Gizmo = 1, Control = 2, Click = 3 };

enum class PointerDevice : u8 {
    Mouse = 0,
    Touch = 1,
    Pen   = 2,
};

struct DragThresholdInput {
    comp_sel::Scope scope       = comp_sel::Scope::Objects;
    bool            isSpline    = false;
    bool            editPivot   = false;
    bool            ctrl        = false;
    bool            shift       = false;
    PointerDevice   device      = PointerDevice::Mouse;
    f32             uiScale     = 1.0f;
    ThresholdUse    use         = ThresholdUse::Gizmo;
};

f32 computeDragThresholdPx(const DragThresholdInput& in) noexcept;

// Resolve before the host pays for a spline hit test. Explicit scale arms
// own the press, while the body allows an active control to take priority.
enum class GizmoPress : u8 { CheckControls, Marquee, Scale, Skew };
GizmoPress routeGizmoPress(bool axisScale, bool alt, bool pivotEdit, bool marqueeTool = false) noexcept;

} // namespace frame::editor::gesture
