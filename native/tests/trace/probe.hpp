#pragma once

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
namespace frame::trace {
inline unsigned entries = 0;
inline void enter() { ++entries; }
extern "C" EMSCRIPTEN_KEEPALIVE unsigned frame_test_ungroup_entries() { return entries; }
}
#else
#include "scene/scene_store.hpp"
#include <cstdio>

namespace frame::trace {
// The pipe invokes the bridge synchronously. Observe the real journal and
// publish sites independently of dispatch, including an unowned mutation.
inline thread_local SceneStore* scene = nullptr;
inline thread_local unsigned serial = 0, tx = 0;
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
inline void begin() { atomic = true; tx = ++serial; event("begin"); }
inline void dispatch() { if (!atomic) tx = ++serial; event("dispatch"); }
inline void enter() { event("enter"); }
}
#endif
