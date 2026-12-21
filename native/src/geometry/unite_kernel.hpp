#pragma once

#include <cstddef>
#include <cstdint>

namespace frame::unite_kernel {

using U = uint32_t;
using U64 = uint64_t;

struct V {
    float x, y, z;
};

struct Surface;
struct Volume;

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
void resize_surface(Surface* s, U points, U indices);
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
void volume_clear_hermite(Volume* v);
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

U prepare_relax(Volume* v, const float* vertices, U nv, const U* indices, U ni,
                const uint8_t* vertexClass, double smoothing, double pitch);
const uint8_t* relax_vertex_class(const Volume* v);
const uint8_t* relax_vertex_locks(const Volume* v);
const int32_t* relax_packed_field(const Volume* v);
U relax_packed_field_len(const Volume* v);

} // namespace frame::unite_kernel
