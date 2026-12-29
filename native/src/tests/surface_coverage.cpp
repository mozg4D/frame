#include "tests/surface_coverage.hpp"
#include "geometry/primitives.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/rmf_ribbon_plan.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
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
} // namespace
int runSurfaceCoverage(JobSystem&jobs){
    assertions=0;failures=0;
    std::printf("[Surface coverage] Real CPU RMF topology and quad fitting; no GPU shader qualification\n");
    rmfTests();quadTests(jobs);
    std::printf("[Surface coverage] %u assertions, %d failures\n",assertions,failures);
    return failures;
}
unsigned surfaceCoverageAssertionCount(){return assertions;}
