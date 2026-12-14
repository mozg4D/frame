#pragma once

#include "core/types.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace frame {

class JobSystem {
public:
    explicit JobSystem(u32 workerCount = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    u32 threadCount() const { return static_cast<u32>(workers_.size()) + 1u; }

    // Process-wide shared pool for callers that do not own an explicit JobSystem instance.
    static JobSystem& shared();

    // Runs fn(begin, end) across parallel chunks covering [0, count).
    // Calling thread participates in work to avoid idle waits.
    // Reentrant & contention-safe: nested or concurrent calls execute inline without deadlocking.
    void parallelFor(u32 count, u32 grainSize, const std::function<void(u32, u32)>& fn);

private:
    void workerLoop(u32 workerIndex);

    struct Batch {
        const std::function<void(u32, u32)>* fn = nullptr;
        u32 count = 0;
        u32 grain = 1;
        std::atomic<u32> nextIndex{0};
        std::atomic<u32> activeWorkers{0};
    };

    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable wakeCv_;
    std::condition_variable doneCv_;
    std::atomic<bool> dispatchBusy_{false};
    Batch* currentBatch_ = nullptr;
    u64 batchEpoch_ = 0;
    bool stopping_ = false;
};

} // namespace frame
