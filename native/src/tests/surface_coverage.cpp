#include "tests/surface_coverage.hpp"
#include "geometry/primitives.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <functional>
#include <limits>
#include <numbers>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <vector>

using namespace frame;
namespace {
unsigned assertions = 0;
int failures = 0;
std::string context;
bool check(bool value, const char* message) {
    ++assertions;
    if (!value) { ++failures; std::fprintf(stderr, "[FAIL surface] %s: %s\n", context.c_str(), message); }
    return value;
}
bool finite(Vec3d p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
Vec3d xyz(Vec4f p) { return {p.x, p.y, p.z}; }
Vec3d xyz(Vec3f p) { return {p.x, p.y, p.z}; }
bool close(f64 a, f64 b, f64 eps = 1e-6) { return std::abs(a - b) <= eps; }

// Test-authored straight Bezier edges. A one-third chord gives an exactly
// linear curve, so planar area and cube volume are independent analytic oracles.
void face(SplineCageData& cage, const std::vector<u32>& vertices, SplineCell* existing = nullptr) {
    SplineCell cell;
    std::vector<SplineCellEdgeRef> loop;
    for (size_t i = 0; i < vertices.size(); ++i) {
        const u32 a = vertices[i], b = vertices[(i + 1) % vertices.size()];
        auto it = std::find_if(cage.segments.begin(), cage.segments.end(), [&](const SplineSegment& segment) {
            return (segment.a == a && segment.b == b) || (segment.a == b && segment.b == a);
        });
        if (it == cage.segments.end()) {
            SplineSegment segment;
            segment.id = "e" + std::to_string(cage.segments.size());
            segment.a = a; segment.b = b;
            segment.ha = (cage.vertices[b].pos - cage.vertices[a].pos) * (1.0 / 3.0);
            segment.hb = segment.ha * -1.0;
            cage.segments.push_back(segment);
            loop.push_back({static_cast<u32>(cage.segments.size() - 1), false});
        } else loop.push_back({static_cast<u32>(it - cage.segments.begin()), it->a != a});
    }
    if (existing) existing->loops.push_back(std::move(loop));
    else { cell.loops.push_back(std::move(loop)); cage.sourceCells.push_back(std::move(cell)); }
}
SplineCageData polygon(const std::vector<Vec3d>& points) {
    SplineCageData cage;
    for (const Vec3d& point : points) cage.vertices.push_back({"v" + std::to_string(cage.vertices.size()), point});
    std::vector<u32> ids(points.size()); std::iota(ids.begin(), ids.end(), 0);
    face(cage, ids);
    return cage;
}
SplineCageData cubeCage() {
    auto cage = polygon({{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}});
    cage.segments.clear(); cage.sourceCells.clear();
    // Deliberately mix face orientation: the closed-shell plan must repair it.
    for (const std::vector<u32>& loop : std::vector<std::vector<u32>>{
             {0,1,2,3}, {4,5,6,7}, {0,4,5,1}, {3,2,6,7}, {0,3,7,4}, {1,5,6,2}}) face(cage, loop);
    return cage;
}
Vec3d edgeStart(const SplineCageData& cage, u32 packed) {
    const auto& segment = cage.segments[packed >> 1];
    return cage.vertices[(packed & 1) ? segment.b : segment.a].pos;
}
Vec3d cubic(const SplineCageData& cage, u32 packed, f64 t) {
    const auto& segment = cage.segments[packed >> 1];
    const bool reverse = (packed & 1) != 0;
    const Vec3d a = cage.vertices[reverse ? segment.b : segment.a].pos;
    const Vec3d b = cage.vertices[reverse ? segment.a : segment.b].pos;
    const Vec3d h0 = reverse ? segment.hb : segment.ha;
    const Vec3d h1 = reverse ? segment.ha : segment.hb;
    const f64 s = 1 - t;
    return a * (s*s*s) + (a+h0) * (3*s*s*t) + (b+h1) * (3*s*t*t) + b * (t*t*t);
}
std::vector<Vec3d> analyticPlanPositions(const SplineCageData& cage, const RmfRibbonPlan& plan) {
    std::vector<Vec3d> points(plan.aliasCount);
    for (u32 a = 0; a < plan.aliasCount; ++a) {
        const u32* task = &plan.aliasTasks[a * 4];
        const u32* cell = &plan.cellDefs[(task[0] & 0x7fffffffu) * 8];
        const f64 u = std::bit_cast<f32>(task[2]);
        if (cell[0] == 6) points[task[1]] = cubic(cage, task[3], u);
        else if (cell[0] == 2) {
            const f64 v = std::bit_cast<f32>(task[3]);
            points[task[1]] = cubic(cage, cell[2], u)*(1-v) + cubic(cage, cell[3], 1-u)*v;
        }
        else if (cell[0] == 4) {
            const f64 v = std::bit_cast<f32>(task[3]);
            points[task[1]] = edgeStart(cage, cell[2])*((1-u)*(1-v)) + edgeStart(cage, cell[3])*(u*(1-v)) +
                              edgeStart(cage, cell[4])*(u*v) + edgeStart(cage, cell[5])*((1-u)*v);
        }
    }
    for (const auto& [aid, pos] : plan.exactBoundaryPosOverrides) {
        if (aid < points.size()) points[aid] = xyz(pos);
    }
    return points;
}
bool validatePlan(const SplineCageData& cage, const RmfRibbonPlan& plan) {
    bool ok = true;
    const size_t expectedCageEdges = cage.segments.size() * (plan.mode == SplinePatchMode::Organic ? 6u : 2u);
    ok &= check(plan.cageVerts.size() == cage.vertices.size() && plan.cageEdges.size() == expectedCageEdges,
                "packed cage dimensions match authoring");
    ok &= check(plan.cellDefs.size() == plan.cellCount*8 &&
                plan.aliasTasks.size() >= plan.aliasCount*4 && (plan.aliasTasks.size() % 4 == 0) &&
                plan.aliasUvs.size() == plan.aliasCount && plan.aliasEdgeFlags.size() == plan.aliasCount,
                "all GPU buffer dimensions agree");
    ok &= check(plan.indices.size() == plan.triCount*3 && plan.triCellIds.size() == plan.triCount &&
                plan.triEdgeFlags.size() == plan.triCount, "triangle metadata dimensions agree");
    if (!ok) return false;
    std::vector<u32> writes(plan.aliasCount);
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        check(std::bit_cast<u32>(plan.cageEdges[i*2].w) == cage.segments[i].a &&
              std::bit_cast<u32>(plan.cageEdges[i*2+1].w) == cage.segments[i].b, "edge endpoint bit packing is exact");
    }
    for (u32 a = 0; a < plan.aliasCount; ++a) {
        const u32* task = &plan.aliasTasks[a*4];
        if (!check(task[1] < plan.aliasCount && (task[0] & 0x7fffffffu) < plan.cellCount,
                   "alias destination and cell IDs are valid")) return false;
        ++writes[task[1]];
        check(std::isfinite(plan.aliasUvs[a].x) && std::isfinite(plan.aliasUvs[a].y), "finite alias UV");
    }
    check(std::all_of(writes.begin(), writes.end(), [](u32 n){return n==1;}), "every alias has exactly one position writer");
    using Edge = std::pair<u32,u32>;
    std::map<Edge,u32> incidence;
    for (u32 triangle = 0; triangle < plan.triCount; ++triangle) {
        const u32* ids = &plan.indices[triangle*3];
        if (!check(ids[0] < plan.aliasCount && ids[1] < plan.aliasCount && ids[2] < plan.aliasCount,
                   "all triangle indices are in range")) return false;
        check(ids[0] != ids[1] && ids[1] != ids[2] && ids[2] != ids[0], "triangle has three distinct aliases");
        check(plan.triCellIds[triangle] < cage.sourceCells.size(), "triangle retains original cell identity");
        for (u32 k=0;k<3;++k) ++incidence[std::minmax(ids[k], ids[(k+1)%3])];
    }
    for (const auto& [edge,count] : incidence) check(count == 1 || count == 2, "no nonmanifold alias edge");
    for (u32 triangle = 0; triangle < plan.triCount; ++triangle) {
        const u32* ids = &plan.indices[triangle*3];
        for (u32 k=0;k<3;++k) {
            const bool boundary = incidence[std::minmax(ids[(k+1)%3],ids[(k+2)%3])] == 1;
            check((((plan.triEdgeFlags[triangle] >> k) & 1u) != 0u) == boundary,
                  "cage flags mark only boundary edges, never an interior triangulation diagonal");
        }
    }
    return true;
}
CanonicalMesh checkCpuPatch(const SplineCageData& cage, const SplinePatchOptions& options, const RmfRibbonPlan& plan) {
    CanonicalMesh mesh;
    if (!check(evaluateSplinePatch(cage, options, mesh) && mesh.positions.size() == plan.aliasCount,
               "CPU consumes the same ribbon alias rows")) return {};
    check(mesh.indices == plan.indices && mesh.triCellIds == plan.triCellIds &&
          mesh.vertexEdgeFlags == plan.aliasEdgeFlags && mesh.triEdgeFlags == plan.triEdgeFlags &&
          mesh.patchHardEdges == plan.patchHardEdges, "CPU preserves triangles, mask IDs and classified seams");
    check(mesh.hasAuthoredUv == plan.hasAuthoredUv && mesh.uvs.size() == plan.aliasUvs.size() &&
          !std::memcmp(mesh.uvs.data(), plan.aliasUvs.data(), mesh.uvs.size() * sizeof(Vec2f)),
          "CPU preserves per-cell UVs");
    for (const auto& [row, point] : plan.exactBoundaryPosOverrides)
        check(!std::memcmp(&mesh.positions[row], &point, sizeof(point)), "CPU uses exact boundary positions");
    check(mesh.normals.size() == plan.aliasCount && std::all_of(mesh.normals.begin(), mesh.normals.end(),
          [](Vec3f n) { return close(length(n), 1, 1e-5); }), "CPU shading normals are finite and normalized");
    return mesh;
}

void rmfTests() {
    RmfRibbonPlan stale; stale.indices = {1,2,3}; std::string error;
    context = "RMF invalid input";
    check(!buildRmfRibbonPlan({}, {}, stale, &error) && stale.indices.empty() && !error.empty(), "empty cage fails and clears stale plan");
    auto open = polygon({{0,0,0},{1,0,0},{1,1,0}});
    open.sourceCells.clear(); open.segments.resize(1);
    check(!buildRmfRibbonPlan(open, {}, stale, &error), "open segment cannot invent a surface");
    for (SplinePatchMode mode : {SplinePatchMode::Cad, SplinePatchMode::Organic}) {
        for (u32 n : {2u,6u,17u}) {
            context="RMF ruled Bezier digon mode="+std::to_string(static_cast<u32>(mode))+" n="+std::to_string(n);
            SplineCageData lens;
            lens.vertices={{"a",{0,0,0}},{"b",{2,0,0}}};
            lens.segments={{"lower",0,1,{2.0/3,-1,0},{-2.0/3,-1,0},""},
                           {"upper",1,0,{-2.0/3,1,0},{2.0/3,1,0},""}};
            SplineCell cell;cell.loops={{{0,false},{1,false}}};lens.sourceCells.push_back(cell);
            SplinePatchOptions options;options.mode=mode;options.subdiv=n;
            RmfRibbonPlan plan;
            if(check(buildRmfRibbonPlan(lens,options,plan),"two curved boundaries form a real patch")&&validatePlan(lens,plan)){
                const u32 expectedSides = (mode == SplinePatchMode::Cad) ? 6u : 2u;
                check(plan.cellCount==1&&plan.cellDefs[0]==expectedSides,
                      mode == SplinePatchMode::Cad ? "planar CAD digon uses flat cap" : "organic digon stays a ruled two-sided cell");
                const auto p=analyticPlanPositions(lens,plan);f64 area=0;
                for(u32 t=0;t<plan.triCount;++t){
                    const auto a=p[plan.indices[t*3]],b=p[plan.indices[t*3+1]],c=p[plan.indices[t*3+2]];
                    const f64 triangleArea=cross(b-a,c-a).z*.5;
                    check(triangleArea>0,"digon has no folded or collapsed triangles");area+=triangleArea;
                }
                // x=2u, upper/lower y=+/-3u(1-u): the exact curved area is 2.
                // Any uniform chord approximation with >=2 spans has area [1.5,2).
                check(area>=1.5-1e-6&&area<2+1e-6,"ruled lens has correct analytic area bounds");
                for(const auto&point:p)check(finite(point)&&point.x>=-1e-6&&point.x<=2+1e-6&&std::abs(point.y)<=.75+1e-6&&std::abs(point.z)<1e-12,"ruled digon remains inside its exact planar enclosure");
            }
        }
        if (mode == SplinePatchMode::Cad) {
            context="RMF non-planar curved CAD digon";
            SplineCageData lens3d;
            lens3d.vertices={{"a",{0,0,0}},{"b",{2,0,0}}};
            lens3d.segments={{"lower",0,1,{2.0/3,-1,0.5},{-2.0/3,-1,0.5},""},
                             {"upper",1,0,{-2.0/3,1,0},{2.0/3,1,0},""}};
            SplineCell cell;cell.loops={{{0,false},{1,false}}};lens3d.sourceCells.push_back(cell);
            RmfRibbonPlan plan3d;
            if(check(buildRmfRibbonPlan(lens3d,{.mode=SplinePatchMode::Cad},plan3d),"non-planar CAD digon builds")&&validatePlan(lens3d,plan3d)){
                check(plan3d.cellCount==1&&plan3d.cellDefs[0]==2,"non-planar CAD digon stays a ruled two-sided cell");
            }
        }
        for (u32 n : {1u,2u,6u,17u}) for (u32 sides : {3u,4u,5u,6u}) {
            context = "RMF mode="+std::to_string(static_cast<u32>(mode))+" sides="+std::to_string(sides)+" n="+std::to_string(n);
            std::vector<Vec3d> points;
            if (sides == 4) points = {{0,0,0},{2,0,0},{2,3,0},{0,3,0}};
            else for (u32 k=0;k<sides;++k) points.push_back({std::cos(k*2*kPiD/sides),std::sin(k*2*kPiD/sides),0});
            const auto cage = polygon(points);
            SplinePatchOptions options; options.mode=mode; options.subdiv=n;
            RmfRibbonPlan plan;
            if (!check(buildRmfRibbonPlan(cage, options, plan, &error), "valid planar cage builds") || !validatePlan(cage,plan)) continue;
            if (sides == 4) {
                const u32 expectedN = mode == SplinePatchMode::Organic ? n : 1;
                check(plan.aliasCount == (expectedN+1)*(expectedN+1) && plan.triCount == 2*expectedN*expectedN,
                      "analytic rectangle has exact structured-grid counts");
                auto p = analyticPlanPositions(cage,plan); f64 area=0;
                for (u32 t=0;t<plan.triCount;++t) {
                    const auto a=p[plan.indices[t*3]],b=p[plan.indices[t*3+1]],c=p[plan.indices[t*3+2]];
                    const f64 triangleArea=cross(b-a,c-a).z*0.5;
                    check(triangleArea>0, "all planar triangles have positive area and winding"); area+=triangleArea;
                }
                check(close(area,6,1e-5), "triangles cover rectangle area exactly once");
            }
        }
        context = "RMF closed cube orientation";
        const auto cube = cubeCage(); SplinePatchOptions options; options.mode=mode;options.subdiv=6;
        RmfRibbonPlan plan;
        if (check(buildRmfRibbonPlan(cube,options,plan), "mixed-winding cube builds") && validatePlan(cube,plan)) {
            checkCpuPatch(cube, options, plan);
            const auto p=analyticPlanPositions(cube,plan); f64 volume=0;
            for(u32 t=0;t<plan.triCount;++t) volume+=dot(p[plan.indices[t*3]],cross(p[plan.indices[t*3+1]],p[plan.indices[t*3+2]]))/6;
            check(close(volume,1,1e-5), "closed-shell orientation yields positive analytic unit-cube volume");
        }
        context="RMF cap with hole";
        auto ring=polygon({{-2,-2,0},{2,-2,0},{2,2,0},{-2,2,0},{-1,-1,0},{-1,1,0},{1,1,0},{1,-1,0}});
        ring.sourceCells.clear();ring.segments.clear(); SplineCell cap;
        face(ring,{0,1,2,3},&cap);face(ring,{4,5,6,7},&cap);ring.sourceCells.push_back(cap);
        if(check(buildRmfRibbonPlan(ring,options,plan),"cap with authored hole builds")&&validatePlan(ring,plan)) {
            checkCpuPatch(ring, options, plan);
            const auto p=analyticPlanPositions(ring,plan);f64 area=0;
            for(u32 t=0;t<plan.triCount;++t) {
                const auto a=p[plan.indices[t*3]],b=p[plan.indices[t*3+1]],c=p[plan.indices[t*3+2]],center=(a+b+c)*(1.0/3);
                check(!(std::abs(center.x)<1-1e-6&&std::abs(center.y)<1-1e-6),"no triangle centroid fills hole");
                area+=std::abs(cross(b-a,c-a).z)*0.5;
            }
            check(close(area,12,1e-5),"cap covers outer minus inner analytic area");
        }
    }
    context="RMF curved narrow strip and uneven warped quad";
    for(bool rotate : {false,true}) for(bool uneven : {false,true}) {
        auto cage=polygon({{0,0,0},{10,0,0},{10,.1,0},{0,.1,0}});
        cage.segments[0].ha.z=2;cage.segments[0].hb.z=2;
        if(!uneven){cage.segments[2].ha.z=2;cage.segments[2].hb.z=2;}
        else cage.vertices[2].pos.z=.25;
        if(rotate){for(auto&v:cage.vertices)std::swap(v.pos.x,v.pos.y);for(auto&e:cage.segments){std::swap(e.ha.x,e.ha.y);std::swap(e.hb.x,e.hb.y);}}
        RmfRibbonPlan plan;SplinePatchOptions options;options.subdiv=16;
        if(check(buildRmfRibbonPlan(cage,options,plan),"curved strip builds")&&validatePlan(cage,plan)) {
            checkCpuPatch(cage, options, plan);
            check(plan.triCount>2,"curved edges receive more than a single quad");
            if(!uneven)check(std::all_of(plan.aliasEdgeFlags.begin(),plan.aliasEdgeFlags.end(),[](u32 f){return f!=0;}),
                              "parallel narrow strip keeps a single row without artificial interior controls");
        }
    }
    context="RMF twisted ruled strip with UVs";
    for (SplinePatchMode mode : {SplinePatchMode::Cad, SplinePatchMode::Organic}) {
        auto strip = polygon({{0,0,0},{100,0,0},{100,4,1},{0,4,0}});
        PatchUvTable uv;
        uv.byIndex = {{{0,0},{1,0},{1,1},{0,1}}};
        SplinePatchOptions options{.mode=mode,.subdiv=6,.patchUV=&uv};
        RmfRibbonPlan plan;
        if (check(buildRmfRibbonPlan(strip, options, plan), "ruled strip with UVs builds")) {
            const auto mesh = checkCpuPatch(strip, options, plan);
            if (mode == SplinePatchMode::Cad)
                check(std::any_of(mesh.positions.begin(), mesh.positions.end(), [](Vec3f p) {
                    return close(p.x,50) && close(p.y,2) && close(p.z,.25);
                }), "twist refinement contains the exact ruled center");
        }
    }
    context="RMF Organic 257 and LOD";
    const auto cage=polygon({{0,0,0},{1,0,0},{1,1,0},{0,1,0}});
    for(f32 lod:{0.01f,.125f,.5f,1.f,2.f}){
        SplinePatchOptions options;options.mode=SplinePatchMode::Organic;options.subdiv=257;options.lodScale=lod;
        RmfRibbonPlan plan;
        if(check(buildRmfRibbonPlan(cage,options,plan),"Organic authored subdivision builds")){
            const u32 n=std::clamp(static_cast<u32>(std::floor(257.0*static_cast<f64>(lod)+0.5)),1u,257u);
            check(plan.effectiveSubdiv==n&&plan.triCount==2*n*n&&plan.aliasCount==(n+1)*(n+1),"LOD scales full 257 subdivision with exact counts");
            check(std::all_of(plan.indices.begin(),plan.indices.end(),[&](u32 i){return i<plan.aliasCount;}),"high subdivision indices remain valid");
        }
    }
}

bool validateBvh(const CanonicalMesh& mesh,const cad::QuadPatchGpuBvh& bvh) {
    if(!check(bvh.origTris==mesh.indices.size()/3&&!bvh.nodes.empty()&&bvh.tris.size()==bvh.origTris&&bvh.normScale>0,
              "BVH preserves triangle count and finite normalization"))return false;
    std::vector<u32> seenNodes(bvh.nodes.size()),seenTris(bvh.tris.size()),todo{0};
    while(!todo.empty()){
        u32 i=todo.back();todo.pop_back();if(!check(i<bvh.nodes.size(),"BVH child in range"))return false;
        if(!check(++seenNodes[i]==1,"BVH is an acyclic tree"))return false;
        const auto& n=bvh.nodes[i];
        if(n.count){
            if(!check(n.first+n.count<=bvh.tris.size(),"BVH leaf range in bounds"))return false;
            for(u32 t=n.first;t<n.first+n.count;++t){
                ++seenTris[t];const auto&tri=bvh.tris[t];
                for(Vec3d p:std::array<Vec3d,3>{{{tri.ax,tri.ay,tri.az},{tri.bx,tri.by,tri.bz},{tri.cx,tri.cy,tri.cz}}})
                    check(finite(p)&&p.x>=n.bminX-1e-6&&p.x<=n.bmaxX+1e-6&&p.y>=n.bminY-1e-6&&p.y<=n.bmaxY+1e-6&&p.z>=n.bminZ-1e-6&&p.z<=n.bmaxZ+1e-6,"leaf bounds contain every actual triangle corner");
            }
        }else{
            if(!check(n.first+1<bvh.nodes.size(),"internal BVH has two children"))return false;
            for(u32 child:{n.first,n.first+1}){
                const auto&c=bvh.nodes[child];check(c.bminX>=n.bminX-1e-6&&c.bmaxX<=n.bmaxX+1e-6&&c.bminY>=n.bminY-1e-6&&c.bmaxY<=n.bmaxY+1e-6&&c.bminZ>=n.bminZ-1e-6&&c.bmaxZ<=n.bmaxZ+1e-6,"parent BVH bounds enclose child");todo.push_back(child);
            }
        }
    }
    check(std::all_of(seenTris.begin(),seenTris.end(),[](u32 n){return n==1;}),"each source triangle belongs to exactly one leaf");
    check(std::all_of(seenNodes.begin(),seenNodes.end(),[](u32 n){return n==1;}),"no unreachable BVH nodes");
    return true;
}
bool validateTopology(const cad::QuadPatchGpuTopo& topology) {
    const size_t n=topology.posScale.size();
    if(!check(n>0&&topology.nrmLock.size()==n&&topology.origPos.size()==n&&topology.vertTopo.size()==n&&topology.vertHard.size()==n&&topology.vertIncCount.size()==n,"quad topology parallel arrays match"))return false;
    for(size_t i=0;i<n;++i){
        const auto&v=topology.vertTopo[i];const auto&h=topology.vertHard[i];
        if(!check(v.adjStart+v.adjCount<=topology.adjData.size()&&v.diagStart+v.diagCount<=topology.diagData.size()&&h.incStart+topology.vertIncCount[i]<=topology.incSegData.size(),"vertex adjacency spans in range"))return false;
        check(finite(xyz(topology.posScale[i]))&&finite(xyz(topology.nrmLock[i])),"finite normalized vertex/normal");
        for(u32 k=0;k<v.adjCount;++k) check(topology.adjData[v.adjStart+k]<n,"adjacent vertex in range");
    }
    for(const auto&s:topology.segs)if(!check(s.a<n&&s.b<n&&s.a!=s.b,"quad segment has two distinct valid endpoints"))return false;
    check(std::all_of(topology.faceLoops.begin(),topology.faceLoops.end(),[](const auto&loop){return loop.size()==4;}),
          "every output face is a pure quad (public buildQuadPatchGpuTopo contract)");
    for(const auto&loop:topology.faceLoops){
        if(!check(loop.size()>=3,"surface loop has enough edges to validate geometry"))return false;
        for(size_t k=0;k<loop.size();++k){
            const auto&a=loop[k];const auto&b=loop[(k+1)%loop.size()];
            if(!check(a.segIdx<topology.segs.size()&&b.segIdx<topology.segs.size(),"face edge refs in bounds"))return false;
            const auto&sa=topology.segs[a.segIdx];const auto&sb=topology.segs[b.segIdx];
            check((a.rev?sa.a:sa.b)==(b.rev?sb.b:sb.a),"oriented quad loop is closed and contiguous");
        }
    }
    return true;
}
bool sameCage(const SplineCageData&a,const SplineCageData&b){
    SplineAuthoringBlob ba,bb;ba.type=bb.type=SplineShapeType::SplinePatch;ba.data=a;bb.data=b;
    std::vector<u8> xa,xb;return encodeSplineBlob(ba,xa)&&encodeSplineBlob(bb,xb)&&xa==xb;
}
void quadTests(JobSystem&jobs){
    context="Quad patch invalid/degenerate input";std::string error;cad::QuadPatchGpuBvh bvh;
    check(!cad::buildQuadPatchGpuBvh({},bvh,&error)&&!error.empty(),"empty polygon mesh fails with reason");
    CanonicalMesh deg;deg.positions={{0,0,0},{0,0,0},{0,0,0}};deg.indices={0,1,2};
    SplineCageData empty;cad::QuadSplinePatchParams params;
    check(!cad::convertMeshToQuadSplinePatch(deg,params,empty,&jobs,nullptr,&error),"collapsed triangle cannot invent a quad cage");
    context="Quad proxy reduction";
    for (const auto& source : {primitives::makePlane(2,2,32,32), primitives::makeHeroTorusKnot(3,128,24)}) {
        cad::QuadPatchGpuTopo topology;
        if (!check(cad::buildQuadPatchGpuBvh(source,bvh,&error) &&
                   cad::buildQuadPatchGpuTopo(source,bvh,params,topology,&jobs,&error),
                   "dense proxy builds from the original BVH") || !validateTopology(topology)) continue;
        check(topology.proxyTris >= 12 && topology.proxyTris <= params.targetCells &&
              topology.faceLoops.size() <= 2 * params.targetCells, "coarse cages reduce dense inputs near the target");
        if (source.bounds.min.y == source.bounds.max.y) {
            for (double x : {-1.0, 1.0}) for (double z : {-1.0, 1.0}) {
                check(std::any_of(topology.posScale.begin(), topology.posScale.end(), [&](const auto& v) {
                    const auto p = xyz(v) * topology.normScale + topology.normCenter;
                    return close(p.x,x,1e-5) && close(p.z,z,1e-5);
                }), "boundary reduction retains each sheet corner");
            }
        }
    }
    for(const std::string&shape:std::vector<std::string>{"plane","cube","sphere","torus"}){
        CanonicalMesh mesh=shape=="plane"?primitives::makePlane(2,2,8,8):shape=="cube"?primitives::makeCube(2,2,2):shape=="sphere"?primitives::makeSphere(1,24,16):primitives::makeTorus(1,.3f,24,12);
        context="Quad BVH "+shape;
        if(!check(cad::buildQuadPatchGpuBvh(mesh,bvh,&error),"source mesh BVH builds")||!validateBvh(mesh,bvh))continue;
        for(bool organic:{false,true})for(u32 cells:{6u,48u,160u}){
            context="Quad "+shape+" organic="+std::to_string(organic)+" cells="+std::to_string(cells);
            params.targetCells=cells;params.organicMode=organic;params.subdiv=4;
            cad::QuadPatchGpuTopo topology;
            if(!check(cad::buildQuadPatchGpuTopo(mesh,bvh,params,topology,&jobs,&error),"quad topology builds")||!validateTopology(topology))continue;
            if(shape=="cube"){
                check(std::count_if(topology.vertHard.begin(),topology.vertHard.end(),[](const auto&v){return v.lockType==2;})==8,
                      "analytic cube preserves all eight pinned crease intersections");
                for(const auto&segment:topology.segs){
                    const auto a=xyz(topology.posScale[segment.a])*topology.normScale+topology.normCenter;
                    const auto b=xyz(topology.posScale[segment.b])*topology.normScale+topology.normCenter;
                    const std::array<f64,3> av{a.x,a.y,a.z},bv{b.x,b.y,b.z};
                    unsigned commonPlanes=0;
                    for(size_t axis=0;axis<3;++axis)if(close(std::abs(av[axis]),1,1e-5)&&close(av[axis],bv[axis],1e-5))++commonPlanes;
                    check((segment.isHard!=0)==(commonPlanes==2),"only actual cube ridges are creases; face-internal patch seams stay smooth");
                }
            }
            std::vector<Vec4f> serialPositions,serialHandles,parallelPositions,parallelHandles;
            cad::solveQuadPatchCpu(bvh,topology,nullptr,serialPositions,serialHandles);
            cad::solveQuadPatchCpu(bvh,topology,&jobs,parallelPositions,parallelHandles);
            check(serialPositions.size()==topology.posScale.size()&&serialHandles.size()==topology.segs.size()*2,"solver output dimensions match topology");
            check(serialPositions.size()==parallelPositions.size()&&serialHandles.size()==parallelHandles.size()&&
                  std::memcmp(serialPositions.data(),parallelPositions.data(),serialPositions.size()*sizeof(Vec4f))==0&&
                  std::memcmp(serialHandles.data(),parallelHandles.data(),serialHandles.size()*sizeof(Vec4f))==0,"serial and threaded solves are bit-identical");
            SplineCageData cage;
            if(!check(cad::assembleQuadSplinePatch(topology,serialPositions,serialHandles,cage),"solved arrays assemble a native cage"))continue;
            for(size_t i=0;i<cage.vertices.size();++i){
                const auto&p=cage.vertices[i].pos;check(finite(p),"fitted vertex finite");
                if(shape=="plane")check(std::abs(p.y)<1e-6&&std::abs(p.x)<=1.00001&&std::abs(p.z)<=1.00001,"planar remesh remains on exact bounded plane");
                if(shape=="sphere")check(std::abs(length(p)-1)<.025,"sphere fit stays within source tessellation chord error");
                if(topology.vertHard[i].lockType==2)check(length(xyz(serialPositions[i])-xyz(topology.posScale[i]))<1e-12,"pinned crease corner does not drift");
            }
            for(const auto&s:cage.segments){check(finite(s.ha)&&finite(s.hb),"fitted cubic handles finite");if(shape=="plane")check(std::abs(s.ha.y)<1e-6&&std::abs(s.hb.y)<1e-6,"planar cubic handles cannot introduce a fold out of plane");}
            cad::QuadSplinePatchStats stats;SplineCageData pipeline;
            if(check(cad::convertMeshToQuadSplinePatch(mesh,params,pipeline,&jobs,&stats,&error,{},&bvh),"end-to-end conversion uses cached original BVH")){
                check(sameCage(cage,pipeline),"staged and end-to-end solvers produce identical native cage bytes");
                check(stats.inputTris==mesh.indices.size()/3&&stats.outVerts==cage.vertices.size()&&stats.outSegments==cage.segments.size()&&stats.outCells==cage.sourceCells.size(),"reported counts describe actual output");
            }
            if(shape=="plane"&&cells==6){
                SplineCageData fallback;unsigned calls=0;
                auto unavailable=[&](const auto&,const auto&,auto&,auto&){++calls;return false;};
                check(cad::convertMeshToQuadSplinePatch(mesh,params,fallback,&jobs,nullptr,&error,unavailable,&bvh)&&calls==1&&sameCage(cage,fallback),"unavailable GPU callback uses exact real CPU fallback");
                auto truncated=[](const auto&,const auto&,auto&,auto&){return true;};
                check(!cad::convertMeshToQuadSplinePatch(mesh,params,fallback,&jobs,nullptr,&error,truncated,&bvh),"successful callback with missing arrays fails assembly");
                auto fewer=serialPositions;fewer.pop_back();
                check(!cad::assembleQuadSplinePatch(topology,fewer,serialHandles,fallback),"truncated solved position buffer rejected");
                auto fewerHandles=serialHandles;fewerHandles.pop_back();
                check(!cad::assembleQuadSplinePatch(topology,serialPositions,fewerHandles,fallback),"truncated solved handle buffer rejected");
            }
        }
    }
}

// Exercise the public surface builder with independent analytic surfaces and
// measured boundary samples. No test handles or derivative exports in WASM.
namespace formula {
using namespace surface_builder;
using Edges = std::vector<CubicEdge>;
using Curve = std::function<Vec3d(f64)>;
using Shape = std::function<Vec3d(f64, f64)>;
using Distance = std::function<f64(Vec3d)>;
using Normal = std::function<Vec3d(Vec3d)>;
constexpr f64 pi = std::numbers::pi_v<f64>, r = 50.0;
constexpr f64 quarter = pi / 4, half = pi / 2;

f64 degrees(f64 cosine) { return std::acos(std::clamp(cosine, -1.0, 1.0)) * 180 / pi; }

CubicEdge fit(const Curve& curve) {
    // Fit the midpoint and estimate the two independent endpoint tangents.
    constexpr f64 h = 1e-6;
    const auto a = curve(0), b = curve(1), d = (curve(h) - a) * (1 / h), e = (b - curve(1 - h)) * (1 / h);
    const auto u = normalize(d), v = normalize(e);
    const auto rhs = (curve(.5) - (a + (b - a) * .5)) * (8.0 / 3);
    const f64 c = dot(u, v), det = 1 - c * c;
    f64 x = length(d) / 3, y = length(e) / 3;
    if (det > 1e-6) {
        const f64 p = dot(rhs, u), q = -dot(rhs, v);
        const f64 s = (p + c*q) / det, t = (q + c*p) / det;
        if (s > 1e-6 && t > 1e-6 && std::max(s, t) < 2 * length(b - a)) { x = s; y = t; }
    } else if (c < -.999 && dot(rhs, u) > 2e-6) {
        x = y = .5 * dot(rhs, u);
    }
    return {{a, a + u*x, b - v*y, b}};
}

Edges polygonOn(const Shape& shape, std::initializer_list<Vec2d> polygon) {
    Edges result;
    for (size_t i = 0; i < polygon.size(); ++i) {
        const auto a = polygon.begin()[i], b = polygon.begin()[(i + 1) % polygon.size()];
        result.push_back(fit([&](f64 t) { return shape(a.x + (b.x-a.x)*t, a.y + (b.y-a.y)*t); }));
    }
    return result;
}

Edges rectangle(const Shape& shape, f64 u, f64 v, f64 bottom = 0, f64 left = 0) {
    return polygonOn(shape, {{left,bottom},{u,bottom},{u,v},{left,v}});
}

Vec3d roundPoint(f64 a, f64 z, f64 radius = r) { return {radius * std::cos(a), radius * std::sin(a), z}; }
Vec3d sphere(f64 u, f64 v) { return roundPoint(u, r * std::sin(v), r * std::cos(v)); }
CubicEdge greatArc(Vec3d a, Vec3d b) {
    a = normalize(a); b = normalize(b);
    const f64 angle = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
    return fit([&](f64 t) {
        return (a * std::sin((1-t) * angle) + b * std::sin(t * angle)) * (r / std::sin(angle));
    });
}

Edges sphericalPolygon(const std::vector<Vec3d>& points) {
    Edges edges;
    for (size_t i = 0; i < points.size(); ++i)
        edges.push_back(greatArc(points[i], points[(i + 1) % points.size()]));
    return edges;
}

SurfacePatch patch(const Edges& edges) {
    SurfacePatch result;
    std::string error;
    const bool ok = SurfacePatch::make(edges, {}, result, &error);
    check(ok, error.c_str());
    return result;
}

Vec3d patchNormal(const SurfacePatch& surface, f64 u, f64 v) {
    constexpr f64 h = 1e-6;
    const auto du = surface.evaluate(std::min(1., u+h), v) - surface.evaluate(std::max(0., u-h), v);
    const auto dv = surface.evaluate(u, std::min(1., v+h)) - surface.evaluate(u, std::max(0., v-h));
    return normalize(cross(du,dv));
}

void seam(const char* name, const SurfacePatch& a, u32 i, bool reverseA,
          const SurfacePatch& b, u32 j, bool reverseB, bool smooth = true) {
    context = name;
    if (!check(i < a.edges.size() && j < b.edges.size(), "Missing seam edge")) return;
    const auto transverse = [](const SurfacePatch& side, u32 k, f64 t) {
        if (!side.sides.empty()) {
            f64 values[10];
            side.sides[k].crossField.evalDirInto(t, values);
            return Vec3d{values[3],values[4],values[5]};
        }
        const Vec2d uv[]{{t,0},{1,t},{1-t,1},{0,1-t}};
        const auto tangent = spline_sampling::cubicDerivative(side.edges[k].cp.data(), t);
        return normalize(cross(patchNormal(side,uv[k].x,uv[k].y), tangent));
    };
    f64 maximum = 0;
    for (u32 k = 1; k < 10; ++k) {
        const f64 t = k / 10.;
        const auto x = transverse(a,i,reverseA ? 1-t : t), y = transverse(b,j,reverseB ? 1-t : t);
        maximum = std::max(maximum, length(cross(x,y)));
    }
    check((maximum <= 1e-5) == smooth, "Cross-boundary tangent continuity");
}

struct Shell {
    struct Incident { Vec3d normal; u32 count; };
    std::map<std::array<i64,3>,u32> boundary;
    std::map<std::pair<u32,u32>, Incident> edges;
    u32 next = 0;
    f64 dihedral = 0;

    void append(const SurfaceCellBuildOutput& mesh, const Normal& normal, f64 limit) {
        const auto& ix = mesh.indices;
        const auto& uv = mesh.uv;
        std::vector<u32> ids(mesh.positions.size()/3);
        const auto point = [&](u32 i) {
            return Vec3d{mesh.positions[i*3],mesh.positions[i*3+1],mesh.positions[i*3+2]};
        };
        for (u32 i = 0; i < ids.size(); ++i) {
            if (i >= mesh.boundaryCount) { ids[i] = next++; continue; }
            const auto p = point(i);
            const std::array<i64,3> key{std::llround(p.x*1e6),std::llround(p.y*1e6),std::llround(p.z*1e6)};
            const auto [it,added] = boundary.try_emplace(key,next);
            if (added) ++next;
            ids[i] = it->second;
        }
        f64 angle = 0;
        bool winding = true, manifold = true;
        for (size_t t = 0; t < ix.size(); t += 3) {
            const auto a = ix[t], b = ix[t+1], c = ix[t+2];
            if (!check(std::max({a,b,c}) < ids.size(), "Triangle indices in range")) return;
            winding &= (uv[2*b]-uv[2*a])*(uv[2*c+1]-uv[2*a+1]) > (uv[2*b+1]-uv[2*a+1])*(uv[2*c]-uv[2*a]);
            const auto p = point(a), q = point(b), s = point(c);
            const auto n = normalize(cross(q-p,s-p));
            if (normal) {
                const auto ref = normalize(normal((p+q+s)*(1./3)));
                angle = std::max(angle, degrees(std::abs(dot(n,ref))));
            }
            for (size_t k = 0; k < 3; ++k) {
                const auto x = ids[ix[t+k]], y = ids[ix[t+(k+1)%3]];
                auto& incident = edges[std::minmax(x,y)];
                if (incident.count++) dihedral = std::max(dihedral, degrees(dot(incident.normal,n)));
                else incident.normal = n;
                manifold &= incident.count <= 2;
            }
        }
        check(manifold, "At most two faces on each edge");
        check(winding, "Positive triangle UV winding");
        check(dihedral <= 60, "No fold over 60 degrees");
        if (normal) check(angle <= limit, "Face normals match analytic normals");
    }
};

SurfaceCellBuildOutput tessellate(const char* name, Edges edges, i32 angle, Shell& shell,
                                 const Normal& normal = {}, f64 limit = 0) {
    context = name;
    for (size_t i = 0; i < edges.size(); ++i) edges[(i+1)%edges.size()].cp[0] = edges[i].cp[3];
    SurfaceCellBuildInput input;
    input.edges = std::move(edges);
    input.angleMax = angle;
    std::vector<std::vector<EdgeSamplePoint>> storage(input.edges.size());
    std::vector<spline_sampling::AdaptiveBreak> scratch;
    for (size_t i = 0; i < input.edges.size(); ++i) {
        const auto& cp = input.edges[i].cp;
        for (const auto& k : spline_sampling::segmentKnots(cp.data(),cp[1]-cp[0],cp[2]-cp[3],angle,scratch))
            storage[i].push_back({k.t, spline_sampling::cubicPoint(cp.data(),k.t)});
        input.samples.emplace_back(storage[i]);
    }
    SurfaceCellBuildOutput out;
    std::string error;
    const bool built = buildSurfaceCell(input, out, &error);
    if (!check(built, error.c_str()) ||
        !check(!out.indices.empty() && out.indices.size()%3 == 0 && 3*out.uv.size() == 2*out.positions.size(),
               "Populated mesh with UVs")) return {};
    size_t index = 0;
    bool exact = true;
    for (const auto& side : storage) {
        for (size_t i = 0; i + 1 < side.size(); ++i, ++index) {
            const auto p = side[i].p;
            exact &= index < out.boundaryCount && out.positions[3*index] == p.x &&
                     out.positions[3*index+1] == p.y && out.positions[3*index+2] == p.z;
        }
    }
    check(exact && index == out.boundaryCount, "Every input boundary point retained in order at Float64 precision");
    shell.append(out,normal,limit);
    return out;
}

SurfaceCellBuildOutput shape(const char* name, const Edges& edges, const Distance& distance, f64 limit,
           const Normal& normal = {}, f64 angleLimit = 0, i32 angle = 8) {
    Shell shell;
    auto mesh = tessellate(name,edges,angle,shell,normal,angleLimit);
    bool accurate = true;
    for (size_t i = 0; i < mesh.positions.size(); i += 3) {
        const Vec3d p{mesh.positions[i],mesh.positions[i+1],mesh.positions[i+2]};
        accurate &= finite(p) && std::abs(distance(p)) <= limit;
    }
    check(accurate, "Mesh vertices match analytic surface");
    return mesh;
}


void analyticCases() {
    const auto sphereDistance = [](Vec3d p) { return length(p) - r; };
    const auto sphereNormal = [](Vec3d p) { return p; };
    const auto octant = sphericalPolygon({{r,0,0},{0,r,0},{0,0,r}});
    const auto mesh = shape("Sphere octant", octant, sphereDistance, .1, sphereNormal, 3);
    check(mesh.boundaryCount >= 9 && mesh.indices.size() >= 36, "Octant preserves a curved contour and interior");
    const auto lat = rectangle(sphere,half,quarter);
    shape("Sphere latitude/longitude 90x45", lat, sphereDistance, .05, sphereNormal, 3);
    shape("Projected cube face", sphericalPolygon({{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}}),
          sphereDistance,.05,sphereNormal,4);
    for (const auto width : {half, 2*pi/3}) {
        const Edges lune{fit([](f64 t){return sphere(0,-half+pi*t);}),
                         fit([&](f64 t){return sphere(width,half-pi*t);})};
        shape(width == half ? "Sphere lune 90" : "Sphere lune 120",lune,sphereDistance,
              width == half ? 1.1 : 1.3, sphereNormal,width == half ? 6 : 9);
    }
    for (const bool dodecahedron : {false,true}) {
        std::vector<Vec3d> points;
        for (u32 i = 0; i < 5; ++i) {
            const f64 a = 2*pi*i/5, d = .607062;
            points.push_back(dodecahedron ? roundPoint(a,std::sqrt(1-d*d),d) : sphere(a,quarter));
        }
        shape(dodecahedron ? "Dodecahedron face" : "Pentagonal cap", sphericalPolygon(points),
              sphereDistance, dodecahedron ? .15 : .2, sphereNormal, 3);
    }
    const Edges narrow{fit([](f64 t){return sphere(.18*t,0);}),
                       fit([](f64 t){return sphere(.18,half*t);}),
                       fit([](f64 t){return sphere(0,half*(1-t));})};
    shape("Narrow sphere triangle",narrow,sphereDistance,.35,sphereNormal,8,10);
    const auto cap = patch({fit([](f64 t){return sphere(half*t,quarter);}),
                            greatArc(sphere(half,quarter),sphere(.3,1.3)),
                            greatArc(sphere(.3,1.3),sphere(0,quarter))});
    seam("Sphere quad/triangle seam",patch(lat),2,true,cap,0,false);

    const auto cylinder = [](f64 u, f64 z){return roundPoint(u,z);};
    const auto cylinderDistance = [](Vec3d p){return std::hypot(p.x,p.y)-r;};
    const auto cylinderNormal = [](Vec3d p){return Vec3d{p.x,p.y,0};};
    shape("Cylinder 90",rectangle(cylinder,half,80),cylinderDistance,.05,cylinderNormal,3);
    shape("Cylinder 120",rectangle(cylinder,2*pi/3,80),cylinderDistance,.12,cylinderNormal,3);
    const auto cut = [](f64 h, f64 slope) {
        return Edges{fit([](f64 t){return roundPoint(half*t,0);}),
                     fit([&](f64 t){return Vec3d{0,r,h*t};}),
                     fit([&](f64 t){return roundPoint(half*(1-t),h+slope*std::cos(half*(1-t)));}),
                     fit([&](f64 t){return Vec3d{r,0,(h+slope)*(1-t)};})};
    };
    shape("Oblique cylinder cut",cut(80,35),cylinderDistance,.08,cylinderNormal,3);
    const Edges continuation{fit([](f64 t){return roundPoint(half*t,60+25*std::cos(half*t));}),
                             fit([](f64 t){return Vec3d{0,r,60+70*t};}),
                             fit([](f64 t){return roundPoint(half*(1-t),120+10*std::sin(half*(1-t)));}),
                             fit([](f64 t){return Vec3d{r,0,85+35*(1-t)};})};
    seam("Oblique cylinder continuation",patch(cut(60,25)),2,true,patch(continuation),0,false);
    const auto kink = [](f64 u, f64 t) {
        return roundPoint(u,50 + 50*std::cos(pi/360)*t,r - 50*std::sin(pi/360)*t);
    };
    seam("Half-degree cone crease",patch(rectangle(cylinder,half,50)),2,true,
         patch(rectangle(kink,half,1)),0,false,false);

    const auto torus = [](f64 u,f64 v){return roundPoint(u,20*std::sin(v),60+20*std::cos(v));};
    const auto torDistance = [](Vec3d p){return std::hypot(std::hypot(p.x,p.y)-60,p.z)-20;};
    const auto torNormal = [](Vec3d p){return p-normalize(Vec3d{p.x,p.y,0})*60;};
    const auto tor = [&](const char* name,const Edges& e,f64 limit,f64 normal) {
        shape(name,e,torDistance,limit,torNormal,normal);
    };
    const auto outer = rectangle(torus,half,quarter,-quarter);
    tor("Outer torus",outer,.05,3);
    tor("Top torus",rectangle(torus,half,3*quarter,quarter),.05,3);
    tor("Inner saddle",rectangle(torus,half,5*quarter,3*quarter),.05,3);
    tor("Wide torus",rectangle(torus,2*pi/3,pi/3,-pi/3),.2,4);
    tor("Diagonal torus",polygonOn(torus,{{0,0},{quarter,quarter},{0,half},{-quarter,quarter}}),.25,3);
    tor("Diagonal saddle",polygonOn(torus,{{0,pi},{quarter,5*quarter},{0,3*half},{-quarter,5*quarter}}),.3,8);
    auto skew = polygonOn(torus,{{.1,-.3},{1.2,.2},{.9,1.3},{-.2,.7}});
    tor("Skewed torus",skew,.15,6);
    tor("Outer to inner",rectangle(torus,2*pi/3,pi),.6,6);
    tor("Triangle torus",polygonOn(torus,{{0,-.4},{1.1,-.3},{.5,.9}}),.4,7);
    tor("Pentagon torus",polygonOn(torus,{{0,-.5},{.7,-.4},{.9,.2},{.3,.7},{-.3,.2}}),.3,9);
    seam("Collinear torus seam",patch(outer),1,false,patch(rectangle(torus,pi,quarter,-quarter,half)),3,true);

    const auto thin = rectangle([](f64 u,f64 v){return roundPoint(u,std::sin(v),100+std::cos(v));},pi/3,5*pi/6);
    shape("Thin torus 100:1", thin, [](Vec3d p){return std::hypot(std::hypot(p.x,p.y)-100,p.z)-1;},.02,{},0,10);
    const auto thinPatch = patch(thin);
    const auto transform = [](Vec3d p) {
        const auto x = std::cos(.73)*p.x-std::sin(.73)*p.y, y = std::sin(.73)*p.x+std::cos(.73)*p.y;
        const auto z = -std::sin(-1.12)*x+std::cos(-1.12)*p.z;
        return Vec3d{std::cos(-1.12)*x + std::sin(-1.12)*p.z,
                     std::cos(2.41)*y - std::sin(2.41)*z,
                     std::sin(2.41)*y + std::cos(2.41)*z} * 3.7 + Vec3d{1234.5,-678.9,420.1};
    };
    const auto base = patch(skew);
    Edges moved = skew;
    for (auto& e : moved) for (auto& p : e.cp) p = transform(p);
    const auto rigid = patch(moved);
    const auto cyclic = patch({skew[1],skew[2],skew[3],skew[0]});
    std::reverse(skew.begin(),skew.end());
    for (auto& e : skew) std::reverse(e.cp.begin(),e.cp.end());
    const auto reversed = patch(skew);
    if (base.n && cyclic.n && rigid.n && reversed.n && thinPatch.n) {
        for (u32 i = 1; i < 8; ++i) for (u32 j = 1; j < 8; ++j) {
            const auto u = i/8., v = j/8.;
            const auto t = thinPatch.evaluate(u,v), radial = normalize(t-normalize(Vec3d{t.x,t.y,0})*100);
            check(degrees(std::abs(dot(patchNormal(thinPatch,u,v),radial))) < 1.5, "Thin torus analytic normal");
            const auto p = base.evaluate(u,v);
            check(length(rigid.evaluate(u,v)-transform(p)) < 1e-10, "Rigid transform and scale invariance");
            check(length(cyclic.evaluate(v,1-u)-p) < 1e-10, "Cyclic invariance");
            check(length(reversed.evaluate(v,u)-p) < 1e-10, "Loop reversal invariance");
        }
    }
    shape("Cone",rectangle([](f64 u,f64 s){return roundPoint(u,60*s,40-20*s);},half,1),
          [](Vec3d p){return (std::hypot(p.x,p.y)-(40-p.z/3))/std::hypot(1.,1./3);},.05);
    shape("Goblet",rectangle([](f64 u,f64 s){return roundPoint(u,60*s,20+12*std::sin(pi*s));},half,1),
          [](Vec3d p){return std::hypot(p.x,p.y)-(20+12*std::sin(pi*p.z/60));},.25);
    const auto arch = [](f64 u,f64 v){return Vec3d{std::cos(.94*pi*v)+50*u*.3,50*u,std::sin(.94*pi*v)+50*u*.2};};
    shape("Rolled arch",rectangle(arch,1,1),
          [](Vec3d p){return std::hypot(p.x-.3*p.y,p.z-.2*p.y)-1;},.05,{},0,4);
    const auto helix = [](f64 t){return roundPoint(1.2*t,30*t,40);};
    const auto sweep = [&](f64 t, f64 a) {
        const auto tangent = normalize(Vec3d{-48*std::sin(1.2*t),48*std::cos(1.2*t),30});
        const auto n = Vec3d{-std::cos(1.2*t),-std::sin(1.2*t),0};
        return helix(t)+(n*(10*std::cos(a))+cross(tangent,n)*(10*std::sin(a)));
    };
    shape("Helix sweep",rectangle(sweep,1,half),[&](Vec3d p) {
        f64 best = std::numeric_limits<f64>::infinity();
        for (int i = 0; i <= 120; ++i) best = std::min(best,length(p-helix(i/120.)));
        return best-10;
    },.05);
}


CubicEdge handles(Vec3d a, Vec3d ha, Vec3d hb, Vec3d b) {
    return {{a,a+ha,b+hb,b}};
}
CubicEdge reversed(CubicEdge edge) {
    std::reverse(edge.cp.begin(),edge.cp.end());
    return edge;
}

void deformationCases() {
    const f64 h = 27.61423749153968;
    const Vec3d equator[]{{r,0,0},{0,0,r},{-r,0,0},{0,0,-r}};
    const Vec3d bottom{0,-r,0};
    for (const bool inverted : {false, true}) {
        const auto name = inverted ? "Inverted-pole sphere bowl" : "Stretched sphere";
        const auto top = inverted ? Vec3d{0,-26.457,0} : Vec3d{2.5030771548446116,162.37557933432515,-2.896803192006569};
        const auto meridian = [&](size_t i, bool upper) {
            return handles(equator[i],{0,upper ? h : -h,0},equator[i]*(h/r),upper ? top : bottom);
        };
        Shell shell;
        SurfacePatch patches[8];
        for (size_t i = 0; i < 4; ++i) {
            const size_t j = (i+1)%4;
            const auto edge = handles(equator[i],equator[j]*(h/r),equator[i]*(h/r),equator[j]);
            const Edges north{edge,meridian(j,true),reversed(meridian(i,true))};
            const Edges south{reversed(edge),meridian(i,false),reversed(meridian(j,false))};
            tessellate(name,north,10,shell);
            tessellate(name,south,10,shell);
            patches[i] = patch(north);
            patches[i+4] = patch(south);
        }
        check(shell.dihedral < (inverted ? 28 : 20), "No folds on rim and inter-octant seams");
        check(std::all_of(shell.edges.begin(),shell.edges.end(),[](const auto& edge){return edge.second.count == 2;}),
              "All sphere boundaries share exactly two incident faces");
        seam(name,patches[0],1,false,patches[1],2,true);
        if (inverted) seam(name,patches[0],0,false,patches[4],0,true);
        else if (patches[0].n) {
            Vec3d previous{};
            for (u32 i = 1; i <= 9; ++i) {
                const auto n = patchNormal(patches[0],.001*i,.99);
                if (i > 1) check(degrees(dot(previous,n)) < 5,"No kink near the stretched apex");
                previous = n;
            }
        }
    }

    const Vec3d a{35,44,40}, b{33,52,-7};
    const Vec3d c{31.65456805793241,51.6,-6.889036540860404}, d{33.65848898180109,43.6,39.84884382893534};
    const Edges rim{
        handles(a,{2.8357279561649746,-.17899916038919778,-15.973346745726282},
                  {1.191296259609619,-5.61039273331006,15.176478728607032},b),
        handles(b,{-.30661606134992486,.581040149647501,.0065112419000936264},
                  {.2392733168897557,.5500000000000028,-.0598183292224399},c),
        handles(c,{1.1873092829365717,-5.588584476028853,15.09107951003714},
                  {2.792692557544264,-.22809516208386318,-15.891239770181295},d),
        handles(d,{0,.55,0},{-.3701586297397744,.2707342306169285,-.09318216162650983},a)
    };
    for (const auto angle : {10,2}) {
        Shell shell;
        const auto mesh = tessellate("Curved rim 48 x 1.7",rim,angle,shell);
        check(shell.dihedral < std::max(1.5*angle,6.), "Long rim dihedral");
        f64 lo = a.x, hi = a.x;
        for (size_t i = 0; i < mesh.positions.size(); i += 3) {
            lo = std::min(lo,mesh.positions[i]);
            hi = std::max(hi,mesh.positions[i]);
        }
        check(hi-lo < 10,"Long rim remains narrow");
    }
    const auto side = patch(rim);
    if (side.n) for (const auto u : {0.,1.}) {
        const auto n = patchNormal(side,u,.05), adjacent = patchNormal(side,u == 0 ? .01 : .99,.05);
        check(degrees(dot(n,adjacent)) < 5,"Long rim boundary normals");
    }

    for (const auto turn : {quarter,half}) {
        const Vec3d corners[]{{0,-1,0},{100,-std::cos(turn),-std::sin(turn)},
                              {100,std::cos(turn),std::sin(turn)},{0,1,0}};
        Edges strip;
        for (size_t i = 0; i < 4; ++i) {
            const auto p = corners[i], q = corners[(i+1)%4];
            strip.push_back({{p,p+(q-p)*(1./3),p+(q-p)*(2./3),q}});
        }
        Shell shell;
        const auto mesh = tessellate("Twisted strip 100 x 2",strip,10,shell);
        check(mesh.indices.size() >= 18, "Twist subdivides even when the edges are straight");
    }
}

void checks() {
    const auto start = std::chrono::steady_clock::now();
    analyticCases();
    deformationCases();
    context = "Analytic surface suite";
    check(std::chrono::steady_clock::now()-start < std::chrono::seconds(2),"Surface test latency budget");
}
} // namespace formula
} // namespace
int runSurfaceCoverage(JobSystem&jobs){
    assertions=0;failures=0;
    std::printf("[Surface coverage] Real CPU RMF topology and quad fitting; no GPU shader qualification\n");
    rmfTests();quadTests(jobs);formula::checks();
    std::printf("[Surface coverage] %u assertions, %d failures\n",assertions,failures);
    return failures;
}
unsigned surfaceCoverageAssertionCount(){return assertions;}
