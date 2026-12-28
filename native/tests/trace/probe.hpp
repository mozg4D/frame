#pragma once

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
namespace frame::trace {
inline unsigned entries = 0;
inline unsigned gestures[63] = {};
inline void gesture(unsigned kind) { ++gestures[kind]; }
inline void enter() { ++entries; }
#ifdef FRAME_PROBE_EXPORTS
extern "C" EMSCRIPTEN_KEEPALIVE unsigned frame_test_gesture_count(unsigned kind) {
    return kind < 63 ? gestures[kind] : 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE unsigned frame_test_ungroup_entries() { return entries; }
#endif
}
#else
#include "scene/scene_store.hpp"
#include <cstdio>
#include <cstdlib>

namespace frame::trace {
// Only the private desktop test sets this path inside its temporary profile.
inline void gesture(unsigned kind) {
    if (const auto* path = _wgetenv(L"FRAME_TRACE_INPUT")) {
        if (auto* file = _wfopen(path, L"ab")) {
            std::fputc('0' + kind, file);
            std::fclose(file);
        }
    }
}
// The pipe invokes the bridge synchronously. Observe the real journal and
// publish sites independently of dispatch, including an unowned mutation.
inline thread_local SceneStore* scene = nullptr;
inline thread_local unsigned tx = 0;
inline thread_local bool atomic = false, skipPlanner = false;
struct Request {
    explicit Request(SceneStore& store) { scene = &store; tx = 0; atomic = false; }
    ~Request() { scene = nullptr; skipPlanner = false; }
};
inline void event(const char* phase, size_t removed = 0, size_t lifted = 0) {
    if (!scene) return;
    std::printf("[FrameNative] TRACE %s %s %u %llu %llu %u %u %u %zu %zu\n",
        phase, atomic ? "api.batch" : tx ? "api" : "direct", tx,
        static_cast<unsigned long long>(scene->structureRevision()),
        static_cast<unsigned long long>(scene->selectionRevision()),
        scene->undoDepth(), scene->count(), scene->selectedCount(), removed, lifted);
    std::fflush(stdout);
}
inline void begin() { atomic = true; event("begin"); }
inline void dispatch(unsigned ticket) { tx = ticket; event("dispatch"); }
inline void enter() { event("enter"); }
}
#endif

namespace frame::trace {
inline thread_local unsigned operation = 0;
inline void onPosition() {
    gesture(6);
    if (operation == 7) gesture(9);
    if (operation == 2) gesture(44);
}
inline void onWrite(bool inverse) {
    gesture(inverse ? 8 : 7);
    if (operation == 2) gesture(45);
    else if (operation == 8) gesture(46);
    else if (operation != 7) gesture(47);
}
inline void onParent() { if (operation == 5) gesture(4); }
inline void onTargetLinks() {
    gesture(operation == 4 ? 52 : operation == 5 ? 53 : operation == 2 ? 54 : operation == 8 ? 55 : 56);
}
inline void onGroupPayload(unsigned mode) {
    const bool owned = operation == 2 || (mode == 0 ? operation == 3 || operation == 4 :
        operation == 8 || (mode == 1 && operation == 1));
    gesture(owned ? 40 + mode : 43);
}
inline void onOwnerLink(bool insert) {
    const bool owned = operation == 2 || operation == 8 ||
        (insert ? operation == 3 || operation == 4 : operation == 1);
    gesture(owned ? (insert ? 34 : 35) : 36);
}
inline void onParentWrite(bool inverse) {
    const bool owned = operation == 2 || operation == 8 ||
        (!inverse && (operation == 1 || operation == 3 || operation == 5));
    gesture(owned ? (inverse ? 26 : 25) : 27);
}
inline void onSelection(bool toggle) {
    gesture(operation == 6 ? 5 : 12);
    if (toggle) gesture(10);
}
inline void onMove() { gesture(operation == 5 ? 1 : 0); }
inline void onRowOrder() {
    const bool edit = operation == 5 || operation == 1;
    gesture(edit ? 37 : operation == 8 || operation == 2 ? 38 : 39);
}
inline void onMoveFocus() { gesture(operation == 5 ? 31 : 30); }
inline void onSelectionReplay(bool published) {
    gesture(operation == 8 || operation == 2 ? (published ? 29 : 28) : 30);
}
inline void onInspection() {
    const bool edit = operation == 1 || operation == 3 || operation == 4 || operation == 5;
    gesture(operation == 9 ? 13 : operation == 2 ? 33 : edit ? 32 : 15);
}
inline void onPlacement(bool group) {
    gesture(operation == (group ? 3u : 1u) || operation == 2 ? (group ? 20 : 21) : 22);
}
inline void onReplayOrder(bool undo) {
    gesture(operation == 8 ? (undo ? 48 : 49) : operation == 2 && undo ? 50 : 51);
}
inline void onHistory(bool redo) {
    gesture(operation == 8 ? (redo ? 18 : 17) : 19);
}
#if defined(__EMSCRIPTEN__) && defined(FRAME_PROBE_EXPORTS)
extern "C" EMSCRIPTEN_KEEPALIVE void frame_test_history(unsigned redo) {
    onHistory(redo != 0);
}
extern "C" EMSCRIPTEN_KEEPALIVE void frame_test_selection_applied() {
    onSelectionReplay(true);
}
#endif
inline void onSuccess() {
    if (operation == 9) gesture(14);
    if (operation == 8) gesture(16);
    if (operation == 3) gesture(23);
    if (operation == 1) gesture(24);
    if (operation == 5) gesture(2);
    if (operation == 7) gesture(3);
    if (operation == 6) gesture(11);
}
}
