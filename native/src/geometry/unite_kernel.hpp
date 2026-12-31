#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace frame::unite_kernel {

using U = uint32_t;
using U64 = uint64_t;

struct V {
    float x, y, z;
};

struct Surface;
struct Volume;

// Hermite records pack x and y into 15 bits each. The longest grid axis
// includes ceil(2.x) cells of origin jitter and four cells of outer padding.
inline constexpr U maxGridAxis = 1u << 15;
inline constexpr U maxResolution = maxGridAxis - 7;
bool valid_resolution(double resolution);
bool grid_fits(U resolution, double dx, double dy, double dz, U bindingBytes = UINT32_MAX);

struct SlabLayout {
    U depth = 0;
    U hermiteRecords = 0;
};
struct RasterLayout {
    int dims[3]{}, fp = 0;
    float origin[3]{}, inv = 0;
    SlabLayout slab{};
    U rangeCount = 0;
};
static_assert(sizeof(RasterLayout) == 11 * sizeof(U));
SlabLayout slab_layout(U nx, U ny, U nz, U bindingBytes);
// Stable regrouping by nesting depth. On success levels holds the per-level
// counts and triangles are written to output (native) or in place (worker).
bool prepare_raster(V* soup, U retained, U* levels, U resolution, double cellSize,
                    U bindingBytes, RasterLayout& layout, std::vector<float>* output = nullptr);

// Prepare polygon soup for directional solid rasterization.
// stats[13]: retained, duplicates, degenerate, open edges, multi edges,
// orientation conflicts, patches, closed patches, cavity patches, changed
// winding, nested comparisons, discarded sub-cell solid clusters, discarded
// input triangles.
int prepare(V* soup, U n, U* levels, U* stats, U resolution, double* cellSize);

Surface* begin_surface();
void end_surface(Surface* s);
const V* surface_vertices(const Surface* s);
V* surface_vertices_mut(Surface* s);
const U* surface_indices(const Surface* s);
U* surface_indices_mut(Surface* s);
void surface_counts(const Surface* s, U* stats);
void perimeter_counts(const Surface* s, U* p);
bool resize_surface(Surface* s, U points, U indices);
void finish_surface(Surface* s, double pitch, U* stats);

int contour_slab(Surface* s, const int16_t* field, int nx, int ny, int nz, int firstZ,
                 double ox, double oy, double oz, double pitch, unsigned optimize,
                 const double* xs, const double* ys, const double* zs);

Volume* begin_volume(int x, int y, int z);
void end_volume(Volume* v);
void volume_slab(Volume* v, const int16_t* field, int first, int layers);
int begin_filter(Volume* v, double radius);
int filter_tile(Volume* v, int x, int y, int z, int w, int h, int d, int pad, int16_t* dst);
void accept_filter_tile(Volume* v, int x, int y, int z, int w, int h, int d, const int16_t* src);
void finish_filter(Volume* v);
size_t volume_bytes(const Volume* v);
int contour_volume(Surface* s, const Volume* v, double ox, double oy, double oz, double pitch, unsigned optimization);

unsigned refine_contour(Surface* s, const Volume* volume, double ox, double oy, double oz,
                        double pitch, unsigned percent, U* regionCounts);

void volume_ingest_hermite(Volume* v, const U* words, U wordCount, int overflow);
int volume_hermite_overflow(const Volume* v);

U prepare_hermite(Volume* v, double ox, double oy, double oz, double pitch);
const float* hermite_qef_data(const Volume* v);
const U* hermite_qef_meta(const Volume* v);
void solve_qef_batch(const float* qefData, const U* qefMeta, U count, float* outSolved);
int finish_hermite(Volume* v, Surface* s, const float* solved,
                   double ox, double oy, double oz, double pitch,
                   unsigned optimize, int fast, U* outMetrics);

int volume_begin_restore(Volume* v, int* outWorkingDims);
const int32_t* volume_restore_base_packed(const Volume* v);
U volume_restore_base_len(const Volume* v);
const int32_t* volume_restore_smooth_packed(const Volume* v);
U volume_restore_smooth_len(const Volume* v);
int volume_restore_tile(Volume* v, int x, int y, int z, int w, int h, int d, int16_t* dst);
void volume_finish_restore(Volume* v);

// Contiguous upload data for both GPU backends. The CPU solver uses the
// same adjacency and state, without the reference-normal upload.
struct RelaxInput {
    std::vector<uint8_t> bytes;
    std::span<U> vertexState;
    std::span<float> reference;
    std::span<U> adjacency;
};
const char* build_relax_input(RelaxInput& out, U vertexCount, std::span<const U> indices,
                              const uint8_t* classes, const uint8_t* locks, bool gpu,
                              std::span<const U> edgeIndices = {}, std::span<const U> edgeFlags = {},
                              const float* stepCaps = nullptr);

// Returns the number of free vertices or UINT32_MAX if scratch storage cannot be allocated.
U prepare_relax(Volume* v, const float* vertices, U nv, const U* indices, U ni,
                const uint8_t* vertexClass, double smoothing, double pitch);
const uint8_t* relax_vertex_class(const Volume* v);
const uint8_t* relax_vertex_locks(const Volume* v);
const int32_t* relax_packed_field(const Volume* v);
U relax_packed_field_len(const Volume* v);

} // namespace frame::unite_kernel
