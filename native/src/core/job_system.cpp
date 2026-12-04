#include "core/job_system.hpp"

#include <algorithm>

namespace frame {

JobSystem::JobSystem(u32 workerCount) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    (void)workerCount;
#else
    if (workerCount == 0) {
        const u32 hw = std::thread::hardware_concurrency();
        workerCount = hw > 1 ? (hw - 1u) : 1u;
    }
    workers_.reserve(workerCount);
    for (u32 i = 0; i < workerCount; ++i) {
        workers_.emplace_back(&JobSystem::workerLoop, this, i);
    }
#endif
}

JobSystem::~JobSystem() {
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        stopping_ = true;
        ++batchEpoch_;
    }
    wakeCv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
#endif
}

void JobSystem::parallelFor(u32 count, u32 grainSize, const std::function<void(u32, u32)>& fn) {
    if (count == 0) return;
    grainSize = std::max(grainSize, 1u);
    if (count <= grainSize || workers_.empty()) {
        fn(0, count);
        return;
    }

    Batch batch{};
    batch.fn = &fn;
    batch.count = count;
    batch.grain = grainSize;
    batch.nextIndex.store(0, std::memory_order_relaxed);
    batch.activeWorkers.store(static_cast<u32>(workers_.size()), std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lk(mutex_);
        currentBatch_ = &batch;
        ++batchEpoch_;
    }
    wakeCv_.notify_all();

    // Main thread participates
    while (true) {
        const u32 start = batch.nextIndex.fetch_add(grainSize, std::memory_order_relaxed);
        if (start >= count) break;
        const u32 end = std::min(start + grainSize, count);
        fn(start, end);
    }

    // Wait for workers to finish current batch
    std::unique_lock<std::mutex> lk(mutex_);
    doneCv_.wait(lk, [&] { return batch.activeWorkers.load(std::memory_order_acquire) == 0; });
    currentBatch_ = nullptr;
}

void JobSystem::workerLoop(u32 /*workerIndex*/) {
    u64 seenEpoch = 0;
    while (true) {
        Batch* batch = nullptr;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            wakeCv_.wait(lk, [&] { return stopping_ || batchEpoch_ != seenEpoch; });
            if (stopping_) return;
            seenEpoch = batchEpoch_;
            batch = currentBatch_;
        }
        if (!batch) continue;

        const u32 count = batch->count;
        const u32 grain = batch->grain;
        while (true) {
            const u32 start = batch->nextIndex.fetch_add(grain, std::memory_order_relaxed);
            if (start >= count) break;
            const u32 end = std::min(start + grain, count);
            (*batch->fn)(start, end);
        }

        if (batch->activeWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::lock_guard<std::mutex> lk(mutex_);
            doneCv_.notify_one();
        }
    }
}

} // namespace frame
