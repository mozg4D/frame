// Frame portable CPU performance / memory contracts. C++23, Release (-O2).
// Build and reproduction commands, measured results, and known failures are in
// work/pro-w3e-perf-memory-report.md. No production source instrumentation.
// stdout: one complete JSON object; stderr: progress and failed invariants.
// Exit 0 = all requested checks pass, 1 = contract failure, 2 = invalid CLI.
// CPU instance packing is measured; this executable does NOT submit GPU work.

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "editor/command_bus.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/primitives.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_patch.hpp"
#include "scene/morph_physics.hpp"
#include "scene/scene_store.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <type_traits>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <numeric>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#include <malloc.h>
#endif
#if defined(__linux__)
#include <sys/resource.h>
#include <unistd.h>
#endif

#ifndef W3E_SOURCE_REVISION
#define W3E_SOURCE_REVISION "unspecified"
#endif

// Count allocation traffic in separate, untimed, explicitly enabled probes.
// Counts requested bytes, NOT live heap bytes or allocator RSS. Atomic counters
// include worker threads. No ownership headers or implementation-private access.
namespace w3e_alloc {
std::atomic<bool> enabled{false};
std::atomic<std::uint64_t> calls{0}, bytes{0};
void account(std::size_t n) noexcept {
    if (enabled.load(std::memory_order_relaxed)) {
        calls.fetch_add(1, std::memory_order_relaxed);
        bytes.fetch_add(n, std::memory_order_relaxed);
    }
}
void* allocate(std::size_t n) {
    if (void* p = std::malloc(n ? n : 1)) { account(n); return p; }
    throw std::bad_alloc();
}
void* aligned(std::size_t n, std::size_t alignment) {
    void* p = nullptr;
#if defined(_WIN32)
    p = _aligned_malloc(n ? n : 1, alignment);
#else
    if (posix_memalign(&p, alignment, n ? n : 1) != 0) p = nullptr;
#endif
    if (!p) throw std::bad_alloc();
    account(n);
    return p;
}
void freeAligned(void* p) noexcept {
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
} // namespace w3e_alloc
void* operator new(std::size_t n) { return w3e_alloc::allocate(n); }
void* operator new[](std::size_t n) { return w3e_alloc::allocate(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void* operator new(std::size_t n, std::align_val_t a) { return w3e_alloc::aligned(n, static_cast<std::size_t>(a)); }
void* operator new[](std::size_t n, std::align_val_t a) { return w3e_alloc::aligned(n, static_cast<std::size_t>(a)); }
void operator delete(void* p, std::align_val_t) noexcept { w3e_alloc::freeAligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { w3e_alloc::freeAligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { w3e_alloc::freeAligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { w3e_alloc::freeAligned(p); }

namespace w3e {
using namespace frame;
using SteadyClock = std::chrono::steady_clock;
constexpr std::uint64_t MiB = 1024ull * 1024ull;

template<class F> double timeMs(F&& fn) {
    const auto start = SteadyClock::now();
    fn();
    return std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
}
struct AllocStats { std::uint64_t calls = 0, bytes = 0; };
template<class F> AllocStats profileAlloc(F&& fn) {
    w3e_alloc::calls.store(0); w3e_alloc::bytes.store(0);
    w3e_alloc::enabled.store(true);
    try { fn(); } catch (...) { w3e_alloc::enabled.store(false); throw; }
    w3e_alloc::enabled.store(false);
    return {w3e_alloc::calls.load(), w3e_alloc::bytes.load()};
}
double percentile(std::vector<double> samples, double quantile) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    return samples[static_cast<std::size_t>(quantile * static_cast<double>(samples.size() - 1))];
}
std::uint64_t rssBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<std::uint64_t>(pmc.WorkingSetSize);
    }
#elif defined(__linux__)
    std::ifstream in("/proc/self/statm");
    std::uint64_t virtualPages = 0, residentPages = 0;
    if (in >> virtualPages >> residentPages) return residentPages * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
#endif
    return 0;
}
std::uint64_t peakRssBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<std::uint64_t>(pmc.PeakWorkingSetSize);
    }
#elif defined(__linux__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
    return 0;
}
std::string jsonString(std::string_view s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (ch < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(ch) << std::dec;
            else out << ch;
        }
    }
    out << '"';
    return out.str();
}
struct Metric { std::string name; double value; std::string unit; };
struct Check { std::string name; bool pass; std::string detail; };
struct CaseResult {
    std::string name;
    std::vector<Metric> metrics;
    std::vector<Check> checks;
    void metric(std::string key, double value, std::string unit = "ms") {
        if (!std::isfinite(value)) check("finite_metric_" + key, false, "non-finite metric serialized as null");
        metrics.push_back({std::move(key), value, std::move(unit)});
    }
    void check(std::string key, bool pass, std::string detail = {}) {
        if (!pass) std::cerr << "[FAIL] " << name << ": " << key << " " << detail << '\n';
        checks.push_back({std::move(key), pass, std::move(detail)});
    }
};
struct Reporter {
    // deque keeps agent case references stable across additions.
    std::deque<CaseResult> cases;
    CaseResult& addCase(std::string name) {
        std::cerr << "[RUN] " << name << '\n';
        cases.push_back({std::move(name), {}, {}});
        return cases.back();
    }
    std::size_t failures() const {
        std::size_t n = 0;
        for (const auto& c : cases) for (const auto& check : c.checks) n += !check.pass;
        return n;
    }
    void write(std::string_view suite, double wallMs) const {
        std::size_t checks = 0;
        for (const auto& c : cases) checks += c.checks.size();
        std::cout << std::setprecision(12)
                  << "{\"schema\":\"frame.pro.w3e.perf-memory.v1\",\"source_revision\":" << jsonString(W3E_SOURCE_REVISION)
                  << ",\"suite\":" << jsonString(suite)
                  << ",\"compiler\":" << jsonString(
#if defined(__clang__)
                      "Clang " __clang_version__
#elif defined(__GNUC__)
                      "GCC " __VERSION__
#else
                      "C++23 compiler"
#endif
                     ) << ",\"hardware_concurrency\":" << std::thread::hardware_concurrency()
                  << ",\"job_workers\":1,\"timing_clock\":\"steady_clock\",\"gpu_execution\":false"
                  << ",\"ndebug\":"
#ifdef NDEBUG
                  << "true"
#else
                  << "false"
#endif
                  << ",\"wall_ms\":" << wallMs << ",\"peak_rss_bytes\":" << peakRssBytes()
                  << ",\"checks\":" << checks << ",\"failures\":" << failures() << ",\"cases\":[";
        bool firstCase = true;
        for (const auto& c : cases) {
            if (!firstCase) std::cout << ',';
            firstCase = false;
            std::cout << "{\"name\":" << jsonString(c.name) << ",\"metrics\":[";
            bool first = true;
            for (const auto& m : c.metrics) {
                if (!first) std::cout << ',';
                first = false;
                std::cout << "{\"name\":" << jsonString(m.name) << ",\"value\":";
                if (std::isfinite(m.value)) std::cout << m.value; else std::cout << "null";
                std::cout << ",\"unit\":" << jsonString(m.unit) << '}';
            }
            std::cout << "],\"checks\":[";
            first = true;
            for (const auto& c0 : c.checks) {
                if (!first) std::cout << ',';
                first = false;
                std::cout << "{\"name\":" << jsonString(c0.name) << ",\"pass\":" << (c0.pass ? "true" : "false")
                          << ",\"detail\":" << jsonString(c0.detail) << '}';
            }
            std::cout << "]}";
        }
        std::cout << "]}\n";
    }
};

double matrixError(const Mat4d& a, const Mat4d& b) {
    double e = 0;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(a.m[i]) || !std::isfinite(b.m[i])) return std::numeric_limits<double>::infinity();
        e = std::max(e, std::abs(a.m[i] - b.m[i]));
    }
    return e;
}

// --- Scene scaling: topology/cold costs are separated from warm hierarchy work.
void runScene(Reporter& report) {
    JobSystem jobs(1); // one worker plus the calling thread, independent of host CPU count
    struct Row { u32 n; double create, full, one, hundred, rebase; };
    std::vector<Row> rows;
    for (const u32 n : {10000u, 100000u, 500000u}) {
        auto& result = report.addCase("scene_" + std::to_string(n));
        SceneStore scene;
        const auto initialRss = rssBytes();
        const double reserveMs = timeMs([&] { scene.reserve(n); });
        constexpr u32 branches = 100, groupCount = branches * 3;
        std::array<EntityId, branches> root{}, middle{}, lower{};
        const double createMs = timeMs([&] {
            for (u32 b = 0; b < branches; ++b) {
                EntityCreateDesc d{};
                d.kind = EntityKind::Group;
                d.local = Mat4d::translation({10000.0 + b % 10, 500.0, -10000.0 + b / 10});
                root[b] = scene.createEntity(d);
                d.parent = root[b]; d.local = Mat4d::translation({0.0, 0.125, 0.0});
                d.local.m[4] = 0.125; // retain an affine shear through hierarchy evaluation
                middle[b] = scene.createEntity(d);
                d.parent = middle[b]; d.local = Mat4d::translation({0.0, 0.25, 0.0});
                lower[b] = scene.createEntity(d);
            }
            for (u32 i = groupCount; i < n; ++i) {
                EntityCreateDesc d{};
                d.parent = lower[(i - groupCount) % branches];
                d.meshIndex = 0;
                d.localSphere = {0, 0, 0, 0.1f};
                d.local = Mat4d::translation({double(i % 97) * 0.125 + 0.001,
                                              double(i % 89) * 0.125 + 0.002,
                                              double(i % 83) * 0.125 + 0.003});
                scene.createEntity(d);
            }
        });
        result.check("entity_count", scene.count() == n);
        result.metric("reserve", reserveMs);
        result.metric("create", createMs);
        result.metric("create_including_reserve", reserveMs + createMs);
        result.metric("rss_growth_after_creation", double(rssBytes()) - double(initialRss), "bytes");
        u32 updates = 0;
        const double coldMs = timeMs([&] { updates = scene.evaluateHierarchy(jobs); });
        result.metric("hierarchy_cold", coldMs);
        result.check("cold_updates_all", updates == n);
        bool worldsValid = true;
        for (u32 i = 0; i < n; ++i) {
            const u32 p = scene.parentSlots()[i];
            const Mat4d expected = p == kInvalidU32 ? scene.localTransforms()[i]
                : Mat4d::mulAffine(scene.worldTransforms()[p], scene.localTransforms()[i]);
            worldsValid &= matrixError(scene.worldTransforms()[i], expected) < 1e-10;
        }
        result.check("world_affines_match_parent_times_local", worldsValid);
        std::vector<GpuInstanceData> gpu;
        std::vector<u32> dirty;
        const Vec3d sector{10000.0, 500.0, -10000.0};
        bool full = false;
        result.metric("gpu_initial_pack", timeMs([&] { full = scene.syncGpuInstances(sector, jobs, gpu, dirty); }));
        result.check("gpu_initial_full_count", full && gpu.size() == n && dirty.empty());
        const auto* gpuStorage = gpu.data();
        auto flushGpu = [&] { scene.syncGpuInstances(sector, jobs, gpu, dirty); };

        auto dirtyAll = [&] {
            for (u32 i = 0; i < n; ++i) {
                Mat4d m = scene.localTransforms()[i]; m.m[12] += 0.000001;
                scene.setLocalTransform(scene.entityIds()[i], m);
            }
        };
        std::vector<double> fullSamples;
        bool fullCounts = true;
        for (int sample = 0; sample < 7; ++sample) {
            dirtyAll();
            const double ms = timeMs([&] { updates = scene.evaluateHierarchy(jobs); });
            fullCounts &= updates == n;
            flushGpu();
            if (sample) fullSamples.push_back(ms); // one warm-up, six retained samples
        }
        result.check("full_recompute_updates_all", fullCounts);
        const double fullMedian = percentile(fullSamples, 0.5);
        result.metric("hierarchy_full_median", fullMedian);
        result.metric("hierarchy_full_p95", percentile(fullSamples, 0.95));
        dirtyAll();
        const auto fullAlloc = profileAlloc([&] { scene.evaluateHierarchy(jobs); });
        flushGpu();
        result.metric("warm_full_alloc_calls", double(fullAlloc.calls), "allocations");
        result.metric("warm_full_alloc_bytes", double(fullAlloc.bytes), "bytes");

        std::array<double, 2> sparseMedians{};
        for (std::size_t mode = 0; mode < 2; ++mode) {
            const u32 moved = mode ? 100u : 1u;
            const std::string prefix = mode ? "sparse100" : "sparse1";
            std::vector<double> samples, completedSamples;
            std::vector<u32> selected;
            for (u32 j = 0; j < moved; ++j) selected.push_back(groupCount + j * ((n - groupCount) / moved));
            const Mat4d untouched = scene.worldTransforms().back();
            bool countsOk = true, uploadsOk = true, transformsOk = true;
            auto mutate = [&] {
                for (u32 slot : selected) {
                    Mat4d m = scene.localTransforms()[slot]; m.m[13] += 0.00001;
                    scene.setLocalTransform(scene.entityIds()[slot], m);
                }
            };
            for (int sample = 0; sample < 25; ++sample) {
                double evalMs = 0;
                const double completed = timeMs([&] {
                    mutate();
                    evalMs = timeMs([&] { updates = scene.evaluateHierarchy(jobs); });
                    full = scene.syncGpuInstances(sector, jobs, gpu, dirty);
                });
                countsOk &= updates == moved;
                auto actual = dirty; std::sort(actual.begin(), actual.end());
                uploadsOk &= !full && actual == selected;
                for (u32 slot : selected) {
                    const auto expected = Mat4d::mulAffine(scene.worldTransforms()[scene.parentSlots()[slot]], scene.localTransforms()[slot]);
                    transformsOk &= matrixError(scene.worldTransforms()[slot], expected) < 1e-10;
                }
                if (sample >= 4) { samples.push_back(evalMs); completedSamples.push_back(completed); }
            }
            result.check(prefix + "_updates_exact_dirty_count", countsOk);
            result.check(prefix + "_uploads_exact_dirty_slots", uploadsOk);
            result.check(prefix + "_world_values", transformsOk && matrixError(untouched, scene.worldTransforms().back()) == 0);
            sparseMedians[mode] = percentile(samples, 0.5);
            result.metric(prefix + "_median", sparseMedians[mode]);
            result.metric(prefix + "_p95", percentile(samples, 0.95));
            result.metric(prefix + "_completed_median", percentile(completedSamples, 0.5));
            mutate();
            const auto stats = profileAlloc([&] { scene.evaluateHierarchy(jobs); });
            flushGpu();
            result.metric(prefix + "_alloc_calls", double(stats.calls), "allocations");
            result.metric(prefix + "_alloc_bytes", double(stats.bytes), "bytes");
            result.check(prefix + "_warm_evaluation_no_allocations", stats.calls == 0);
        }

        // An ancestor edit must update precisely its descendants, including shear.
        Mat4d rootLocal = scene.localTransforms()[scene.toDense(root[0])]; rootLocal.m[14] += 0.01;
        scene.setLocalTransform(root[0], rootLocal);
        updates = scene.evaluateHierarchy(jobs);
        const u32 affected = 3 + (n - groupCount + branches - 1) / branches;
        result.check("one_root_updates_exact_subtree", updates == affected,
                     "actual=" + std::to_string(updates) + "; expected=" + std::to_string(affected));
        flushGpu();
        result.check("idle_hierarchy_zero_updates", scene.evaluateHierarchy(jobs) == 0);
        full = scene.syncGpuInstances({sector.x + 127.999, sector.y, sector.z}, jobs, gpu, dirty);
        result.check("inside_128m_zero_upload", !full && dirty.empty() && scene.gpuOrigin().x == sector.x);
        full = scene.syncGpuInstances({sector.x + 128.0, sector.y, sector.z}, jobs, gpu, dirty);
        result.check("exact_128m_zero_upload", !full && dirty.empty() && scene.gpuOrigin().x == sector.x);
        const double firstRebaseMs = timeMs([&] {
            full = scene.syncGpuInstances({sector.x + 128.001, sector.y, sector.z}, jobs, gpu, dirty);
        });
        result.metric("gpu_128m_first_rebase", firstRebaseMs);
        result.check("beyond_128m_full_repack", full && dirty.empty() && gpu.size() == n);
        std::vector<double> rebaseSamples;
        bool everyRebaseFull = true;
        for (u32 repeat = 0; repeat < 14; ++repeat) {
            const Vec3d camera = (repeat & 1u) ? Vec3d{sector.x + 128.001, sector.y, sector.z} : sector;
            const double elapsed = timeMs([&] { full = scene.syncGpuInstances(camera, jobs, gpu, dirty); });
            everyRebaseFull &= full && dirty.empty() && gpu.size() == n;
            if (repeat >= 2) rebaseSamples.push_back(elapsed);
        }
        const double rebaseMs = percentile(rebaseSamples, 0.5);
        result.metric("gpu_128m_rebase", rebaseMs);
        result.metric("gpu_128m_rebase_p95", percentile(rebaseSamples, 0.95));
        result.check("every_forced_rebase_repacks_all_slots", everyRebaseFull);
        result.check("rebase_reuses_instance_storage", gpu.data() == gpuStorage);
        double maxPositionError = 0;
        bool gpuPositionsFinite = true;
        const Vec3d origin = scene.gpuOrigin();
        for (u32 i = 0; i < n; ++i) {
            const auto& g = gpu[i]; const auto p = scene.worldTransforms()[i].translationVec();
            gpuPositionsFinite &= std::isfinite(g.localToGpuOrigin.r0.w) &&
                                  std::isfinite(g.localToGpuOrigin.r1.w) &&
                                  std::isfinite(g.localToGpuOrigin.r2.w);
            maxPositionError = std::max({maxPositionError,
                std::abs(origin.x + g.localToGpuOrigin.r0.w - p.x),
                std::abs(origin.y + g.localToGpuOrigin.r1.w - p.y),
                std::abs(origin.z + g.localToGpuOrigin.r2.w - p.z)});
        }
        result.metric("gpu_max_translation_error", maxPositionError, "m");
        result.check("sub_0_015mm_translation_at_10km", gpuPositionsFinite && maxPositionError < 0.000015);
        const auto rebaseAlloc = profileAlloc([&] { scene.syncGpuInstances(sector, jobs, gpu, dirty); });
        result.metric("rebase_alloc_calls", double(rebaseAlloc.calls), "allocations");
        result.metric("rebase_alloc_bytes", double(rebaseAlloc.bytes), "bytes");
        const auto idleAlloc = profileAlloc([&] { scene.syncGpuInstances(sector, jobs, gpu, dirty); });
        result.check("idle_pack_zero_allocations", idleAlloc.calls == 0 && dirty.empty());
        result.metric("gpu_record_bytes", double(gpu.size() * sizeof(GpuInstanceData)), "bytes");
        result.metric("rss_after_scene", double(rssBytes()), "bytes");
        result.check("creation_budget", reserveMs + createMs < 15000, "<15,000 ms at every size");
        result.check("full_hierarchy_budget", fullMedian < 1000, "median <1,000 ms");
        result.check("sparse_hierarchy_budget", sparseMedians[0] < 100 && sparseMedians[1] < 100, "each median <100 ms");
        result.check("rebase_budget", rebaseMs < 1000, "<1,000 ms");
        rows.push_back({n, reserveMs + createMs, fullMedian, sparseMedians[0], sparseMedians[1], rebaseMs});
    }
    auto& scaling = report.addCase("scene_scaling_contracts");
    // Timing floors absorb clock/scheduler noise; 50x N may grow at most N^0.65
    // for a fixed dirty set. Exact updated counts alone do not prove O(dirty).
    const auto& first = rows.front(); const auto& last = rows.back();
    const double nRatio = double(last.n) / first.n;
    const double maxSparseGrowth = std::pow(nRatio, 0.65);
    const double oneRatio = last.one / std::max(first.one, 0.002);
    const double hundredRatio = last.hundred / std::max(first.hundred, 0.002);
    scaling.metric("entity_count_ratio", nRatio, "ratio");
    scaling.metric("sparse1_growth_ratio", oneRatio, "ratio");
    scaling.metric("sparse100_growth_ratio", hundredRatio, "ratio");
    scaling.metric("allowed_sparse_growth_ratio", maxSparseGrowth, "ratio");
    scaling.metric("sparse1_empirical_exponent", std::log(std::max(oneRatio, 1e-12)) / std::log(nRatio), "exponent");
    scaling.metric("sparse100_empirical_exponent", std::log(std::max(hundredRatio, 1e-12)) / std::log(nRatio), "exponent");
    scaling.check("sparse1_sublinear_in_scene_size", oneRatio <= maxSparseGrowth, "fixed dirty=1; max exponent 0.65, 2 us floor");
    scaling.check("sparse100_sublinear_in_scene_size", hundredRatio <= maxSparseGrowth, "fixed dirty=100; max exponent 0.65, 2 us floor");
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const double growth = double(rows[i].n) / rows[i - 1].n;
        scaling.check("creation_not_quadratic_" + std::to_string(rows[i].n),
            rows[i].create < std::max(rows[i - 1].create, 0.1) * std::pow(growth, 1.65), "adjacent-size exponent <=1.65");
    }
}

void runClonerBackgroundScaling(Reporter& report) {
    JobSystem jobs(1);
    std::array<double, 3> medians{};
    std::size_t row = 0;
    for (u32 n : {1000u, 4000u, 16000u}) {
        auto& r = report.addCase("cloner_background_" + std::to_string(n));
        SceneStore scene;
        scene.reserve(n + 2);
        EntityCreateDesc d{};
        d.kind = EntityKind::Group;
        for (u32 i = 0; i < n; ++i) scene.createEntity(d);
        d.kind = EntityKind::Cloner;
        d.clonerParams.countX = 100;
        d.clonerParams.countY = 1;
        d.clonerParams.countZ = n / 100;
        const auto cloner = scene.createEntity(d);
        d = {}; d.parent = cloner; d.meshIndex = 0;
        scene.createEntity(d);
        scene.evaluateHierarchy(jobs);
        std::vector<EvaluatedOccurrence> occurrences;
        scene.collectEvaluatedOccurrences(occurrences, false); // warm-up / output reserve
        std::vector<double> samples;
        bool counts = occurrences.size() == n;
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            samples.push_back(timeMs([&] { scene.collectEvaluatedOccurrences(occurrences, false); }));
            counts &= occurrences.size() == n;
        }
        medians[row++] = percentile(samples, 0.5);
        r.metric("unrelated_authored_groups", n, "count");
        r.metric("generated_occurrences", occurrences.size(), "count");
        r.metric("warm_collect_median", medians[row - 1]);
        r.check("unrelated_groups_do_not_change_cloner_output_count", counts);
        r.check("collection_budget", medians[row - 1] < 5000, "median <5s");
    }
    auto& r = report.addCase("cloner_background_scaling_contract");
    const double ratio = medians[2] / std::max(medians[0], 0.002);
    r.metric("authored_and_generated_size_ratio", 16, "ratio");
    r.metric("time_growth_ratio", ratio, "ratio");
    r.metric("empirical_exponent", std::log(std::max(ratio, 1e-12)) / std::log(16.0), "exponent");
    r.check("cloner_plus_scene_growth_below_quadratic", medians[2] <= std::pow(16.0, 1.65) * medians[0] + 0.5,
        "Both authored background and copy count grow 16x; N^1.65 + 0.5 ms ceiling");
}

// --- Shared-geometry Cloner occurrences and all eight XYZ reflection parities.
void runInstances(Reporter& report) {
    JobSystem jobs(1);
    for (u32 count : {50000u, 100000u}) {
        auto& r = report.addCase("cloner_" + std::to_string(count));
        SceneStore scene;
        EntityCreateDesc d{}; d.kind = EntityKind::Cloner;
        d.clonerParams.mode = ClonerMode::Grid;
        d.clonerParams.countX = 100; d.clonerParams.countZ = 100; d.clonerParams.countY = count / 10000;
        d.clonerParams.spacing = {0.01, 0.01, 0.01};
        const auto cloner = scene.createEntity(d);
        d = {}; d.parent = cloner; d.meshIndex = 0;
        d.local = Mat4d::translation({2, 3, 4});
        d.pivot = Mat4d::translation({0.2, 0.3, 0.4});
        const auto source = scene.createEntity(d);
        scene.evaluateHierarchy(jobs);
        const auto expectedGrid = [count](std::size_t i) {
            return Mat4d::translation({(double(i % 100) - 49.5) * 0.01 - 0.2,
                (double(i / 10000) - 0.5 * (double(count / 10000) - 1)) * 0.01 - 0.3,
                (double((i / 100) % 100) - 49.5) * 0.01 - 0.4});
        };
        std::vector<EvaluatedOccurrence> occ;
        const double collectMs = timeMs([&] { scene.collectEvaluatedOccurrences(occ, false); });
        r.metric("cold_collect", collectMs);
        r.check("exact_occurrence_count", occ.size() == count);
        bool shared = true, finite = true, placements = true;
        for (std::size_t i = 0; i < occ.size(); ++i) {
            const auto& o = occ[i];
            shared &= o.meshIndex == 0 && o.sourceId == source && o.ownerId == cloner;
            finite &= matrixError(o.world, o.world) == 0 && std::abs(o.world.determinant3x3() - 1) < 1e-12;
            placements &= matrixError(o.world, expectedGrid(i)) < 1e-12;
        }
        r.check("all_occurrences_share_geometry", shared && scene.count() == 2);
        r.check("finite_rigid_placement", finite);
        r.check("every_grid_placement_and_source_pivot", placements);
        std::vector<double> samples;
        for (int i = 0; i < 5; ++i) samples.push_back(timeMs([&] { scene.collectEvaluatedOccurrences(occ, false); }));
        r.metric("warm_collect_median", percentile(samples, 0.5));
        const auto allocations = profileAlloc([&] { scene.collectEvaluatedOccurrences(occ, false); });
        r.metric("warm_collect_alloc_calls", double(allocations.calls), "allocations");
        r.metric("warm_collect_alloc_bytes", double(allocations.bytes), "bytes");
        r.metric("occurrence_live_bytes", double(occ.size() * sizeof(EvaluatedOccurrence)), "bytes");
        std::vector<GpuInstanceData> gpu; std::vector<u32> dirty;
        bool full = false;
        r.metric("gpu_pack", timeMs([&] { full = scene.syncGpuInstances({0, 0, 0}, jobs, gpu, dirty); }));
        r.check("gpu_exact_occurrences", full && gpu.size() == count);
        const auto* storage = gpu.data();
        full = scene.syncGpuInstances({1, 0, 0}, jobs, gpu, dirty);
        r.check("idle_camera_zero_upload", !full && dirty.empty() && gpu.data() == storage);
        r.check("cloner_budget", collectMs < 10000 && percentile(samples, 0.5) < 5000, "cold <10s; warm median <5s");

        // Reflection of a complete dense cloner stresses recursive occurrence
        // expansion: 400k / 800k outputs but still three authored entities.
        d = {}; d.kind = EntityKind::Symmetry;
        d.symmetryParams.axisX = d.symmetryParams.axisY = d.symmetryParams.axisZ = true;
        const auto sym = scene.createEntity(d);
        const bool reparented = scene.reparentEntity(cloner, sym, true, false);
        scene.evaluateHierarchy(jobs);
        const double symmetryMs = timeMs([&] { scene.collectEvaluatedOccurrences(occ, false); });
        r.metric("xyz_symmetry_collect", symmetryMs);
        r.metric("xyz_symmetry_occurrences", double(occ.size()), "occurrences");
        r.check("xyz_eightfold_expansion", reparented && occ.size() == 8ull * count && scene.count() == 3);
        std::array<std::size_t, 8> masks{};
        bool parity = true;
        for (std::size_t i = 0; i < occ.size(); ++i) {
            const auto& o = occ[i];
            const unsigned mask = (o.world.m[0] < 0 ? 1u : 0u) | (o.world.m[5] < 0 ? 2u : 0u) | (o.world.m[10] < 0 ? 4u : 0u);
            ++masks[mask];
            const unsigned bits = (mask & 1u) + ((mask >> 1u) & 1u) + ((mask >> 2u) & 1u);
            parity &= matrixError(o.world, o.world) == 0 &&
                std::abs(o.world.determinant3x3() - ((bits & 1u) ? -1.0 : 1.0)) < 1e-12 &&
                o.meshIndex == 0 && o.sourceId == source && o.isSymmetryOccurrence && o.symmetrySourceId == cloner;
            const Mat4d mirror = Mat4d::scale({(mask & 1u) ? -1.0 : 1.0,
                (mask & 2u) ? -1.0 : 1.0, (mask & 4u) ? -1.0 : 1.0});
            parity &= matrixError(o.world, Mat4d::mulAffine(mirror, expectedGrid(i % count))) < 1e-12;
        }
        for (auto maskCount : masks) parity &= maskCount == count;
        r.check("xyz_parities_and_source_ownership", parity);
        r.check("xyz_symmetry_budget", symmetryMs < 20000, "<20s for up to 800k occurrences");
        r.metric("xyz_occurrence_live_bytes", double(occ.size() * sizeof(EvaluatedOccurrence)), "bytes");
    }
    runClonerBackgroundScaling(report);
}

// Heavy geometry benchmarks.
// Every timed operation uses the real portable CPU implementation; validation is
// outside the timed interval. No DX12/GPU timing is implied by *GpuTopo names.

bool geoFinite(Vec3f p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

bool geoMeshValid(const CanonicalMesh& mesh) {
    if (mesh.positions.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) return false;
    for (const auto& p : mesh.positions) if (!geoFinite(p)) return false;
    for (const auto& p : mesh.normals) if (!geoFinite(p)) return false;
    for (const auto& uv : mesh.uvs) if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    for (u32 i : mesh.indices) if (i >= mesh.positions.size()) return false;
    return geoFinite(mesh.bounds.min) && geoFinite(mesh.bounds.max) &&
        std::isfinite(mesh.sphere.r) && mesh.sphere.r > 0;
}

// Independent exact-coordinate topology oracle; no production welding tolerance.
struct GeoTopologyStats {
    size_t vertices = 0, edges = 0, boundaryEdges = 0, nonmanifoldEdges = 0;
    size_t degenerateFaces = 0, zeroAreaFaces = 0, windingDefectEdges = 0;
    long long euler = 0;
};

GeoTopologyStats geoTopologyStats(const CanonicalMesh& mesh) {
    GeoTopologyStats stats;
    if (!geoMeshValid(mesh)) return stats;
    std::vector<u32> remap(mesh.positions.size());
    std::map<std::array<f32, 3>, u32> exactPositions;
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        const auto& p = mesh.positions[i];
        // All coordinates were checked finite. Numeric Float32 equality merges
        // ordinary shading aliases and +/-0 only. No epsilon, quantization,
        // coordinate rounding, or call to LogicalMeshTopology is involved.
        auto [it, inserted] = exactPositions.emplace(std::array<f32, 3>{p.x, p.y, p.z},
                                                      static_cast<u32>(exactPositions.size()));
        (void)inserted;
        remap[i] = it->second;
    }
    struct Incidence { unsigned count = 0; int balance = 0; };
    std::map<u64, Incidence> exactEdges;
    std::vector<bool> referenced(exactPositions.size());
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const std::array<u32, 3> face{remap[mesh.indices[i]], remap[mesh.indices[i + 1]], remap[mesh.indices[i + 2]]};
        const auto pa = mesh.positions[mesh.indices[i]], pb = mesh.positions[mesh.indices[i + 1]],
                   pc = mesh.positions[mesh.indices[i + 2]];
        const Vec3d a{pa.x, pa.y, pa.z}, b{pb.x, pb.y, pb.z}, c{pc.x, pc.y, pc.z};
        const auto areaVector = cross(b - a, c - a);
        const bool zeroArea = dot(areaVector, areaVector) == 0;
        const bool repeatedCorner = face[0] == face[1] || face[1] == face[2] || face[2] == face[0];
        stats.zeroAreaFaces += zeroArea;
        stats.degenerateFaces += repeatedCorner || zeroArea;
        for (size_t j = 0; j < 3; ++j) {
            const u32 u = face[j], v = face[(j + 1) % 3];
            referenced[u] = true;
            if (u == v) continue;
            auto& incidence = exactEdges[(static_cast<u64>(std::min(u, v)) << 32) | std::max(u, v)];
            ++incidence.count;
            incidence.balance += u < v ? 1 : -1;
        }
    }
    // Ignore any unreferenced storage slots when computing Euler characteristic.
    stats.vertices = std::count(referenced.begin(), referenced.end(), true);
    stats.edges = exactEdges.size();
    for (const auto& [key, incidence] : exactEdges) {
        (void)key;
        stats.boundaryEdges += incidence.count == 1;
        stats.nonmanifoldEdges += incidence.count > 2;
        stats.windingDefectEdges += incidence.balance != 0;
    }
    stats.euler = static_cast<long long>(stats.vertices) - static_cast<long long>(stats.edges) +
                  static_cast<long long>(mesh.indices.size() / 3);
    return stats;
}

size_t geoMeshCapacityBytes(const CanonicalMesh& m) {
    return m.positions.capacity() * sizeof(Vec3f) + m.normals.capacity() * sizeof(Vec3f) +
        m.uvs.capacity() * sizeof(Vec2f) + m.indices.capacity() * sizeof(u32) +
        m.vertexEdgeFlags.capacity() * sizeof(u32) + m.vertexSoftWeights.capacity() * sizeof(f32) +
        m.triEdgeFlags.capacity() * sizeof(u8) + m.triCurvatureMask.capacity() * sizeof(u8) +
        m.triCellIds.capacity() * sizeof(u32) + m.triMaterialIds.capacity() * sizeof(u16) +
        m.materialPalette.capacity() * sizeof(u32);
}

// Analytic unit sphere with shared pole vertices and a closed seam, isolating
// retopology from primitive tessellator/pole-welding behavior. Counts are exactly
// 2*u*(v-1) triangles: 24,320 and 48,768 in the two measured fixtures.
CanonicalMesh geoClosedSphere(u32 u, u32 v) {
    CanonicalMesh mesh;
    mesh.name = "Perf closed sphere";
    mesh.positions.reserve(2 + static_cast<size_t>(u) * (v - 1));
    mesh.indices.reserve(static_cast<size_t>(6) * u * (v - 1));
    mesh.positions.push_back({0, 1, 0});
    for (u32 j = 1; j < v; ++j) {
        const double phi = kPiD * static_cast<double>(j) / v;
        for (u32 i = 0; i < u; ++i) {
            const double theta = 2 * kPiD * static_cast<double>(i) / u;
            mesh.positions.push_back({static_cast<f32>(std::sin(phi) * std::cos(theta)),
                static_cast<f32>(std::cos(phi)), static_cast<f32>(std::sin(phi) * std::sin(theta))});
        }
    }
    const u32 south = static_cast<u32>(mesh.positions.size());
    mesh.positions.push_back({0, -1, 0});
    const auto vertex = [u](u32 j, u32 i) { return 1 + (j - 1) * u + i % u; };
    for (u32 i = 0; i < u; ++i) {
        mesh.indices.insert(mesh.indices.end(), {0, vertex(1, i + 1), vertex(1, i)});
        for (u32 j = 1; j + 1 < v; ++j) {
            const u32 a = vertex(j, i), b = vertex(j, i + 1), c = vertex(j + 1, i), d = vertex(j + 1, i + 1);
            mesh.indices.insert(mesh.indices.end(), {a, b, c, b, d, c});
        }
        mesh.indices.insert(mesh.indices.end(), {vertex(v - 1, i), vertex(v - 1, i + 1), south});
    }
    mesh.computeSmoothNormals();
    mesh.recomputeBounds();
    return mesh;
}

double geoMaxSphereRadiusError(const CanonicalMesh& mesh) {
    double error = 0;
    for (const auto& p : mesh.positions) {
        const double r = std::sqrt(static_cast<double>(p.x) * p.x + static_cast<double>(p.y) * p.y +
                                   static_cast<double>(p.z) * p.z);
        if (!std::isfinite(r)) return std::numeric_limits<double>::infinity();
        error = std::max(error, std::abs(r - 1));
    }
    return error;
}

void runBooleanChain(Reporter& report) {
    auto& result = report.addCase("geometry.boolean_chain_30");
    const auto cube = primitives::makeCube(1, 1, 1);
    CanonicalMesh current = cube;
    double totalMs = 0, maxMs = 0, maximumVolumeRelativeError = 0;
    size_t maxTriangles = 0, maxBoundaryEdges = 0, maxNonmanifoldEdges = 0;
    unsigned completed = 0;
    bool valid = true, allWithinBudget = true;
    // A genuinely overlapping coplanar Union chain, never the disjoint fast path.
    // Each step extends a unit-section beam by 0.25; exact volume is 1+0.25*n.
    // The previous output is the next operand: no resets or hidden decimation.
    for (unsigned step = 1; step <= 30; ++step) {
        CanonicalMesh next;
        bool ok = false;
        const double ms = timeMs([&] {
            ok = cad::computeMeshBoolean({&current, Mat4d::identity(), 0, &cube,
                Mat4d::translation({step * 0.25, 0, 0}), 1, cad::BooleanOp::Union}, next);
        });
        totalMs += ms;
        maxMs = std::max(maxMs, ms);
        result.metric("step_" + std::to_string(step), ms);
        allWithinBudget = allWithinBudget && ms <= 5000;
        if (!ok || !geoMeshValid(next)) {
            result.check("step_" + std::to_string(step) + "_valid", false, "Boolean returned false or invalid/empty geometry");
            valid = false;
            break;
        }
        ++completed;
        const double expected = 1 + step * 0.25;
        const double volume = cad::computeSignedMeshVolume(next);
        maximumVolumeRelativeError = std::max(maximumVolumeRelativeError, std::abs(volume - expected) / expected);
        const auto topology = geoTopologyStats(next);
        maxBoundaryEdges = std::max(maxBoundaryEdges, topology.boundaryEdges);
        maxNonmanifoldEdges = std::max(maxNonmanifoldEdges, topology.nonmanifoldEdges);
        valid = valid && topology.degenerateFaces == 0;
        maxTriangles = std::max(maxTriangles, next.indices.size() / 3);
        current = std::move(next);
        // A regression guard, not a production quota. Do not feed exponential
        // output growth back indefinitely; incomplete 30-step execution FAILS.
        if (maxTriangles > 200000 || totalMs > 30000) break;
    }
    result.metric("completed_operations", completed, "count");
    result.metric("total", totalMs);
    result.metric("max_step", maxMs);
    result.metric("final_triangles", current.indices.size() / 3, "count");
    result.metric("max_triangles", maxTriangles, "count");
    result.metric("max_boundary_edges", maxBoundaryEdges, "count");
    result.metric("max_nonmanifold_edges", maxNonmanifoldEdges, "count");
    result.metric("max_volume_relative_error", maximumVolumeRelativeError, "ratio");
    result.metric("final_mesh_capacity", geoMeshCapacityBytes(current), "bytes");
    result.check("all_30_completed", completed == 30);
    result.check("all_outputs_valid", valid);
    result.check("analytic_volume_at_every_step", maximumVolumeRelativeError <= 0.01,
                 "Each union must preserve unit cross-section and add exactly 0.25 volume; 1% numeric tolerance");
    result.check("no_open_or_nonmanifold_edges", maxBoundaryEdges == 0 && maxNonmanifoldEdges == 0);
    result.check("bounded_triangle_growth", maxTriangles <= 200000);
    result.check("per_operation_budget_5s", allWithinBudget);
    result.check("chain_budget_30s", totalMs <= 30000);
}

void runUniteStress(Reporter& report) {
    auto& result = report.addCase("geometry.unite_quality");
    const auto sphere = geoClosedSphere(48, 32);
    const std::array<cad::UniteOperand, 2> operands{{
        {&sphere, Mat4d::identity(), 0}, {&sphere, Mat4d::translation({0.7, 0, 0}), 1}}};
    cad::UniteParams params;
    params.resolution = 64;
    params.smoothingMm = 0;
    params.fast = false; // Real Hermite QEF path; spheres bypass rectilinear shortcut.
    params.optimize = 0;
    CanonicalMesh united;
    bool ok = false;
    const double ms = timeMs([&] { ok = cad::computeMeshUnite(operands, params, united); });
    result.metric("quality_unite", ms);
    result.metric("resolution", params.resolution, "cells");
    result.metric("input_triangles", sphere.indices.size() / 3 * operands.size(), "count");
    result.metric("output_triangles", united.indices.size() / 3, "count");
    result.metric("output_mesh_capacity", geoMeshCapacityBytes(united), "bytes");
    const bool valid = ok && geoMeshValid(united);
    result.check("valid_output", valid);
    result.check("budget_30s", ms <= 30000);
    if (!valid) return;
    const auto topology = geoTopologyStats(united);
    const double expected = 8 * kPiD / 3 - kPiD * (4 + 0.7) * (2 - 0.7) * (2 - 0.7) / 12;
    const double volumeError = std::abs(cad::computeSignedMeshVolume(united) - expected) / expected;
    result.metric("volume_relative_error", volumeError, "ratio");
    result.metric("boundary_edges", topology.boundaryEdges, "count");
    result.metric("nonmanifold_edges", topology.nonmanifoldEdges, "count");
    result.metric("zero_area_faces", topology.zeroAreaFaces, "count");
    result.metric("winding_defect_edges", topology.windingDefectEdges, "count");
    result.metric("euler_characteristic", topology.euler, "count");
    result.check("union_analytic_volume", volumeError <= 0.05, "64-cell sampled sphere union within 5% analytic volume");
    result.check("closed_genus_zero_surface", topology.boundaryEdges == 0 && topology.nonmanifoldEdges == 0 &&
        topology.degenerateFaces == 0 && topology.windingDefectEdges == 0 && topology.euler == 2);
}

void runRetopologyStress(Reporter& report) {
    std::vector<std::array<double, 3>> scalingRows;
    for (const auto& [u, v] : std::array<std::pair<u32, u32>, 2>{{{128, 96}, {192, 128}}}) {
        const auto sphere = geoClosedSphere(u, v);
        const size_t inputTriangles = sphere.indices.size() / 3;
        const auto inputTopology = geoTopologyStats(sphere);
        const double referenceVolume = cad::computeSignedMeshVolume(sphere);
        double qemMs = 0, isotropicMs = 0;
        {
            auto& result = report.addCase("geometry.qem_" + std::to_string(inputTriangles));
            result.check("input_20k_to_50k_closed_sphere", inputTriangles >= 20000 && inputTriangles <= 50000 &&
                inputTopology.boundaryEdges == 0 && inputTopology.nonmanifoldEdges == 0 && inputTopology.euler == 2);
            cad::RetopoParams params;
            params.targetTriangles = static_cast<u32>(inputTriangles / 2);
            params.curvatureWeight = 2;
            params.maxDeviation = 0; // Default QEM path; empirical shape checks below.
            params.smoothIterations = 0;
            CanonicalMesh simplified;
            bool ok = true;
            std::vector<double> timings;
            for (unsigned repeat = 0; repeat < 4; ++repeat) {
                bool completed = false;
                const double elapsed = timeMs([&] { completed = cad::retopologizeQem(sphere, params, simplified); });
                ok &= completed;
                if (repeat == 0) result.metric("qem_cold", elapsed);
                else timings.push_back(elapsed);
            }
            const double ms = percentile(timings, 0.5);
            qemMs = ms;
            result.metric("qem", ms);
            result.metric("timed_repeats_after_warmup", timings.size(), "count");
            result.metric("input_triangles", inputTriangles, "count");
            result.metric("output_triangles", simplified.indices.size() / 3, "count");
            result.metric("output_mesh_capacity", geoMeshCapacityBytes(simplified), "bytes");
            const bool valid = ok && geoMeshValid(simplified);
            result.check("valid_output", valid);
            result.check("budget_30s", ms <= 30000);
            if (valid) {
                const auto topology = geoTopologyStats(simplified);
                const double volumeError = std::abs(cad::computeSignedMeshVolume(simplified) / referenceVolume - 1);
                const double radiusError = geoMaxSphereRadiusError(simplified);
                result.metric("volume_relative_error", volumeError, "ratio");
                result.metric("max_radius_error", radiusError, "scene_units");
                result.metric("boundary_edges", topology.boundaryEdges, "count");
                result.metric("nonmanifold_edges", topology.nonmanifoldEdges, "count");
                result.check("half_triangle_target", simplified.indices.size() / 3 <= params.targetTriangles + 2 &&
                    simplified.indices.size() / 3 >= params.targetTriangles - 2);
                result.check("volume_and_silhouette_retained", volumeError < 0.02 && radiusError < 0.02);
                result.check("closed_genus_zero_surface", topology.boundaryEdges == 0 && topology.nonmanifoldEdges == 0 &&
                    topology.degenerateFaces == 0 && topology.windingDefectEdges == 0 && topology.euler == 2);
            }
            const auto allocations = profileAlloc([&] { ok = cad::retopologizeQem(sphere, params, simplified); });
            result.metric("qem_alloc_calls", double(allocations.calls), "allocations");
            result.metric("qem_alloc_bytes", double(allocations.bytes), "bytes");
            result.check("allocation_probe_succeeded", ok);
        }
        {
            auto& result = report.addCase("geometry.isotropic_" + std::to_string(inputTriangles));
            CanonicalMesh remeshed;
            bool ok = true;
            std::vector<double> timings;
            for (unsigned repeat = 0; repeat < 4; ++repeat) {
                bool completed = false;
                const double elapsed = timeMs([&] { completed = cad::isotropicRemesh(sphere, 0, 2, true, remeshed); });
                ok &= completed;
                if (repeat == 0) result.metric("isotropic_cold", elapsed);
                else timings.push_back(elapsed);
            }
            const double ms = percentile(timings, 0.5);
            isotropicMs = ms;
            result.metric("isotropic_remesh", ms);
            result.metric("timed_repeats_after_warmup", timings.size(), "count");
            result.metric("iterations", 2, "count");
            result.metric("input_triangles", inputTriangles, "count");
            result.metric("output_triangles", remeshed.indices.size() / 3, "count");
            result.metric("output_mesh_capacity", geoMeshCapacityBytes(remeshed), "bytes");
            const bool valid = ok && geoMeshValid(remeshed);
            result.check("valid_output", valid);
            result.check("budget_30s", ms <= 30000);
            if (valid) {
                const auto topology = geoTopologyStats(remeshed);
                const double volumeError = std::abs(cad::computeSignedMeshVolume(remeshed) / referenceVolume - 1);
                const double radiusError = geoMaxSphereRadiusError(remeshed);
                result.metric("volume_relative_error", volumeError, "ratio");
                result.metric("max_radius_error", radiusError, "scene_units");
                result.metric("boundary_edges", topology.boundaryEdges, "count");
                result.metric("nonmanifold_edges", topology.nonmanifoldEdges, "count");
                result.check("two_iteration_growth_bound", remeshed.indices.size() / 3 <= inputTriangles * 16);
                result.check("volume_and_silhouette_retained", volumeError < 0.02 && radiusError < 0.003);
                result.check("closed_genus_zero_surface", topology.boundaryEdges == 0 && topology.nonmanifoldEdges == 0 &&
                    topology.degenerateFaces == 0 && topology.windingDefectEdges == 0 && topology.euler == 2);
            }
            const auto allocations = profileAlloc([&] { ok = cad::isotropicRemesh(sphere, 0, 2, true, remeshed); });
            result.metric("isotropic_alloc_calls", double(allocations.calls), "allocations");
            result.metric("isotropic_alloc_bytes", double(allocations.bytes), "bytes");
            result.check("allocation_probe_succeeded", ok);
        }
        scalingRows.push_back({double(inputTriangles), qemMs, isotropicMs});
    }
    auto& scaling = report.addCase("geometry.retopology_scaling");
    const double inputGrowth = scalingRows[1][0] / scalingRows[0][0];
    for (std::size_t column = 1; column < 3; ++column) {
        const std::string name = column == 1 ? "qem" : "isotropic";
        const double ratio = scalingRows[1][column] / std::max(scalingRows[0][column], 1.0);
        scaling.metric(name + "_growth_ratio", ratio, "ratio");
        scaling.metric(name + "_empirical_exponent", std::log(std::max(ratio, 1e-12)) / std::log(inputGrowth), "exponent");
        // Two sizes cannot establish a complexity class. This broad regression
        // gate catches a pronounced quadratic trend; source analysis is separate.
        scaling.check(name + "_scaling_budget", scalingRows[1][column] <=
            std::pow(inputGrowth, 1.85) * scalingRows[0][column] + 2.0,
            "24,320 -> 48,768 triangles; three-sample medians; N^1.85 + 2 ms ceiling, not asymptotic proof");
    }
}

bool geoQuadTopologyValid(const cad::QuadPatchGpuTopo& topo) {
    const size_t n = topo.posScale.size();
    if (n == 0 || topo.nrmLock.size() != n || topo.origPos.size() != n || topo.vertTopo.size() != n ||
        topo.vertHard.size() != n || topo.vertIncCount.size() != n || topo.faceLoops.empty()) return false;
    for (size_t i = 0; i < n; ++i) {
        const auto& t = topo.vertTopo[i];
        const auto& h = topo.vertHard[i];
        if (static_cast<size_t>(t.adjStart) + t.adjCount > topo.adjData.size() ||
            static_cast<size_t>(t.diagStart) + t.diagCount > topo.diagData.size() ||
            static_cast<size_t>(h.incStart) + topo.vertIncCount[i] > topo.incSegData.size()) return false;
        const auto& p = topo.posScale[i];
        if (!geoFinite({p.x, p.y, p.z}) || !std::isfinite(p.w) || p.w <= 0) return false;
        if (h.lockType > 2 || (h.lockType == 1 && (h.hardNb0 >= n || h.hardNb1 >= n))) return false;
    }
    for (u32 id : topo.adjData) if (id >= n) return false;
    for (u32 id : topo.diagData) if (id >= n) return false;
    for (u32 id : topo.incSegData) if ((id >> 1) >= topo.segs.size()) return false;
    for (const auto& s : topo.segs) if (s.a >= n || s.b >= n || s.a == s.b) return false;
    std::vector<unsigned> incident(topo.segs.size());
    std::vector<int> orientation(topo.segs.size());
    for (const auto& loop : topo.faceLoops) {
        if (loop.size() != 4) return false;
        for (size_t i = 0; i < loop.size(); ++i) {
            const auto& a = loop[i];
            const auto& b = loop[(i + 1) % loop.size()];
            if (a.segIdx >= topo.segs.size() || b.segIdx >= topo.segs.size()) return false;
            const auto& sa = topo.segs[a.segIdx];
            const auto& sb = topo.segs[b.segIdx];
            if ((a.rev ? sa.a : sa.b) != (b.rev ? sb.b : sb.a)) return false;
            ++incident[a.segIdx];
            orientation[a.segIdx] += a.rev ? -1 : 1;
        }
    }
    for (size_t i = 0; i < incident.size(); ++i) if (incident[i] != 2 || orientation[i] != 0) return false;
    return true;
}

void runQuadPatchStress(Reporter& report) {
    auto& result = report.addCase("geometry.quadpatch_cpu");
    const auto sphere = geoClosedSphere(128, 96);
    cad::QuadPatchGpuBvh bvh;
    cad::QuadPatchGpuTopo topo;
    cad::QuadSplinePatchParams params;
    params.targetCells = 2048;
    params.organicMode = true;
    std::string error;
    bool ok = false;
    const double bvhMs = timeMs([&] { ok = cad::buildQuadPatchGpuBvh(sphere, bvh, &error); });
    result.metric("build_bvh", bvhMs);
    result.metric("input_triangles", sphere.indices.size() / 3, "count");
    result.check("bvh_built", ok, error);
    result.check("bvh_budget_5s", bvhMs <= 5000);
    if (!ok) return;
    result.check("bvh_counts", bvh.origTris == sphere.indices.size() / 3 && bvh.tris.size() == bvh.origTris &&
        !bvh.nodes.empty() && bvh.nodes.size() <= bvh.tris.size() * 2);
    const double topologyMs = timeMs([&] { ok = cad::buildQuadPatchGpuTopo(sphere, bvh, params, topo, nullptr, &error); });
    result.metric("build_topology", topologyMs);
    result.metric("target_cells", params.targetCells, "count");
    result.metric("output_cells", topo.faceLoops.size(), "count");
    result.metric("output_vertices", topo.posScale.size(), "count");
    result.metric("output_segments", topo.segs.size(), "count");
    result.metric("relax_iterations", topo.relaxIters, "count");
    result.metric("worker_threads", 1, "count");
    result.check("topology_built", ok, error);
    result.check("topology_budget_30s", topologyMs <= 30000);
    if (!ok) return;
    const bool topologyValid = geoQuadTopologyValid(topo);
    result.check("pure_quad_closed_topology_and_csr_ranges", topologyValid);
    result.check("bounded_target_cells", topo.faceLoops.size() >= params.targetCells / 4 &&
        topo.faceLoops.size() <= params.targetCells * 4);
    if (!topologyValid) return; // Do not invoke the solver on invalid adjacency.
    std::vector<Vec4f> positions, handles;
    const double solveMs = timeMs([&] { cad::solveQuadPatchCpu(bvh, topo, nullptr, positions, handles); });
    result.metric("cpu_relax_and_fit", solveMs);
    result.check("solve_budget_10s", solveMs <= 10000);
    const bool sizesOk = positions.size() == topo.posScale.size() && handles.size() == topo.segs.size() * 2;
    result.check("solver_buffer_lengths", sizesOk);
    if (!sizesOk) return;
    bool finite = true, pinnedUnchanged = true;
    double maximumRadiusError = 0;
    for (size_t i = 0; i < positions.size(); ++i) {
        const auto& p = positions[i];
        finite = finite && geoFinite({p.x, p.y, p.z}) && std::isfinite(p.w);
        const Vec3d world{p.x * topo.normScale + topo.normCenter.x, p.y * topo.normScale + topo.normCenter.y,
                          p.z * topo.normScale + topo.normCenter.z};
        maximumRadiusError = std::max(maximumRadiusError, std::abs(length(world) - 1));
        if (topo.vertHard[i].lockType == 2) {
            const auto& original = topo.posScale[i];
            pinnedUnchanged = pinnedUnchanged && p.x == original.x && p.y == original.y && p.z == original.z;
        }
    }
    for (const auto& h : handles) finite = finite && geoFinite({h.x, h.y, h.z}) && std::isfinite(h.w);
    result.metric("max_fitted_radius_error", maximumRadiusError, "scene_units");
    result.check("finite_solver_output", finite);
    result.check("pinned_vertices_unchanged", pinnedUnchanged);
    result.check("fit_stays_on_reference_sphere", maximumRadiusError < 0.03);
    SplineCageData cage;
    const double assemblyMs = timeMs([&] { ok = cad::assembleQuadSplinePatch(topo, positions, handles, cage); });
    result.metric("assemble_cage", assemblyMs);
    result.check("assembled_canonical_cage", ok && cage.vertices.size() == positions.size() &&
        cage.segments.size() == topo.segs.size() && cage.sourceCells.size() == topo.faceLoops.size());
    result.check("assembly_budget_5s", assemblyMs <= 5000);
}

void runGeometry(Reporter& report) {
    runBooleanChain(report);
    runUniteStress(report);
    runRetopologyStress(report);
    runQuadPatchStress(report);
}


// Curved shared-control patch and pinned-sheet XPBD fixtures.

static SplineCageData stressPatchGrid(u32 columns, u32 rows, double pitch = 0.1) {
    SplineCageData cage;
    const u32 width = columns + 1;
    cage.vertices.reserve(size_t(width) * (rows + 1));
    cage.segments.reserve(size_t(columns) * (rows + 1) + size_t(width) * rows);
    cage.sourceCells.reserve(size_t(columns) * rows);
    auto height = [](double x, double z) { return 0.08 * std::sin(0.7 * x) * std::cos(0.6 * z); };
    auto dx = [](double x, double z) { return 0.056 * std::cos(0.7 * x) * std::cos(0.6 * z); };
    auto dz = [](double x, double z) { return -0.048 * std::sin(0.7 * x) * std::sin(0.6 * z); };
    for (u32 z = 0; z <= rows; ++z) {
        for (u32 x = 0; x <= columns; ++x) {
            const double px = x * pitch, pz = z * pitch;
            cage.vertices.push_back({"v" + std::to_string(cage.vertices.size()), {px, height(px, pz), pz}});
        }
    }
    std::vector<u32> horizontal(size_t(columns) * (rows + 1));
    std::vector<u32> vertical(size_t(width) * rows);
    for (u32 z = 0; z <= rows; ++z) {
        for (u32 x = 0; x < columns; ++x) {
            const u32 a = z * width + x, b = a + 1;
            horizontal[size_t(z) * columns + x] = static_cast<u32>(cage.segments.size());
            const auto pa = cage.vertices[a].pos, pb = cage.vertices[b].pos;
            cage.segments.push_back({"e" + std::to_string(cage.segments.size()), a, b,
                {pitch / 3, dx(pa.x, pa.z) * pitch / 3, 0},
                {-pitch / 3, -dx(pb.x, pb.z) * pitch / 3, 0}, "", false, false, false, false, std::nullopt});
        }
    }
    for (u32 z = 0; z < rows; ++z) {
        for (u32 x = 0; x <= columns; ++x) {
            const u32 a = z * width + x, b = a + width;
            vertical[size_t(z) * width + x] = static_cast<u32>(cage.segments.size());
            const auto pa = cage.vertices[a].pos, pb = cage.vertices[b].pos;
            cage.segments.push_back({"e" + std::to_string(cage.segments.size()), a, b,
                {0, dz(pa.x, pa.z) * pitch / 3, pitch / 3},
                {0, -dz(pb.x, pb.z) * pitch / 3, -pitch / 3}, "", false, false, false, false, std::nullopt});
        }
    }
    for (u32 z = 0; z < rows; ++z) {
        for (u32 x = 0; x < columns; ++x) {
            SplineCell cell;
            cell.loops = {{{horizontal[size_t(z) * columns + x], false},
                           {vertical[size_t(z) * width + x + 1], false},
                           {horizontal[size_t(z + 1) * columns + x], true},
                           {vertical[size_t(z) * width + x], true}}};
            cage.sourceCells.push_back(std::move(cell));
        }
    }
    cage.nextId = static_cast<u32>(cage.vertices.size() + cage.segments.size() + 1);
    return cage;
}

static double stressSplineQuantile(std::vector<double> values, double fraction) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const size_t index = std::min(values.size() - 1,
        static_cast<size_t>(fraction * static_cast<double>(values.size() - 1)));
    return values[index];
}

static bool stressSplineFinite(Vec3d v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

static bool stressSplineMeshValid(const CanonicalMesh& mesh, size_t cells) {
    if (mesh.indices.empty() || mesh.indices.size() % 3 || mesh.positions.empty() ||
        mesh.normals.size() != mesh.positions.size() || mesh.uvs.size() != mesh.positions.size() ||
        mesh.vertexEdgeFlags.size() != mesh.positions.size() ||
        mesh.triCellIds.size() != mesh.indices.size() / 3 ||
        mesh.triEdgeFlags.size() != mesh.indices.size() / 3) return false;
    for (const auto& p : mesh.positions)
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    for (const auto& n : mesh.normals)
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z)) return false;
    for (const auto& uv : mesh.uvs)
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    for (u32 index : mesh.indices) if (index >= mesh.positions.size()) return false;
    for (u32 cell : mesh.triCellIds) if (cell >= cells) return false;
    return true;
}

// Partial publication deliberately reorders cells and remaps vertex indices. Compare
// ordered triangle corners inside each cell, not incidental mesh-buffer order.
static std::vector<std::vector<size_t>> stressSplineCellTriangles(const CanonicalMesh& mesh, size_t cells) {
    std::vector<std::vector<size_t>> result(cells);
    for (size_t t = 0; t < mesh.triCellIds.size(); ++t) {
        if (mesh.triCellIds[t] < cells) result[mesh.triCellIds[t]].push_back(t);
    }
    return result;
}

static bool stressSplineSameCell(const CanonicalMesh& a, const CanonicalMesh& b,
                                 const std::vector<size_t>& ta, const std::vector<size_t>& tb) {
    if (ta.size() != tb.size()) return false;
    for (size_t i = 0; i < ta.size(); ++i) {
        if (a.triEdgeFlags[ta[i]] != b.triEdgeFlags[tb[i]]) return false;
        for (size_t k = 0; k < 3; ++k) {
            const u32 ia = a.indices[3 * ta[i] + k], ib = b.indices[3 * tb[i] + k];
            const auto pa = a.positions[ia], pb = b.positions[ib];
            const auto na = a.normals[ia], nb = b.normals[ib];
            const auto ua = a.uvs[ia], ub = b.uvs[ib];
            if (pa.x != pb.x || pa.y != pb.y || pa.z != pb.z ||
                na.x != nb.x || na.y != nb.y || na.z != nb.z || ua.x != ub.x || ua.y != ub.y)
                return false;
            if (a.vertexEdgeFlags[ia] != b.vertexEdgeFlags[ib]) return false;
        }
    }
    return true;
}

static void runSplinePatchStress(Reporter& reporter) {
    constexpr u32 side = 48;
    constexpr size_t cells = size_t(side) * side;
    constexpr u32 changedVertex = (side / 2) * (side + 1) + side / 2;
    const std::array<u32, 1> changed{changedVertex};
    const std::array<u32, 4> incident{(side / 2 - 1) * side + side / 2 - 1,
                                    (side / 2 - 1) * side + side / 2,
                                    (side / 2) * side + side / 2 - 1,
                                    (side / 2) * side + side / 2};
    for (auto mode : {SplinePatchMode::Organic, SplinePatchMode::Cad}) {
        auto& result = reporter.addCase(mode == SplinePatchMode::Organic ?
            "spline_patch_2304_organic" : "spline_patch_2304_cad");
        SplineCageData cage = stressPatchGrid(side, side);
        const double originalY = cage.vertices[changedVertex].pos.y;
        SplinePatchOptions options;
        options.mode = mode;
        options.subdiv = 6;
        options.autoLod = false;
        CanonicalMesh baseline, full, partial;
        std::string error;
        bool ok = false;
        const double coldMs = timeMs([&] { ok = evaluateSplinePatch(cage, options, baseline, &error); });
        result.check("full_evaluation_succeeds", ok, error);
        const bool validBaseline = ok && stressSplineMeshValid(baseline, cells);
        result.check("full_geometry_finite_indexed_and_cell_qualified", validBaseline);
        if (!validBaseline) continue;
        baseline.materialPalette = {1, 2, 3};
        baseline.triMaterialIds.reserve(baseline.triCellIds.size());
        for (u32 cell : baseline.triCellIds) baseline.triMaterialIds.push_back(static_cast<u16>(1 + cell % 3));
        partial = baseline;
        std::vector<double> fullSamples, partialSamples;
        bool allFull = true, allPartial = true;
        for (u32 sample = 0; sample < 7; ++sample) {
            cage.vertices[changedVertex].pos.y = originalY + ((sample & 1u) ? -0.005 : 0.005);
            fullSamples.push_back(timeMs([&] { allFull &= evaluateSplinePatch(cage, options, full, &error); }));
            partialSamples.push_back(timeMs([&] { allPartial &= evaluateSplinePatchIncidentCells(cage, options, changed, partial); }));
        }
        result.check("repeated_full_and_incident_evaluation_succeed", allFull && allPartial, error);
        const bool validOutputs = stressSplineMeshValid(full, cells) && stressSplineMeshValid(partial, cells);
        result.check("updated_geometry_finite_indexed_and_cell_qualified", validOutputs);
        if (validOutputs) {
            const auto baseCells = stressSplineCellTriangles(baseline, cells);
            const auto fullCells = stressSplineCellTriangles(full, cells);
            const auto partialCells = stressSplineCellTriangles(partial, cells);
            bool matchesFull = true, unchangedExact = true, everyCellPresent = true;
            size_t changedCells = 0, referenceChangedCells = 0, mismatchCells = 0, nonincidentReferenceChanges = 0;
            for (size_t cell = 0; cell < cells; ++cell) {
                const bool matches = stressSplineSameCell(full, partial, fullCells[cell], partialCells[cell]);
                matchesFull &= matches;
                mismatchCells += !matches;
                everyCellPresent &= !partialCells[cell].empty();
                const bool changedCell = !stressSplineSameCell(baseline, partial, baseCells[cell], partialCells[cell]);
                const bool referenceChanged = !stressSplineSameCell(baseline, full, baseCells[cell], fullCells[cell]);
                changedCells += changedCell;
                referenceChangedCells += referenceChanged;
                if (std::find(incident.begin(), incident.end(), static_cast<u32>(cell)) == incident.end()) {
                    unchangedExact &= !changedCell;
                    nonincidentReferenceChanges += referenceChanged;
                }
            }
            result.check("incident_result_equals_fresh_full_per_cell_exactly", matchesFull);
            if (mode == SplinePatchMode::Organic) {
                result.check("all_nonincident_cells_are_unchanged_exactly", unchangedExact);
                result.check("one_control_changes_exactly_four_incident_cells", changedCells == incident.size());
            } else {
                // Adaptive CAD can propagate edge subdivisions beyond the four
                // adjacent cells. A correct closure update or full fallback is valid.
                result.check("cad_updates_full_adaptive_dependency_closure", changedCells == referenceChangedCells);
            }
            result.check("all_2304_cells_remain_present", everyCellPresent);
            result.metric("changed_cells", static_cast<double>(changedCells), "count");
            result.metric("fresh_full_changed_cells", static_cast<double>(referenceChangedCells), "count");
            result.metric("mismatching_cells", static_cast<double>(mismatchCells), "count");
            result.metric("nonincident_full_changes", static_cast<double>(nonincidentReferenceChanges), "count");
        }
        bool masksPreserved = partial.materialPalette == baseline.materialPalette &&
            partial.triMaterialIds.size() == partial.triCellIds.size();
        if (masksPreserved) for (size_t t = 0; t < partial.triCellIds.size(); ++t)
            masksPreserved &= partial.triMaterialIds[t] == 1 + partial.triCellIds[t] % 3;
        result.check("per_cell_material_slots_survive_partial_publication", masksPreserved);
        const double fullMedian = stressSplineQuantile(fullSamples, 0.5);
        const double partialMedian = stressSplineQuantile(partialSamples, 0.5);
        result.metric("cells", cells, "count");
        result.metric("controls", static_cast<double>(cage.vertices.size()), "count");
        result.metric("segments", static_cast<double>(cage.segments.size()), "count");
        result.metric("baseline_triangles", static_cast<double>(baseline.indices.size() / 3), "count");
        result.metric("updated_triangles", static_cast<double>(partial.indices.size() / 3), "count");
        result.metric("fresh_full_triangles", static_cast<double>(full.indices.size() / 3), "count");
        result.metric("partial_vertices", static_cast<double>(partial.positions.size()), "count");
        result.metric("fresh_full_vertices", static_cast<double>(full.positions.size()), "count");
        result.metric("cold_full", coldMs);
        result.metric("full_median", fullMedian);
        result.metric("incident_median", partialMedian);
        result.metric("incident_over_full", partialMedian / std::max(fullMedian, 1e-9), "ratio");
        result.check("full_evaluation_under_5_seconds", fullMedian < 5000.0);
        result.check("incident_evaluation_under_5_seconds", partialMedian < 5000.0);
        // This is a latency regression gate, not a claim that the current splice is O(dirty).
        result.check("incident_latency_not_worse_than_full", partialMedian <= 1.25 * fullMedian + 0.5,
            "Median of seven; 25% + 0.5 ms noise allowance. Full-array splice remains O(mesh size).");
        result.check("partial_vertex_storage_does_not_accumulate", partial.positions.size() <= full.positions.size());
        // A separate warmed repeat measures allocation traffic, excluded from
        // the seven timing samples above. Both paths see the same changed cage.
        cage.vertices[changedVertex].pos.y = originalY - 0.005;
        const auto fullAlloc = profileAlloc([&] { ok = evaluateSplinePatch(cage, options, full, &error); });
        result.check("profiled_full_succeeds", ok, error);
        const auto partialAlloc = profileAlloc([&] { ok = evaluateSplinePatchIncidentCells(cage, options, changed, partial); });
        result.check("profiled_incident_succeeds", ok);
        result.metric("full_alloc_calls", double(fullAlloc.calls), "allocations");
        result.metric("full_alloc_bytes", double(fullAlloc.bytes), "bytes");
        result.metric("incident_alloc_calls", double(partialAlloc.calls), "allocations");
        result.metric("incident_alloc_bytes", double(partialAlloc.bytes), "bytes");
    }
}

static void runXpbdStress(Reporter& reporter) {
    auto& result = reporter.addCase("xpbd_spline_physics_1000_steps");
    constexpr u32 side = 16;
    constexpr double dt = 1.0 / 60.0;
    constexpr u32 steps = 1000;
    SplineCageData cage = stressPatchGrid(side, side);
    // A non-flat 1.6 m sheet pinned along its first edge, above ground and a sphere.
    for (auto& vertex : cage.vertices) {
        vertex.pos.x -= 0.8;
        vertex.pos.z -= 0.8;
        vertex.pos.y += 1.3;
    }
    const auto rest = cage;
    SplinePhysicsTag physics;
    physics.enabled = true;
    physics.vertexMass = 0.01;
    physics.damping = 0.98;
    physics.iterations = 8;
    physics.stretchStiff = 0.98;
    physics.bendStiff = 0.5;
    physics.followStiff = 0.02;
    physics.hasGroundY = true;
    physics.groundY = 0;
    physics.vertexMasses.assign(cage.vertices.size(), 1.0);
    for (u32 i = 0; i <= side; ++i) physics.vertexMasses[i] = 0.0;
    PhysicsCollider sphere;
    sphere.kind = PhysicsCollider::Kind::Sphere;
    sphere.a = {0, 0.45, 0};
    sphere.radius = 0.3;
    physics.colliders.push_back(sphere);
    const double initMs = timeMs([&] { physics.resetFromCage(cage); });
    const auto initialRestCapacity = physics.restPos.capacity();
    const auto initialPreviousCapacity = physics.prevPos.capacity();
    const auto initialStretchCapacity = physics.stretchConstraints.capacity();
    const auto initialBendCapacity = physics.bendConstraints.capacity();
    double initialPotential = 0;
    for (size_t i = 0; i < cage.vertices.size(); ++i)
        initialPotential += physics.vertexMass * physics.vertexMasses[i] * 9.81 * cage.vertices[i].pos.y;
    std::vector<double> times, kinetic;
    times.reserve(steps);
    kinetic.reserve(steps);
    double peakEnergy = initialPotential, peakSpeed = 0, maxDisplacement = 0, maxPinError = 0;
    double maxStretchRelativeError = 0, minY = 1e30, minSphereDistance = 1e30;
    bool allSteps = true, allFinite = true, capacitiesStable = true;
    for (u32 step = 0; step < steps; ++step) {
        times.push_back(timeMs([&] { allSteps &= physics.step(cage, dt); }));
        double stepKinetic = 0, stepPotential = 0;
        for (size_t i = 0; i < cage.vertices.size(); ++i) {
            const auto p = cage.vertices[i].pos;
            const auto velocity = (p - physics.prevPos[i]) * (1.0 / dt);
            allFinite &= stressSplineFinite(p) && stressSplineFinite(velocity);
            const double displacement = length(p - rest.vertices[i].pos);
            maxDisplacement = std::max(maxDisplacement, displacement);
            const double mass = physics.vertexMass * physics.vertexMasses[i];
            if (mass <= 0) {
                maxPinError = std::max(maxPinError, displacement);
            } else {
                stepKinetic += 0.5 * mass * dot(velocity, velocity);
                stepPotential += mass * 9.81 * std::max(0.0, p.y);
                peakSpeed = std::max(peakSpeed, length(velocity));
                minY = std::min(minY, p.y);
                minSphereDistance = std::min(minSphereDistance, length(p - sphere.a));
            }
        }
        for (const auto& segment : cage.segments)
            allFinite &= stressSplineFinite(segment.ha) && stressSplineFinite(segment.hb);
        for (const auto& constraint : physics.stretchConstraints) {
            const double currentLength = length(cage.vertices[constraint.b].pos - cage.vertices[constraint.a].pos);
            maxStretchRelativeError = std::max(maxStretchRelativeError,
                std::abs(currentLength - constraint.restLen) / constraint.restLen);
        }
        allFinite &= std::isfinite(stepKinetic) && std::isfinite(stepPotential);
        peakEnergy = std::max(peakEnergy, stepKinetic + stepPotential);
        kinetic.push_back(stepKinetic);
        capacitiesStable &= physics.restPos.capacity() == initialRestCapacity &&
            physics.prevPos.capacity() == initialPreviousCapacity &&
            physics.stretchConstraints.capacity() == initialStretchCapacity &&
            physics.bendConstraints.capacity() == initialBendCapacity;
    }
    const double median = stressSplineQuantile(times, 0.5);
    const double p95 = stressSplineQuantile(times, 0.95);
    const double firstMedian = stressSplineQuantile(std::vector<double>(times.begin(), times.begin() + 100), 0.5);
    const double lastMedian = stressSplineQuantile(std::vector<double>(times.end() - 100, times.end()), 0.5);
    const double earlyKinetic = std::accumulate(kinetic.begin(), kinetic.begin() + 100, 0.0) / 100;
    const double lateKinetic = std::accumulate(kinetic.end() - 100, kinetic.end(), 0.0) / 100;
    result.metric("steps", steps, "count");
    result.metric("controls", static_cast<double>(cage.vertices.size()), "count");
    result.metric("pinned_controls", side + 1, "count");
    result.metric("stretch_constraints", static_cast<double>(physics.stretchConstraints.size()), "count");
    result.metric("bend_constraints", static_cast<double>(physics.bendConstraints.size()), "count");
    result.metric("initialization", initMs);
    result.metric("step_total", std::accumulate(times.begin(), times.end(), 0.0));
    result.metric("step_median", median);
    result.metric("step_p95", p95);
    result.metric("step_max", *std::max_element(times.begin(), times.end()));
    result.metric("last_100_over_first_100_median", lastMedian / std::max(firstMedian, 1e-9), "ratio");
    result.metric("initial_gravitational_energy", initialPotential, "J");
    result.metric("peak_kinetic_plus_gravitational_energy", peakEnergy, "J");
    result.metric("first_100_mean_kinetic_energy", earlyKinetic, "J");
    result.metric("last_100_mean_kinetic_energy", lateKinetic, "J");
    result.metric("peak_speed", peakSpeed, "m/s");
    result.metric("max_displacement", maxDisplacement, "m");
    result.metric("max_pin_error", maxPinError, "m");
    result.metric("max_relative_stretch_error", maxStretchRelativeError, "ratio");
    result.metric("minimum_dynamic_y", minY, "m");
    result.metric("minimum_sphere_distance", minSphereDistance, "m");
    result.check("all_1000_steps_succeed", allSteps);
    result.check("all_positions_velocities_handles_and_energies_finite", allFinite);
    result.check("pins_never_move", maxPinError == 0.0);
    result.check("ground_and_sphere_collision_nonpenetration", minY >= -1e-10 && minSphereDistance >= sphere.radius - 1e-10);
    result.check("displacement_and_velocity_do_not_explode", maxDisplacement < 5.0 && peakSpeed < 20.0);
    result.check("stretch_error_bounded", maxStretchRelativeError < 0.5);
    result.check("dissipative_energy_envelope_bounded", peakEnergy <= 4.0 * initialPotential + 1.0,
        "Kinetic + ground-referenced gravitational diagnostic, not conservation under damping/tether/contact.");
    result.check("late_kinetic_energy_stable", lateKinetic <= 1.25 * earlyKinetic + 0.001);
    result.check("persistent_physics_vectors_do_not_grow", capacitiesStable);
    result.check("step_p95_under_noise_tolerant_budget", p95 <= std::max(25.0, 8.0 * median));
    result.check("late_step_latency_does_not_drift", lastMedian <= 3.0 * firstMedian + 0.25);
    result.check("1000_steps_under_15_seconds", std::accumulate(times.begin(), times.end(), 0.0) < 15000.0);
    bool profiledStep = false;
    const auto allocations = profileAlloc([&] { profiledStep = physics.step(cage, dt); });
    result.metric("additional_profiled_steps", 1, "count");
    result.metric("warm_step_alloc_calls", double(allocations.calls), "allocations");
    result.metric("warm_step_alloc_bytes", double(allocations.bytes), "bytes");
    result.check("profiled_step_succeeds", profiledStep);
    const bool restored = physics.restoreToRest(cage);
    bool exactRest = restored;
    for (size_t i = 0; i < cage.vertices.size(); ++i) {
        const auto a = cage.vertices[i].pos, b = rest.vertices[i].pos;
        exactRest &= a.x == b.x && a.y == b.y && a.z == b.z;
    }
    result.check("restore_to_rest_is_exact_after_stress", exactRest);
}

static void runSplinePhysics(Reporter& reporter) {
    runSplinePatchStress(reporter);
    runXpbdStress(reporter);
}


// Unified history admission, resource leases, and fixed-live slot churn.
constexpr std::uint64_t kHistoryStressCap = 256ull * 1024ull * 1024ull;

std::uint64_t historyMeshFingerprint(const CanonicalMesh& mesh) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](std::uint32_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(static_cast<u32>(mesh.positions.size()));
    mix(static_cast<u32>(mesh.indices.size()));
    for (const Vec3f p : mesh.positions) {
        mix(std::bit_cast<u32>(p.x)); mix(std::bit_cast<u32>(p.y)); mix(std::bit_cast<u32>(p.z));
    }
    for (const Vec3f p : mesh.normals) {
        mix(std::bit_cast<u32>(p.x)); mix(std::bit_cast<u32>(p.y)); mix(std::bit_cast<u32>(p.z));
    }
    for (const Vec2f p : mesh.uvs) {
        mix(std::bit_cast<u32>(p.x)); mix(std::bit_cast<u32>(p.y));
    }
    for (const u32 index : mesh.indices) mix(index);
    return hash;
}

std::uint64_t historyMeshPayloadLowerBound(const CanonicalMesh& mesh) {
    return mesh.positions.size() * sizeof(Vec3f) + mesh.normals.size() * sizeof(Vec3f) +
           mesh.uvs.size() * sizeof(Vec2f) + mesh.indices.size() * sizeof(u32) +
           mesh.vertexEdgeFlags.size() * sizeof(u32) + mesh.vertexSoftWeights.size() * sizeof(f32) +
           mesh.triEdgeFlags.size() + mesh.triCurvatureMask.size() + mesh.triCellIds.size() * sizeof(u32) +
           mesh.triMaterialIds.size() * sizeof(u16) + mesh.materialPalette.size() * sizeof(u32);
}

// This is an observable lower bound, not sizeof(SceneStore), RSS, or a claim
// to introspect private handle/sparse-table allocations.
std::uint64_t historyVisibleSoaCapacityBytes(const SceneStore& scene) {
    std::uint64_t bytes = 0;
    const auto add = [&](const auto& vector) {
        using Value = typename std::decay_t<decltype(vector)>::value_type;
        bytes += vector.capacity() * sizeof(Value);
    };
    add(scene.entityIds()); add(scene.guids()); add(scene.kinds());
    add(scene.localTransforms()); add(scene.worldTransforms()); add(scene.localPivots());
    add(scene.localSpheres()); add(scene.meshIndices()); add(scene.materialIds());
    add(scene.colors()); add(scene.roughness()); add(scene.metallic()); add(scene.matTypes());
    add(scene.parentSlots()); add(scene.depths()); add(scene.flags()); add(scene.names());
    return bytes;
}

TextureAssetRecord historyTexture(std::uint64_t seed) {
    TextureAssetRecord asset;
    asset.uid = Guid128::fromSeed(0x5733450000000000ull + seed);
    asset.path = "w3e-opaque-payload-" + std::to_string(seed);
    // SceneStore owns opaque encoded bytes. This deliberately does not test an
    // image decoder or pretend the payload is a valid PNG.
    asset.encodedBytes.resize(4096, static_cast<u8>(seed % 251u + 1u));
    return asset;
}

void runHistoryCycles(Reporter& reporter) {
    auto& result = reporter.addCase("history_mutations_2048_and_eviction");
    constexpr u32 cycles = 2048;
    constexpr u32 pressureSteps = 48;
    SceneStore scene;
    scene.reserve(8);
    JobSystem jobs(1);
    std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 1.0f, 1.0f)};
    scene.setCanonicalMeshesRef(&meshes);
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, nullptr, &meshes);
    MaterialRecord defaultMaterial;
    defaultMaterial.name = "Default";
    scene.addMaterial(defaultMaterial);
    MaterialRecord editableMaterial;
    editableMaterial.name = "W3E Stress Material";
    const u32 material = scene.addMaterial(editableMaterial);
    EntityCreateDesc meshDesc;
    meshDesc.kind = EntityKind::Mesh;
    meshDesc.name = "W3E Mesh";
    meshDesc.meshIndex = 0;
    meshDesc.localSphere = meshes[0].sphere;
    meshDesc.materialId = material;
    const EntityId meshId = scene.createEntity(meshDesc);
    EntityCreateDesc groupDesc;
    groupDesc.kind = EntityKind::Group;
    groupDesc.name = "W3E Recycled Group";
    const EntityId groupId = scene.createEntity(groupDesc);
    // Duplicate/delete a leaf Group so external mesh-allocation policy does not
    // get mistaken for a SceneStore handle leak. Mesh mutations use real core commands.
    scene.clearHistory();
    std::uint64_t maxHistory = 0, capSamples = 0, capViolations = 0;
    std::uint64_t highWaterSoa = 0, warmedSoa = 0;
    u32 maxSparseIndex = 0, peakLive = 0, completed = 0, undoCalls = 0, redoCalls = 0;
    bool transformsExact = true, meshesExact = true, materialsExact = true;
    bool texturesExact = true, duplicateDeleteExact = true, apiSucceeded = true;
    const auto observe = [&] {
        ++capSamples;
        const auto bytes = scene.historyBytes();
        maxHistory = std::max(maxHistory, bytes);
        capViolations += bytes > kHistoryStressCap ? 1u : 0u;
        peakLive = std::max(peakLive, scene.count());
        highWaterSoa = std::max(highWaterSoa, historyVisibleSoaCapacityBytes(scene));
        for (const EntityId id : scene.entityIds()) maxSparseIndex = std::max(maxSparseIndex, id.index());
    };
    const auto undo = [&] {
        ++undoCalls;
        const bool ok = scene.undo();
        apiSucceeded &= ok;
        observe();
        return ok;
    };
    const auto redo = [&] {
        ++redoCalls;
        const bool ok = scene.redo();
        apiSucceeded &= ok;
        observe();
        return ok;
    };
    const double cycleMs = timeMs([&] {
        for (u32 iteration = 0; iteration < cycles; ++iteration) {
            const Mat4d before = scene.localTransforms()[scene.toDense(meshId)];
            const Mat4d after = Mat4d::translation({(iteration + 1u) * 0.0001, 0.0, 0.0});
            TransformDeltaEntry delta;
            TransformDeltaEntry::Item item;
            item.id = meshId;
            item.beforeLocal = before;
            item.afterLocal = after;
            delta.items.push_back(item);
            scene.setLocalTransform(meshId, after);
            observe();
            scene.commitTransformDelta(std::move(delta));
            observe();
            undo();
            transformsExact &= scene.localTransforms()[scene.toDense(meshId)].m[12] == before.m[12];
            redo();
            transformsExact &= scene.localTransforms()[scene.toDense(meshId)].m[12] == after.m[12];

            const auto beforeFingerprint = historyMeshFingerprint(meshes[0]);
            const auto edit = bus.dispatch("mesh.edit", {{"id", meshId}, {"op", std::string("flipNormals")}});
            apiSucceeded &= edit.ok;
            observe();
            const auto afterFingerprint = historyMeshFingerprint(meshes[0]);
            meshesExact &= beforeFingerprint != afterFingerprint;
            if (!edit.ok) break;
            undo();
            meshesExact &= historyMeshFingerprint(meshes[0]) == beforeFingerprint;
            redo();
            meshesExact &= historyMeshFingerprint(meshes[0]) == afterFingerprint;

            const MaterialRecord beforeMat = scene.materials()[material];
            MaterialRecord afterMat = beforeMat;
            afterMat.h = iteration % 2u == 0 ? 37.0 : 217.0;
            scene.updateMaterialWithUndo(material, beforeMat, afterMat);
            observe();
            undo();
            materialsExact &= scene.materials()[material].h == beforeMat.h;
            redo();
            materialsExact &= scene.materials()[material].h == afterMat.h;

            const u32 previousAsset = scene.materials()[material].mapAssets[kMapColor];
            const u32 asset = scene.addTextureAsset(historyTexture(iteration));
            observe();
            const bool mapped = scene.setMaterialMapAssetWithUndo(material, kMapColor, asset);
            apiSucceeded &= mapped;
            observe();
            if (!mapped) break;
            undo();
            texturesExact &= scene.materials()[material].mapAssets[kMapColor] == previousAsset;
            redo();
            texturesExact &= scene.materials()[material].mapAssets[kMapColor] == asset &&
                             scene.textureAssets()[asset].encodedBytes.size() == 4096u;

            const auto duplicated = scene.duplicateEntities(std::span<const EntityId>(&groupId, 1));
            observe();
            apiSucceeded &= duplicated.size() == 1u;
            if (duplicated.size() != 1u) break;
            const EntityId duplicate = duplicated.front();
            const Guid128 duplicateGuid = scene.guids()[scene.toDense(duplicate)];
            duplicateDeleteExact &= scene.count() == 3u;
            undo();
            duplicateDeleteExact &= !scene.isAlive(duplicate) && scene.count() == 2u;
            redo();
            EntityId restored = scene.findByGuid(duplicateGuid);
            duplicateDeleteExact &= restored.isValid() && scene.isAlive(restored) && scene.count() == 3u;
            if (!restored.isValid()) break;
            const bool deleted = scene.deleteEntitiesWithUndo(std::span<const EntityId>(&restored, 1));
            apiSucceeded &= deleted;
            observe();
            duplicateDeleteExact &= !scene.isAlive(restored) && scene.count() == 2u;
            if (!deleted) break;
            undo();
            restored = scene.findByGuid(duplicateGuid);
            duplicateDeleteExact &= restored.isValid() && scene.isAlive(restored) && scene.count() == 3u;
            redo();
            duplicateDeleteExact &= scene.count() == 2u && !scene.findByGuid(duplicateGuid).isValid();
            scene.evaluateHierarchy(jobs);
            observe();
            ++completed;
            if (iteration == 127u) warmedSoa = historyVisibleSoaCapacityBytes(scene);
        }
    });
    const auto cycleSoaEnd = historyVisibleSoaCapacityBytes(scene);
    const auto cycleHistoryEnd = scene.historyBytes();
    const u32 cycleUndoDepth = scene.undoDepth();
    const u32 assetsBeforeEviction = static_cast<u32>(scene.textureAssets().size());
    const Guid128 liveAssetGuid = scene.materials()[material].mapGuids[kMapColor];
    result.metric("cycles", completed, "count");
    result.metric("cycle_total_ms", cycleMs);
    result.metric("cycle_mean_ms", cycleMs / std::max(1u, completed));
    result.metric("undo_calls", undoCalls, "count");
    result.metric("redo_calls", redoCalls, "count");
    result.metric("live_entity_high_water", peakLive, "count");
    result.metric("max_observed_sparse_handle_index", maxSparseIndex, "index");
    result.metric("soa_capacity_after_128_cycles", warmedSoa, "bytes");
    result.metric("soa_capacity_after_2048_cycles", cycleSoaEnd, "bytes");
    result.metric("soa_capacity_high_water", highWaterSoa, "bytes");
    result.metric("history_bytes_after_cycles", cycleHistoryEnd, "bytes");
    result.metric("undo_depth_after_cycles", cycleUndoDepth, "count");
    result.metric("texture_bytes_before_eviction", std::uint64_t(assetsBeforeEviction) * 4096u, "bytes");
    result.check("completed_at_least_2000_cycles", completed >= 2000u);
    result.check("transform_undo_redo_exact", transformsExact);
    result.check("mesh_command_undo_redo_exact", meshesExact);
    result.check("material_undo_redo_exact", materialsExact);
    result.check("texture_map_undo_redo_exact", texturesExact);
    result.check("duplicate_delete_undo_redo_exact", duplicateDeleteExact);
    result.check("handle_slots_reused", maxSparseIndex < peakLive,
                 "Maximum allocated handle index must stay below concurrent live high-water mark.");
    result.check("visible_soa_capacities_plateau", warmedSoa != 0 && cycleSoaEnd == warmedSoa);
    result.check("mutation_cycle_time_budget", cycleMs < 120000.0, "2048 complete cycles <120 s in optimized CPU build.");

    // Real native spline snapshots (not a fabricated approxBytes field) force
    // byte-cap eviction. No tessellation is requested in this memory test.
    SplineNodeData data;
    constexpr u32 vertices = 32768;
    data.cage.vertices.reserve(vertices);
    data.cage.segments.reserve(vertices - 1u);
    for (u32 i = 0; i < vertices; ++i) {
        data.cage.vertices.push_back({std::to_string(i), {i * 0.001, 0.0, 0.0}});
        if (i != 0) {
            SplineSegment segment;
            segment.id = "e" + std::to_string(i);
            segment.a = i - 1u;
            segment.b = i;
            segment.ha = {1.0 / 3000.0, 0.0, 0.0};
            segment.hb = {-1.0 / 3000.0, 0.0, 0.0};
            data.cage.segments.push_back(std::move(segment));
        }
    }
    EntityCreateDesc pressureDesc;
    pressureDesc.kind = EntityKind::Spline;
    pressureDesc.name = "W3E Byte Pressure";
    pressureDesc.splineData = data;
    const EntityId pressureId = scene.createEntity(pressureDesc);
    observe();
    bool pressureUndoRedo = true;
    const double pressureMs = timeMs([&] {
        for (u32 i = 0; i < pressureSteps; ++i) {
            data.cage.vertices[0].pos.y = (i + 1u) * 0.0001;
            scene.setSplineData(pressureId, data, true);
            observe();
            if (i % 8u == 0) {
                undo();
                pressureUndoRedo &= scene.splineData(pressureId)->cage.vertices[0].pos.y == i * 0.0001;
                redo();
                pressureUndoRedo &= scene.splineData(pressureId)->cage.vertices[0].pos.y == (i + 1u) * 0.0001;
            }
        }
    });
    result.metric("pressure_commits", pressureSteps, "count");
    result.metric("pressure_total_ms", pressureMs);
    result.metric("pressure_snapshot_control_vertices", vertices, "count");
    result.metric("pressure_snapshot_segments", vertices - 1u, "count");
    result.metric("undo_depth_after_pressure", scene.undoDepth(), "count");
    result.check("real_byte_pressure_evicted_old_history", scene.undoDepth() < pressureSteps && maxHistory > kHistoryStressCap * 9u / 10u);
    result.check("pressure_undo_redo_exact", pressureUndoRedo);
    result.check("pressure_time_budget", pressureMs < 120000.0, "48 large native snapshot commits <120 s.");

    const u32 removed = scene.pruneUnusedTextureAssets();
    observe();
    const u32 liveIndex = scene.findTextureAssetByGuid(liveAssetGuid);
    result.metric("textures_removed_after_history_eviction", removed, "count");
    result.metric("textures_remaining_after_history_eviction", scene.textureAssets().size(), "count");
    result.check("unused_texture_payloads_released_after_eviction", assetsBeforeEviction != 0u &&
                 removed == assetsBeforeEviction - 1u && scene.textureAssets().size() == 1u);
    result.check("live_texture_survives_prune", liveIndex < scene.textureAssets().size() &&
                 scene.textureAssets()[liveIndex].encodedBytes.size() == 4096u &&
                 scene.materials()[material].mapAssets[kMapColor] == liveIndex);
    scene.clearHistory();
    observe();
    MaterialRecord cleared = scene.materials()[material];
    cleared.mapAssets[kMapColor] = kInvalidU32;
    cleared.mapGuids[kMapColor] = {};
    scene.updateMaterial(material, cleared);
    observe();
    scene.pruneUnusedTextureAssets();
    observe();
    result.check("clear_history_releases_all_remaining_texture_leases", scene.historyBytes() == 0u &&
                 scene.undoDepth() == 0u && scene.redoDepth() == 0u && scene.textureAssets().empty());
    scene.clear();
    observe();
    result.check("clear_resets_scene_live_storage", scene.count() == 0u && scene.materials().empty() &&
                 scene.textureAssets().empty() && scene.historyBytes() == 0u);
    result.metric("history_peak_reported_bytes", maxHistory, "bytes");
    result.metric("history_cap_observations", capSamples, "count");
    result.metric("history_cap_violations", capViolations, "count");
    result.check("history_counter_never_above_256_mib", capViolations == 0u);
    result.check("all_native_operations_succeeded", apiSucceeded);
}

void runHistoryTextureContracts(Reporter& reporter) {
    {
        auto& result = reporter.addCase("history_texture_noop_prune");
        SceneStore scene;
        const auto asset = historyTexture(0x10000);
        const u32 assetIndex = scene.addTextureAsset(asset);
        MaterialRecord material;
        material.mapAssets[kMapColor] = assetIndex;
        material.mapGuids[kMapColor] = asset.uid;
        scene.addMaterial(material);
        const u32 removed = scene.pruneUnusedTextureAssets();
        result.metric("removed_assets", removed, "count");
        result.metric("retained_encoded_bytes", scene.textureAssets()[0].encodedBytes.size(), "bytes");
        result.check("noop_prune_preserves_live_payload", removed == 0u &&
                     scene.textureAssets()[0].encodedBytes == asset.encodedBytes &&
                     scene.textureAssets()[0].path == asset.path,
                     "A no-op prune must not leave the original vector's used assets moved-from.");
    }
    {
        auto& result = reporter.addCase("history_texture_compaction_redo");
        SceneStore scene;
        scene.addTextureAsset(historyTexture(0x20000)); // unreferenced index 0
        const auto kept = historyTexture(0x20001);
        const u32 oldIndex = scene.addTextureAsset(kept); // history refers to index 1
        const u32 material = scene.addMaterial(MaterialRecord{});
        const bool assigned = scene.setMaterialMapAssetWithUndo(material, kMapColor, oldIndex);
        const u32 removed = scene.pruneUnusedTextureAssets();
        const bool undone = scene.undo();
        const bool redone = scene.redo();
        const u32 currentIndex = scene.materials()[material].mapAssets[kMapColor];
        result.metric("removed_assets", removed, "count");
        result.metric("asset_index_after_redo", currentIndex, "index");
        result.metric("asset_count", scene.textureAssets().size(), "count");
        result.check("history_texture_indices_remapped_with_asset_compaction", assigned && removed == 1u && undone && redone &&
                     currentIndex < scene.textureAssets().size() && scene.textureAssets()[currentIndex].uid == kept.uid,
                     "Redo must resolve the retained asset after earlier unreferenced assets are compacted away.");
    }
    {
        auto& result = reporter.addCase("history_texture_custom_material_delete_lease");
        SceneStore scene;
        MaterialRecord def;
        def.name = "Default";
        scene.addMaterial(def);
        const auto asset = historyTexture(0x30000);
        const u32 assetIndex = scene.addTextureAsset(asset);
        MaterialRecord material;
        material.mapAssets[kMapColor] = assetIndex;
        material.mapGuids[kMapColor] = asset.uid;
        const u32 materialIndex = scene.addMaterial(material);
        const bool deleted = scene.deleteMaterialWithUndo(materialIndex);
        const u32 removed = scene.pruneUnusedTextureAssets();
        const bool undone = scene.undo();
        const u32 restored = scene.findTextureAssetByGuid(asset.uid);
        result.metric("assets_removed_while_delete_undo_retains_material", removed, "count");
        result.check("custom_material_snapshot_retains_texture_lease", deleted && removed == 0u && undone &&
                     restored < scene.textureAssets().size() && scene.textureAssets()[restored].encodedBytes == asset.encodedBytes,
                     "HistoryCustomOp used by material deletion must retain the material's texture payload until eviction.");
    }
}

void runHistoryAccounting(Reporter& reporter) {
    {
        auto& result = reporter.addCase("history_memory_accounting_lower_bounds");
        TransformDeltaEntry delta;
        delta.items.push_back(TransformDeltaEntry::Item{});
        HistoryEntry entry;
        entry.ops.push_back(std::move(delta));
        const auto& retainedDelta = std::get<TransformDeltaEntry>(entry.ops[0]);
        const std::uint64_t lowerBound = sizeof(HistoryEntry) + entry.ops.capacity() * sizeof(HistoryOp) +
            retainedDelta.items.capacity() * sizeof(TransformDeltaEntry::Item);
        result.metric("transform_entry_reported_bytes", entry.approxBytes(), "bytes");
        result.metric("transform_entry_owned_container_lower_bound", lowerBound, "bytes");
        result.metric("sizeof_history_variant", sizeof(HistoryOp), "bytes");
        result.check("transform_history_counts_variant_storage", entry.approxBytes() >= lowerBound,
                     "The vector stores sizeof(HistoryOp), even when its active alternative is a compact transform.");

        SceneStore scene;
        std::vector<CanonicalMesh> meshes{primitives::makePlane(2.0f, 2.0f, 64, 64)};
        EntityCreateDesc desc;
        desc.meshIndex = 0;
        desc.localSphere = meshes[0].sphere;
        const EntityId id = scene.createEntity(desc);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, scene, nullptr, &meshes);
        const auto beforeBytes = historyMeshPayloadLowerBound(meshes[0]);
        const bool edited = bus.dispatch("mesh.edit", {{"id", id}, {"op", std::string("flipNormals")}}).ok;
        const auto snapshotPayloadLowerBound = beforeBytes + historyMeshPayloadLowerBound(meshes[0]);
        result.metric("mesh_history_reported_bytes", scene.historyBytes(), "bytes");
        result.metric("mesh_snapshot_payload_lower_bound", snapshotPayloadLowerBound, "bytes");
        result.check("mesh_history_counts_all_owned_buffers", edited && scene.historyBytes() >= snapshotPayloadLowerBound,
                     "Before/after CanonicalMesh captures own normals, UVs and auxiliary arrays in addition to positions/indices.");
    }
    {
        auto& result = reporter.addCase("history_single_oversized_native_entry");
        SceneStore scene;
        EntityCreateDesc desc;
        desc.kind = EntityKind::Group;
        desc.name = "before";
        const EntityId id = scene.createEntity(desc);
        // A real native rename allocates two copies of the 256 MiB + 4 KiB name
        // (live authoring + retained history). No counterfeit accounting size.
        constexpr std::size_t oversizedBytes = kHistoryStressCap + 4096u;
        bool changed = false;
        const double elapsed = timeMs([&] { changed = scene.setNameWithUndo(id, std::string(oversizedBytes, 'x')); });
        const auto reported = scene.historyBytes();
        result.metric("rename_ms", elapsed);
        result.metric("authored_name_bytes", scene.names()[scene.toDense(id)].size(), "bytes");
        result.metric("history_reported_bytes", reported, "bytes");
        result.metric("history_cap_bytes", kHistoryStressCap, "bytes");
        result.check("single_oversized_entry_does_not_exceed_cap", reported <= kHistoryStressCap,
                     "The hard cap applies even when the most recent entry alone is oversized.");
        result.check("oversized_mutation_has_defined_outcome", changed || scene.names()[scene.toDense(id)] == "before");
        scene.clearHistory();
        result.check("oversized_history_clear_resets_accounting", scene.historyBytes() == 0u &&
                     scene.undoDepth() == 0u && scene.redoDepth() == 0u);
        scene.clear();
    }
}

void runTransformHistoryRam(Reporter& reporter) {
    auto& result = reporter.addCase("history_transform_retained_ram_cap");
    SceneStore scene;
    EntityCreateDesc desc;
    desc.kind = EntityKind::Group;
    const auto id = scene.createEntity(desc);
    constexpr u32 iterations = 100000;
    std::uint64_t peakCounter = 0;
    bool counterBounded = true;
    const double elapsed = timeMs([&] {
        for (u32 i = 0; i < iterations; ++i) {
            const auto before = scene.localTransforms()[scene.toDense(id)];
            auto after = before;
            after.m[12] += 0.0001;
            TransformDeltaEntry delta;
            TransformDeltaEntry::Item item;
            item.id = id; item.beforeLocal = before; item.afterLocal = after;
            delta.items.push_back(item);
            scene.setLocalTransform(id, after);
            scene.commitTransformDelta(std::move(delta));
            peakCounter = std::max(peakCounter, scene.historyBytes());
            counterBounded &= scene.historyBytes() <= kHistoryStressCap;
        }
    });
    // Every retained entry in this fixture has exactly one variant and at least
    // one transform item. These objects are separately owned by the history
    // vectors; their sizeof sum is a rigorous lower bound, excluding capacity
    // slack, strings, allocator headers and any scene-owned authoring memory.
    const std::uint64_t retainedEntries = std::uint64_t(scene.undoDepth()) + scene.redoDepth();
    const std::uint64_t minimumPerEntry = sizeof(HistoryEntry) + sizeof(HistoryOp) + sizeof(TransformDeltaEntry::Item);
    const std::uint64_t retainedMinimum = retainedEntries * minimumPerEntry;
    result.metric("committed_transforms", iterations, "count");
    result.metric("total", elapsed);
    result.metric("retained_entries", retainedEntries, "count");
    result.metric("reported_history_bytes", scene.historyBytes(), "bytes");
    result.metric("peak_reported_history_bytes", peakCounter, "bytes");
    result.metric("owned_history_storage_lower_bound", retainedMinimum, "bytes");
    result.metric("history_cap_bytes", kHistoryStressCap, "bytes");
    result.check("reported_counter_within_256_mib", counterBounded);
    result.check("actual_retained_history_ram_within_256_mib", retainedMinimum <= kHistoryStressCap,
        "Known owned variant + entry + one-item buffers only; not an RSS estimate or fabricated accounting charge");
    result.check("transform_history_time_budget", elapsed < 30000, "100,000 native commits <30s");
    scene.clearHistory();
    result.check("history_clear_empties_all_entries", scene.undoDepth() == 0 && scene.redoDepth() == 0 && scene.historyBytes() == 0);
}

// Uses the same append-only canonical-mesh
// ownership policy as native/src/app_frame/main.cpp:1036 clone callback; no renderer/DX12.
// External asset-vector growth is a diagnostic, not a SceneStore invariant.
void runMeshCloneChurn(Reporter& reporter) {
    auto& result = reporter.addCase("history_mesh_duplicate_host_asset_lifecycle");
    constexpr u32 iterations = 2048;
    SceneStore scene;
    scene.reserve(4);
    JobSystem jobs(1);
    std::vector<CanonicalMesh> meshes{primitives::makeCube(1.0f, 1.0f, 1.0f)};
    scene.setCanonicalMeshesRef(&meshes);
    std::vector<MeshletizedMesh> meshlets{buildMeshlets(meshes[0])};
    std::vector<BoundingSphere4f> spheres{meshes[0].sphere};
    std::vector<GpuInstanceData> gpu;
    std::vector<u32> dirty;
    u32 cloneCalls = 0;
    scene.setCloneMeshCallback([&](u32 sourceIndex) -> u32 {
        if (sourceIndex >= meshes.size()) return kInvalidU32;
        CanonicalMesh cloned = meshes[sourceIndex];
        const u32 index = static_cast<u32>(meshes.size());
        spheres.push_back(cloned.sphere);
        meshlets.push_back(buildMeshlets(cloned));
        meshes.push_back(std::move(cloned));
        ++cloneCalls;
        return index;
    });
    EntityCreateDesc desc;
    desc.kind = EntityKind::Mesh;
    desc.meshIndex = 0;
    desc.localSphere = meshes[0].sphere;
    const EntityId original = scene.createEntity(desc);
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, nullptr, &meshes);
    const auto originalFingerprint = historyMeshFingerprint(meshes[0]);
    bool operations = true, independent = true, undoRedoExact = true, historyBounded = true;
    u32 completed = 0, maxSparseIndex = 0, peakLive = 0;
    std::uint64_t peakHistory = 0, warmedSoa = 0;
    std::size_t slotsBeforeLastClear = 0;
    std::uint64_t payloadBeforeLastClear = 0;
    std::uint64_t historyBeforeLastClear = 0;
    const auto observe = [&] {
        peakHistory = std::max(peakHistory, scene.historyBytes());
        historyBounded &= scene.historyBytes() <= kHistoryStressCap;
        peakLive = std::max(peakLive, scene.count());
        for (const EntityId id : scene.entityIds()) maxSparseIndex = std::max(maxSparseIndex, id.index());
    };
    const double elapsed = timeMs([&] {
        for (u32 i = 0; i < iterations; ++i) {
            const auto duplicated = scene.duplicateEntities(std::span<const EntityId>(&original, 1));
            observe();
            operations &= duplicated.size() == 1u;
            if (duplicated.size() != 1u) break;
            const EntityId duplicate = duplicated.front();
            const Guid128 guid = scene.guids()[scene.toDense(duplicate)];
            const u32 meshIndex = scene.meshIndices()[scene.toDense(duplicate)];
            independent &= meshIndex != 0u && meshIndex < meshes.size();
            if (meshIndex == 0u || meshIndex >= meshes.size()) break;
            const bool edited = bus.dispatch("mesh.edit", {{"id", duplicate}, {"op", std::string("flipNormals")}}).ok;
            operations &= edited;
            observe();
            if (!edited) break;
            const auto editedFingerprint = historyMeshFingerprint(meshes[meshIndex]);
            independent &= editedFingerprint != originalFingerprint && historyMeshFingerprint(meshes[0]) == originalFingerprint;
            operations &= scene.undo();
            observe();
            undoRedoExact &= historyMeshFingerprint(meshes[meshIndex]) == originalFingerprint;
            operations &= scene.redo();
            observe();
            undoRedoExact &= historyMeshFingerprint(meshes[meshIndex]) == editedFingerprint;
            const bool deleted = scene.deleteEntitiesWithUndo(std::span<const EntityId>(&duplicate, 1));
            operations &= deleted;
            observe();
            if (!deleted) break;
            operations &= scene.undo();
            observe();
            const EntityId restored = scene.findByGuid(guid);
            undoRedoExact &= restored.isValid() && scene.isAlive(restored) &&
                scene.meshIndices()[scene.toDense(restored)] == meshIndex &&
                historyMeshFingerprint(meshes[meshIndex]) == editedFingerprint;
            operations &= scene.redo();
            observe();
            undoRedoExact &= scene.count() == 1u && !scene.findByGuid(guid).isValid();
            if (i + 1u == iterations) {
                slotsBeforeLastClear = meshes.size();
                for (const auto& mesh : meshes) payloadBeforeLastClear += historyMeshPayloadLowerBound(mesh);
                historyBeforeLastClear = scene.historyBytes();
            }
            scene.clearHistory();
            observe();
            historyBounded &= scene.historyBytes() == 0u && scene.undoDepth() == 0u && scene.redoDepth() == 0u;
            scene.evaluateHierarchy(jobs);
            scene.syncGpuInstances({0.0, 0.0, 0.0}, jobs, gpu, dirty);
            observe();
            if (i == 127u) warmedSoa = historyVisibleSoaCapacityBytes(scene);
            ++completed;
        }
    });
    std::uint64_t retiredPayloadBytes = 0;
    for (std::size_t i = 1; i < meshes.size(); ++i) retiredPayloadBytes += historyMeshPayloadLowerBound(meshes[i]);
    std::uint64_t retiredMeshletPayload = 0;
    for (std::size_t i = 1; i < meshlets.size(); ++i) {
        const auto& meshlet = meshlets[i];
        retiredMeshletPayload += meshlet.vertices.size() * sizeof(GpuVertex) +
            meshlet.meshlets.size() * sizeof(GpuMeshlet) +
            (meshlet.meshletVertices.size() + meshlet.meshletTriangles.size() +
             meshlet.meshletTriToCanonTri.size() + meshlet.materialTable.size()) * sizeof(u32);
    }
    result.metric("cycles", completed, "count");
    result.metric("total_ms", elapsed);
    result.metric("clone_callback_calls", cloneCalls, "count");
    result.metric("live_entity_high_water", peakLive, "count");
    result.metric("max_observed_sparse_handle_index", maxSparseIndex, "index");
    result.metric("history_peak_reported_bytes", peakHistory, "bytes");
    result.metric("history_bytes_before_final_clear", historyBeforeLastClear, "bytes");
    result.metric("history_bytes_after_each_cycle_clear", scene.historyBytes(), "bytes");
    result.metric("host_asset_slots_before_final_history_clear", slotsBeforeLastClear, "count");
    result.metric("host_mesh_payload_before_final_history_clear", payloadBeforeLastClear, "bytes");
    result.metric("host_mesh_payload_after_final_history_clear", retiredPayloadBytes + historyMeshPayloadLowerBound(meshes[0]), "bytes");
    result.metric("host_asset_slots_after_each_cycle_history_clear", meshes.size(), "count");
    result.metric("retired_host_asset_slots", meshes.empty() ? 0u : meshes.size() - 1u, "count");
    result.metric("retired_host_mesh_payload_lower_bound", retiredPayloadBytes, "bytes");
    result.metric("retired_host_meshlet_payload_lower_bound", retiredMeshletPayload, "bytes");
    result.metric("host_meshlet_slots_after_final_clear", meshlets.size(), "count");
    result.metric("host_bound_slots_after_final_clear", spheres.size(), "count");
    result.check("completed_2048_mesh_duplicate_cycles", completed == iterations);
    result.check("mesh_duplicate_operations_succeeded", operations);
    result.check("duplicate_geometry_independent_of_source", independent);
    result.check("mesh_duplicate_edit_delete_undo_redo_exact", undoRedoExact);
    result.check("mesh_duplicate_history_counter_bounded", historyBounded);
    result.check("mesh_duplicate_entity_slots_reused", maxSparseIndex < peakLive);
    result.check("mesh_duplicate_visible_soa_capacity_plateaus", warmedSoa != 0u &&
                 historyVisibleSoaCapacityBytes(scene) == warmedSoa);
    result.check("mesh_duplicate_cycle_time_budget", elapsed < 120000.0);
    // Do not assert meshes.size()==1: this vector belongs to the host callback,
    // which provides no retirement API. Metrics demonstrate the host-integration
    // gap even when no live entity or Undo/Redo entry needs the cloned meshes.
}

void runHistory(Reporter& reporter) {
    runHistoryCycles(reporter);
    runMeshCloneChurn(reporter);
    runTransformHistoryRam(reporter);
    runHistoryTextureContracts(reporter);
    runHistoryAccounting(reporter);
}


} // namespace w3e

int main(int argc, char** argv) {
    std::string suite = "all";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help") {
            std::cout << "Usage: test_perf_memory_stress [--suite=all|scene|instances|history|geometry|spline]\n"
                         "Default runs the full matrix. JSON to stdout; progress to stderr; exit 1 on ANY failed check.\n";
            return 0;
        }
        if (arg.starts_with("--suite=")) suite = arg.substr(8);
        else { std::cerr << "Unknown argument: " << arg << '\n'; return 2; }
    }
    if (suite != "all" && suite != "scene" && suite != "instances" && suite != "history" && suite != "geometry" && suite != "spline") {
        std::cerr << "Unknown suite: " << suite << '\n'; return 2;
    }
    w3e::Reporter report;
    const double wall = w3e::timeMs([&] {
        auto run = [&](std::string_view name, auto function) {
            if (suite != "all" && suite != name) return;
            try { function(report); }
            catch (const std::exception& e) { report.addCase(std::string(name) + "_exception").check("completed", false, e.what()); }
            catch (...) { report.addCase(std::string(name) + "_exception").check("completed", false, "unknown exception"); }
        };
        run("scene", w3e::runScene);
        run("instances", w3e::runInstances);
        run("history", w3e::runHistory);
        run("geometry", w3e::runGeometry);
        run("spline", w3e::runSplinePhysics);
    });
    report.write(suite, wall);
    return report.failures() == 0 ? 0 : 1;
}
