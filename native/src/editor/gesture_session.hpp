#pragma once

#include "core/types.hpp"
#include "editor/component_selection.hpp"
#include "editor/gizmo_math.hpp"

#include <cmath>
#include <cstdint>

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

// Unified pointer motion threshold gate (D13):
// Plain mouse spline drag (scope==Spline && !editPivot && !ctrl && !shift && mouse) -> 2 CSS px;
// all other drags -> 6 CSS px.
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
};

f32 computeDragThresholdPx(const DragThresholdInput& in) noexcept;

struct DragThresholdGate {
    bool armed       = false;
    bool crossed     = false;
    f32  startX      = 0.0f;
    f32  startY      = 0.0f;
    f32  thresholdPx = 6.0f;

    void arm(f32 x, f32 y, const DragThresholdInput& in) noexcept;
    bool update(f32 x, f32 y) noexcept;
    void reset() noexcept { armed = false; crossed = false; }
};

// Unified click-stack repeat-click state machine (D17: 8 CSS px radius, identical invalidation keys).
struct ClickStackState {
    bool hasLast    = false;
    f64  lastX      = 0.0;
    f64  lastY      = 0.0;
    u64  viewKey    = 0;
    u64  cameraKey  = 0;
    u64  sceneKey   = 0;
    u64  selectKey  = 0;
    u32  cycleIndex = 0;

    void reset() noexcept {
        hasLast    = false;
        cycleIndex = 0;
    }

    // Evaluates whether a repeat click continues the existing stack (returning next cycle index)
    // or starts a fresh stack at index 0.
    u32 advanceOrReset(f64 xCss,
                       f64 yCss,
                       bool objectMode,
                       bool isReplaceOp,
                       bool linesOnly,
                       bool allowCycle,
                       u64 curViewKey,
                       u64 curCameraKey,
                       u64 curSceneKey,
                       u64 curSelectKey,
                       bool& outAdvanced) noexcept;
};

// Unified Alt+Left Marquee session state machine.
struct MarqueeState {
    bool active        = false;
    bool addLatched    = false;
    bool toggleLatched = false;
    f32  startX        = 0.0f;
    f32  startY        = 0.0f;
    f32  curX          = 0.0f;
    f32  curY          = 0.0f;

    void begin(f32 x, f32 y, bool shiftDown, bool ctrlDown) noexcept;
    void update(f32 x, f32 y) noexcept { if (active) { curX = x; curY = y; } }
    void cancel() noexcept { active = false; }
    comp_sel::SetOp latchedOp() const noexcept;
    bool isTapFallback(f32 uiScale = 1.0f) const noexcept;
    Vec4f normalizedRect() const noexcept;
};

// Unified pointer priority resolver (D5/D6/D7):
// Extends comp_sel::resolvePointerPriority with Alt + explicit axis ScaleX/Y/Z -> GizmoSkew when !pivotEdit.
struct PointerPriorityExInput {
    comp_sel::PointerPriorityInput base{};
    bool                           hitGizmoScaleAxis = false;
    bool                           pivotEdit         = false;
};

comp_sel::PointerAction resolvePointerPriorityEx(const PointerPriorityExInput& in) noexcept;

} // namespace frame::editor::gesture
