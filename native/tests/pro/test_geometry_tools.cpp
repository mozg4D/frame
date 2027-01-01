// Standalone portable C++23 geometry contract suite. No CMake registration required.
// All checks stay active under NDEBUG; a failing case does not suppress later cases.
#include "tests/generator_fixture.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "editor/uv_edit.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
using namespace frame;
constexpr double testPi = std::numbers::pi_v<double>;

struct AbortCase {};
struct Test {
    std::string name;
    size_t passed = 0, failed = 0;
    bool check(bool ok, const char* expression, int line) {
        if (ok) { ++passed; return true; }
        ++failed;
        std::cout << "  ASSERT " << name << ':' << line << " " << expression << '\n';
        return false;
    }
    void near(double actual, double expected, double tolerance, const char* expression, int line) {
        const bool ok = std::isfinite(actual) && std::isfinite(expected) &&
                        std::isfinite(tolerance) && tolerance >= 0 &&
                        std::abs(actual - expected) <= tolerance;
        if (check(ok, expression, line)) return;
        std::cout << std::setprecision(17) << "    actual=" << actual << " expected=" << expected
                  << " tolerance=" << tolerance << " delta=" << actual - expected << '\n';
    }
    void note(const std::string& value) const { std::cout << "  NOTE " << name << " " << value << '\n'; }
};
#define CHECK(expression) t.check(static_cast<bool>(expression), #expression, __LINE__)
#define REQUIRE(expression) do { if (!CHECK(expression)) throw AbortCase{}; } while (false)
#define NEAR(actual, expected, tolerance) t.near(static_cast<double>(actual), static_cast<double>(expected), static_cast<double>(tolerance), #actual " ~= " #expected, __LINE__)

struct Suite {
    std::vector<std::pair<std::string, std::function<void(Test&)>>> cases;
    void add(std::string name, std::function<void(Test&)> body) {
        if (std::any_of(cases.begin(), cases.end(), [&](const auto& item) { return item.first == name; }))
            throw std::runtime_error("Duplicate test name: " + name);
        cases.emplace_back(std::move(name), std::move(body));
    }
    int run(std::string_view filter) const {
        struct Counts { size_t good = 0, bad = 0, assertionsGood = 0, assertionsBad = 0; } total;
        std::map<std::string, Counts> groups;
        const auto started = std::chrono::steady_clock::now();
        for (const auto& [name, body] : cases) {
            if (!filter.empty() && name.find(filter) == std::string::npos) continue;
            Test t{name};
            try { body(t); }
            catch (const AbortCase&) {}
            catch (const std::exception& e) { t.check(false, "unexpected exception", __LINE__); t.note(e.what()); }
            catch (...) { t.check(false, "unexpected non-standard exception", __LINE__); }
            if (t.passed + t.failed == 0) t.check(false, "case executed at least one assertion", __LINE__);
            auto& g = groups[name.substr(0, name.find('/'))];
            for (Counts* p : {&total, &g}) {
                ++(t.failed ? p->bad : p->good);
                p->assertionsGood += t.passed; p->assertionsBad += t.failed;
            }
            std::cout << (t.failed ? "FAIL " : "PASS ") << name << " checks=" << t.passed
                      << "/" << t.passed + t.failed << '\n';
        }
        for (const auto& [name, g] : groups)
            std::cout << "GROUP " << name << " cases_pass=" << g.good << " cases_fail=" << g.bad
                      << " assertions_pass=" << g.assertionsGood << " assertions_fail=" << g.assertionsBad << '\n';
        std::cout << "TOTAL cases_pass=" << total.good << " cases_fail=" << total.bad
                  << " assertions_pass=" << total.assertionsGood << " assertions_fail=" << total.assertionsBad
                  << " elapsed_seconds=" << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() << '\n';
        if (total.good + total.bad == 0) { std::cerr << "No test cases matched.\n"; return 2; }
        return total.bad ? 1 : 0;
    }
};

// Independent double-precision triangle integrals and incidence maps. These do
// not call Frame's LogicalMeshTopology, volume, triangulation or normal kernels.
Vec3d d3(Vec3f p) { return {p.x, p.y, p.z}; }
double dDot(Vec3d a, Vec3d b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3d dCross(Vec3d a, Vec3d b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
double dLength(Vec3d a) { return std::sqrt(dDot(a, a)); }
bool finite3(Vec3d a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
void vecNear(Test& t, Vec3d actual, Vec3d expected, double tolerance, const char* label) {
    t.near(dLength(actual - expected), 0.0, tolerance, label, __LINE__);
}
bool finiteMesh(const CanonicalMesh& m) {
    if (m.indices.size() % 3 != 0) return false;
    for (Vec3f p : m.positions) if (!finite3(d3(p))) return false;
    for (u32 v : m.indices) if (v >= m.positions.size()) return false;
    if (!m.normals.empty() && m.normals.size() != m.positions.size()) return false;
    for (Vec3f n : m.normals) if (!finite3(d3(n))) return false;
    if (!m.uvs.empty() && m.uvs.size() != m.positions.size()) return false;
    for (Vec2f uv : m.uvs) if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    return true;
}
double signedVolume(const CanonicalMesh& m) {
    if (!finiteMesh(m)) return std::numeric_limits<double>::quiet_NaN();
    long double sum = 0;
    for (size_t i = 0; i < m.indices.size(); i += 3) {
        const Vec3d a = d3(m.positions[m.indices[i]]), b = d3(m.positions[m.indices[i+1]]), c = d3(m.positions[m.indices[i+2]]);
        sum += static_cast<long double>(dDot(a, dCross(b, c))) / 6.0L;
    }
    return static_cast<double>(sum);
}
double surfaceArea(const CanonicalMesh& m) {
    if (!finiteMesh(m)) return std::numeric_limits<double>::quiet_NaN();
    long double sum = 0;
    for (size_t i = 0; i < m.indices.size(); i += 3) {
        const Vec3d a = d3(m.positions[m.indices[i]]), b = d3(m.positions[m.indices[i+1]]), c = d3(m.positions[m.indices[i+2]]);
        sum += dLength(dCross(b-a, c-a)) * 0.5L;
    }
    return static_cast<double>(sum);
}
struct MeshFacts {
    bool valid = true;
    size_t vertices = 0, edges = 0, faces = 0, boundaryEdges = 0, nonManifoldEdges = 0;
    size_t misorientedEdges = 0, degenerateFaces = 0, orphanVertices = 0, components = 0, nonManifoldVertices = 0;
    long long euler = 0;
};
struct TestDsu {
    std::vector<size_t> p;
    explicit TestDsu(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0); }
    size_t root(size_t i) { while (p[i] != i) { p[i] = p[p[i]]; i = p[i]; } return i; }
    void join(size_t a, size_t b) { a = root(a); b = root(b); if (a != b) p[b] = a; }
};
MeshFacts meshFacts(const CanonicalMesh& m) {
    MeshFacts f;
    f.valid = finiteMesh(m);
    if (!f.valid) return f;
    std::map<std::tuple<float,float,float>, u32> ids;
    std::vector<u32> alias(m.positions.size());
    for (size_t i = 0; i < m.positions.size(); ++i) {
        const auto p = m.positions[i];
        // Exact Float32 equality folds shading/UV aliases and signed zero only.
        const auto [it, inserted] = ids.emplace(std::tuple{p.x,p.y,p.z}, static_cast<u32>(ids.size()));
        (void)inserted; alias[i] = it->second;
    }
    struct Incidence { size_t count = 0; int balance = 0; size_t face = 0; };
    std::map<std::pair<u32,u32>, Incidence> incidence;
    std::vector<std::vector<std::pair<u32,u32>>> links(ids.size());
    std::vector<bool> used(m.positions.size(), false), logicalUsed(ids.size(), false);
    f.faces = m.indices.size()/3;
    TestDsu components(f.faces);
    for (size_t ti = 0; ti < f.faces; ++ti) {
        u32 v[3];
        for (size_t c = 0; c < 3; ++c) { const u32 a = m.indices[3*ti+c]; used[a]=true; v[c]=alias[a]; logicalUsed[v[c]]=true; }
        const Vec3d a = d3(m.positions[m.indices[3*ti]]), b = d3(m.positions[m.indices[3*ti+1]]), c = d3(m.positions[m.indices[3*ti+2]]);
        if (v[0]==v[1] || v[1]==v[2] || v[2]==v[0] || dLength(dCross(b-a,c-a)) == 0) ++f.degenerateFaces;
        for (size_t e = 0; e < 3; ++e) {
            const u32 x=v[e], y=v[(e+1)%3];
            auto& inc = incidence[std::minmax(x,y)];
            if (inc.count) components.join(ti, inc.face); else inc.face=ti;
            ++inc.count; inc.balance += x < y ? 1 : -1;
            links[x].emplace_back(v[(e+1)%3], v[(e+2)%3]);
        }
    }
    f.vertices = static_cast<size_t>(std::count(logicalUsed.begin(), logicalUsed.end(), true));
    f.orphanVertices = static_cast<size_t>(std::count(used.begin(), used.end(), false));
    f.edges = incidence.size();
    for (const auto& [edge, inc] : incidence) {
        (void)edge;
        if (inc.count == 1) ++f.boundaryEdges;
        if (inc.count > 2) ++f.nonManifoldEdges;
        if (inc.count == 2 && inc.balance != 0) ++f.misorientedEdges;
    }
    std::set<size_t> roots;
    for (size_t i=0;i<f.faces;++i) roots.insert(components.root(i));
    f.components=roots.size();
    f.euler=static_cast<long long>(f.vertices)-static_cast<long long>(f.edges)+static_cast<long long>(f.faces);
    // A vertex link must be one cycle (closed) or one path (boundary).
    for (const auto& pairs : links) {
        if (pairs.empty()) continue;
        std::map<u32,std::vector<u32>> graph;
        for (auto [a,b] : pairs) { graph[a].push_back(b); graph[b].push_back(a); }
        size_t ends=0; bool bad=false;
        for (const auto& [v, n] : graph) { (void)v; if (n.size()==1) ++ends; else if (n.size()!=2) bad=true; }
        std::set<u32> visited; std::vector<u32> stack{graph.begin()->first};
        while (!stack.empty()) { u32 v=stack.back(); stack.pop_back(); if (!visited.insert(v).second) continue; for(u32 n:graph[v]) stack.push_back(n); }
        if (bad || (ends!=0 && ends!=2) || visited.size()!=graph.size()) ++f.nonManifoldVertices;
    }
    return f;
}
void assertClosed(Test& t, const CanonicalMesh& m, size_t expectedComponents=1) {
    const MeshFacts f=meshFacts(m);
    REQUIRE(f.valid); REQUIRE(f.faces > 0);
    NEAR(f.boundaryEdges,0,0); NEAR(f.nonManifoldEdges,0,0); NEAR(f.misorientedEdges,0,0);
    NEAR(f.nonManifoldVertices,0,0); NEAR(f.degenerateFaces,0,0); NEAR(f.orphanVertices,0,0);
    NEAR(f.components,expectedComponents,0);
}
CanonicalMesh boxMesh(Vec3f lo={0,0,0}, Vec3f hi={1,1,1}) {
    CanonicalMesh m;
    m.positions={{lo.x,lo.y,lo.z},{hi.x,lo.y,lo.z},{hi.x,hi.y,lo.z},{lo.x,hi.y,lo.z},
                 {lo.x,lo.y,hi.z},{hi.x,lo.y,hi.z},{hi.x,hi.y,hi.z},{lo.x,hi.y,hi.z}};
    m.indices={0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4,
               1,2,6, 1,6,5, 2,3,7, 2,7,6, 3,0,4, 3,4,7};
    m.recomputeBounds(); return m;
}
CanonicalMesh triangleMesh() {
    CanonicalMesh m; m.positions={{0,0,0},{1,0,0},{0,1,0}}; m.indices={0,1,2}; m.recomputeBounds(); return m;
}
SplineCageData lineCage(const std::vector<Vec3d>& points, bool closed=false) {
    SplineCageData c; SplineSequence seq; seq.id="test_ring"; seq.closed=closed; seq.first=0;
    for (size_t i=0;i<points.size();++i) c.vertices.push_back({"test_v"+std::to_string(i),points[i]});
    const size_t count=points.size()<2?0:(closed?points.size():points.size()-1);
    for(size_t i=0;i<count;++i) {
        SplineSegment s; s.id="test_s"+std::to_string(i); s.a=static_cast<u32>(i); s.b=static_cast<u32>((i+1)%points.size()); s.sequence=seq.id;
        seq.segments.push_back(static_cast<u32>(c.segments.size())); c.segments.push_back(s);
    }
    if(!points.empty()) c.sequences.push_back(seq);
    c.nextId=static_cast<u32>(points.size()+count+2); return c;
}
SplineCageData circleCage(double radius, u8 axis=2) {
    const double k=4.0*(std::sqrt(2.0)-1.0)/3.0;
    auto place=[axis](double x,double y)->Vec3d { if(axis==0) return {0,x,y}; if(axis==1) return {x,0,y}; return {x,y,0}; };
    SplineCageData c=lineCage({place(radius,0),place(0,radius),place(-radius,0),place(0,-radius)},true);
    const std::array<Vec3d,4> tangent{place(0,k*radius),place(-k*radius,0),place(0,-k*radius),place(k*radius,0)};
    for(size_t i=0;i<4;++i) { c.segments[i].ha=tangent[i]; c.segments[i].hb=tangent[(i+1)%4]*-1.0; c.segments[i].hasSoft=true; c.segments[i].soft=true; }
    return c;
}

// BEGIN MESH TESTS
u32 meshTestLogicalAt(Test& t, const CanonicalMesh& m, Vec3f p) {
    const auto topo=mesh_edit::LogicalMeshTopology::build(m);
    for(u32 i=0;i<topo.logicalPositions.size();++i) {
        const auto q=topo.logicalPositions[i];
        if(q.x==p.x && q.y==p.y && q.z==p.z) return i;
    }
    REQUIRE(false && "fixture position has a logical vertex");
    return kInvalidU32;
}
mesh_edit::EdgeKey meshTestEdgeAt(Test& t, const CanonicalMesh& m, Vec3f a, Vec3f b) {
    return mesh_edit::EdgeKey::make(meshTestLogicalAt(t,m,a),meshTestLogicalAt(t,m,b));
}
u32 meshTestMaterial(const CanonicalMesh& m, size_t face, u32 fallback=kInvalidU32) {
    if(face>=m.triMaterialIds.size() || m.triMaterialIds[face]==0) return fallback;
    const size_t slot=m.triMaterialIds[face]-1;
    return slot<m.materialPalette.size()?m.materialPalette[slot]:kInvalidU32;
}
CanonicalMesh meshTestDecorate(const CanonicalMesh& input) {
    CanonicalMesh m;
    m.creaseAngleDeg=input.creaseAngleDeg; m.hasAuthoredUv=true;
    for(size_t face=0;face<input.indices.size()/3;++face) {
        m.materialPalette.push_back(static_cast<u32>(101+face));
        m.triMaterialIds.push_back(static_cast<u16>(face+1));
        for(size_t corner=0;corner<3;++corner) {
            m.indices.push_back(static_cast<u32>(m.positions.size()));
            m.positions.push_back(input.positions[input.indices[face*3+corner]]);
            m.uvs.push_back({static_cast<float>(face*.11+corner*.03),static_cast<float>(face*.017+corner*.07)});
        }
    }
    m.recomputeBounds(); return m;
}
void meshTestRetainedFace(Test& t, const CanonicalMesh& before, size_t oldFace,
                          const CanonicalMesh& after, size_t newFace, Vec3d translation={0,0,0}) {
    REQUIRE(3*oldFace+2<before.indices.size()); REQUIRE(3*newFace+2<after.indices.size());
    for(size_t c=0;c<3;++c) {
        const u32 a=before.indices[3*oldFace+c], b=after.indices[3*newFace+c];
        vecNear(t,d3(after.positions[b]),d3(before.positions[a])+translation,1e-7,"surviving corner position");
        if(before.hasAuthoredUv) {
            REQUIRE(after.hasAuthoredUv && after.uvs.size()==after.positions.size());
            NEAR(after.uvs[b].x,before.uvs[a].x,0); NEAR(after.uvs[b].y,before.uvs[a].y,0);
        }
    }
    NEAR(meshTestMaterial(after,newFace),meshTestMaterial(before,oldFace),0);
}
CanonicalMesh meshTestHinge(double angle) {
    const double r=angle*testPi/180;
    CanonicalMesh m;
    m.positions={{0,0,0},{1,0,0},{0,1,0},{0,static_cast<float>(-std::cos(r)),static_cast<float>(std::sin(r))}};
    m.indices={0,1,2, 1,0,3}; m.creaseAngleDeg=44; m.recomputeBounds(); return m;
}
void addMeshTests(Suite& suite) {
    using namespace mesh_edit;
    suite.add("oracles/box_triangle_and_corruption_controls",[](Test& t) {
        auto m=boxMesh({2,3,4},{3,5,7});
        assertClosed(t,m); NEAR(signedVolume(m),6,1e-13); NEAR(surfaceArea(m),22,1e-13); NEAR(meshFacts(m).euler,2,0);
        auto missing=m; missing.indices.erase(missing.indices.begin(),missing.indices.begin()+3);
        NEAR(meshFacts(missing).boundaryEdges,3,0);
        auto duplicate=m; duplicate.indices.insert(duplicate.indices.end(),m.indices.begin(),m.indices.begin()+3);
        NEAR(meshFacts(duplicate).nonManifoldEdges,3,0);
        auto flipped=m; std::swap(flipped.indices[1],flipped.indices[2]);
        NEAR(meshFacts(flipped).misorientedEdges,3,0);
        for(size_t i=0;i<m.indices.size();i+=3) std::swap(m.indices[i+1],m.indices[i+2]);
        NEAR(signedVolume(m),-6,1e-13);
        NEAR(surfaceArea(triangleMesh()),.5,0);
    });
    suite.add("mesh/face_extrude_perimeter_materials_closed_volume",[](Test& t) {
        auto m=boxMesh(); m.materialPalette={701,702}; m.triMaterialIds.assign(12,0);
        m.triMaterialIds.set(2,1); m.triMaterialIds.set(3,2);
        ComponentSelection sel; sel.faces={2,3};
        NEAR(extrudeSelectedFaces(m,sel,.5f),8,0);
        assertClosed(t,m); NEAR(meshFacts(m).vertices,12,0); NEAR(meshFacts(m).faces,20,0); NEAR(meshFacts(m).euler,2,0);
        NEAR(signedVolume(m),1.5,1e-12); NEAR(surfaceArea(m),8,1e-12);
        CHECK(sel.faces==std::vector<u32>({2,3}));
        for(size_t f=12;f<m.indices.size()/3;++f) {
            const auto a=m.positions[m.indices[f*3]],b=m.positions[m.indices[f*3+1]],c=m.positions[m.indices[f*3+2]];
            CHECK((a.x==b.x && b.x==c.x && (a.x==0 || a.x==1)) ||
                  (a.y==b.y && b.y==c.y && (a.y==0 || a.y==1)));
        }
        m.triMaterialIds.visit([&](const auto& slots) {
            NEAR(std::count(slots.begin(),slots.end(),1u),5,0);
            NEAR(std::count(slots.begin(),slots.end(),2u),5,0);
        });
        for(u32 f:sel.faces) for(size_t c=0;c<3;++c) NEAR(m.positions[m.indices[f*3+c]].z,1.5,0);
    });
    suite.add("mesh/face_extrude_custom_oblique_volume_and_area",[](Test& t) {
        auto m=boxMesh(); ComponentSelection sel; sel.faces={2,3}; Vec3f offset{.25f,-.5f,.75f};
        NEAR(extrudeSelectedFaces(m,sel,99,&offset),8,0); assertClosed(t,m);
        NEAR(signedVolume(m),1.75,1e-12);
        NEAR(surfaceArea(m),6+2*std::hypot(.5,.75)+2*std::hypot(.25,.75),1e-12);
    });
    suite.add("mesh/face_extrude_preserves_distinct_cap_corner_uvs",[](Test& t) {
        auto before=meshTestDecorate(boxMesh()), m=before; ComponentSelection sel; sel.faces={2,3};
        REQUIRE(extrudeSelectedFaces(m,sel,.5f)==8); assertClosed(t,m);
        for(size_t f=0;f<12;++f) meshTestRetainedFace(t,before,f,m,f,(f==2 || f==3)?Vec3d{0,0,.5}:Vec3d{0,0,0});
    });
    for(bool reverseIds:{false,true}) suite.add(std::string("mesh/edge_extrude_boundary_winding_")+(reverseIds?"permuted":"original"),[reverseIds](Test& t) {
        CanonicalMesh m; m.positions={{0,0,0},{1,0,0},{1,1,0},{0,1,0}}; m.indices={0,1,2,0,2,3};
        if(reverseIds) { std::reverse(m.positions.begin(),m.positions.end()); for(u32& v:m.indices) v=3-v; }
        m.recomputeBounds(); ComponentSelection sel; sel.edges={meshTestEdgeAt(t,m,{0,0,0},{1,0,0})};
        NEAR(extrudeSelectedEdges(m,sel,{0,-1,0}),2,0);
        const auto f=meshFacts(m); CHECK(f.valid); NEAR(f.faces,4,0); NEAR(f.vertices,6,0);
        NEAR(f.boundaryEdges,6,0); NEAR(f.nonManifoldEdges,0,0); NEAR(f.misorientedEdges,0,0); NEAR(f.degenerateFaces,0,0);
        NEAR(surfaceArea(m),2,1e-12); REQUIRE(sel.edges.size()==1);
        const auto topo=LogicalMeshTopology::build(m);
        NEAR(topo.logicalPositions[sel.edges[0].a].y,-1,0); NEAR(topo.logicalPositions[sel.edges[0].b].y,-1,0);
        for(size_t i=0;i<m.indices.size();i+=3) {
            const auto a=d3(m.positions[m.indices[i]]),b=d3(m.positions[m.indices[i+1]]),c=d3(m.positions[m.indices[i+2]]);
            CHECK(dCross(b-a,c-a).z>0);
        }
    });
    suite.add("mesh/bridge_two_boundary_loops_closed_box",[](Test& t) {
        auto m=boxMesh({2,3,4},{3,4,5}); m.indices.resize(12); m.recomputeBounds();
        NEAR(meshFacts(m).components,2,0); NEAR(meshFacts(m).boundaryEdges,8,0);
        const std::array<Vec3f,4> ring{{{2,3,4},{3,3,4},{3,4,4},{2,4,4}}};
        for(size_t i=0;i<4;++i) {
            const auto a=ring[i], b=ring[(i+1)%4];
            NEAR(bridgeEdges(m,meshTestEdgeAt(t,m,a,b),meshTestEdgeAt(t,m,{a.x,a.y,5},{b.x,b.y,5})),2,0);
        }
        assertClosed(t,m); NEAR(meshFacts(m).euler,2,0); NEAR(surfaceArea(m),6,1e-12); NEAR(signedVolume(m),1,1e-12);
    });
    suite.add("mesh/bridge_rejects_nonboundary_edges",[](Test& t) {
        auto m=boxMesh(); const auto before=m;
        NEAR(bridgeEdges(m,meshTestEdgeAt(t,m,{0,0,0},{1,1,0}),meshTestEdgeAt(t,m,{0,0,1},{1,1,1})),0,0);
        CHECK(m.indices==before.indices); NEAR(surfaceArea(m),6,1e-12); assertClosed(t,m);
    });
    suite.add("mesh/close_hole_open_box_exact_cap",[](Test& t) {
        auto m=meshTestDecorate(boxMesh({-2,-3,-4},{0,0,0}));
        m.indices.erase(m.indices.begin()+6,m.indices.begin()+12); m.triMaterialIds.visit([](auto& v){ v.erase(v.begin()+2,v.begin()+4); });
        const auto before=m; const auto seed=meshTestEdgeAt(t,m,{-2,-3,0},{0,-3,0});
        NEAR(meshFacts(m).boundaryEdges,4,0); NEAR(closeBoundaryHole(m,seed),2,0);
        assertClosed(t,m); NEAR(signedVolume(m),24,1e-12); NEAR(surfaceArea(m),52,1e-12);
        for(size_t f=0;f<10;++f) meshTestRetainedFace(t,before,f,m,f);
        NEAR(closeBoundaryHole(m,meshTestEdgeAt(t,m,{-2,-3,0},{0,-3,0})),0,0);
        NEAR(meshFacts(m).faces,12,0);
    });
    for(EditMode mode:{EditMode::Vertex,EditMode::Edge,EditMode::Polygon}) {
        const std::string kind=mode==EditMode::Vertex?"vertex":mode==EditMode::Edge?"edge":"face";
        suite.add("mesh/component_delete_"+kind+"_uv_material_compaction",[mode](Test& t) {
            const auto before=meshTestDecorate(boxMesh()); auto m=before; ComponentSelection sel;
            if(mode==EditMode::Vertex) sel.vertices={meshTestLogicalAt(t,m,{0,0,0})};
            if(mode==EditMode::Edge) sel.edges={meshTestEdgeAt(t,m,{0,0,0},{1,0,0})};
            if(mode==EditMode::Polygon) sel.faces={2,3};
            std::vector<size_t> survive;
            for(size_t f=0;f<12;++f) {
                bool zero=false,one=false;
                for(size_t c=0;c<3;++c) { const auto p=before.positions[before.indices[3*f+c]];
                    zero |= p.x==0 && p.y==0 && p.z==0; one |= p.x==1 && p.y==0 && p.z==0; }
                const bool dead=mode==EditMode::Vertex?zero:mode==EditMode::Edge?(zero&&one):(f==2 || f==3);
                if(!dead) survive.push_back(f);
            }
            NEAR(deleteSelectedComponents(m,sel,mode),12-survive.size(),0);
            CHECK(!sel.hasAny()); NEAR(m.indices.size()/3,survive.size(),0);
            const auto facts=meshFacts(m); CHECK(facts.valid); NEAR(facts.orphanVertices,0,0); NEAR(facts.degenerateFaces,0,0); NEAR(facts.nonManifoldEdges,0,0);
            for(size_t f=0;f<survive.size();++f) meshTestRetainedFace(t,before,survive[f],m,f);
            NEAR(surfaceArea(m),survive.size()*.5,1e-12);
        });
    }
    suite.add("mesh/component_delete_all_clears_geometry",[](Test& t) {
        auto m=meshTestDecorate(boxMesh()); ComponentSelection sel; sel.faces.resize(12); std::iota(sel.faces.begin(),sel.faces.end(),0);
        NEAR(deleteSelectedComponents(m,sel,EditMode::Polygon),12,0);
        CHECK(m.positions.empty()); CHECK(m.indices.empty()); CHECK(m.normals.empty()); CHECK(m.uvs.empty()); CHECK(m.triMaterialIds.empty()); CHECK(!sel.hasAny());
        NEAR(deleteSelectedComponents(m,sel,EditMode::Polygon),0,0);
    });
    suite.add("mesh/connect_reflection_nonuniform_uv_and_material_palettes",[](Test& t) {
        auto a=meshTestDecorate(boxMesh()),b=a; a.materialPalette={101,102}; b.materialPalette={102,103};
        for(size_t f=0;f<12;++f) { a.triMaterialIds.set(f,static_cast<u32>(f%3)); b.triMaterialIds.set(f,static_cast<u32>((f+1)%3)); }
        const Mat4d reflected=Mat4d::mul(Mat4d::translation({5,0,0}),Mat4d::scale({-2,1.5,.5}));
        REQUIRE(reflected.determinant3x3()<0);
        std::array<ConnectSource,2> src{{{&a,Mat4d::identity(),501},{&b,reflected,502}}}; CanonicalMesh out;
        REQUIRE(connectMeshes(src,out)); assertClosed(t,out,2);
        NEAR(signedVolume(out),2.5,1e-12); NEAR(surfaceArea(out),6+2*(3+1+.75),1e-12);
        CHECK(out.hasAuthoredUv); REQUIRE(out.uvs.size()==out.positions.size());
        NEAR(std::set<u32>(out.materialPalette.begin(),out.materialPalette.end()).size(),out.materialPalette.size(),0);
        for(size_t source=0;source<2;++source) for(size_t f=0;f<12;++f) {
            const auto& input=source?b:a; const auto transform=source?reflected:Mat4d::identity(); const size_t of=source*12+f;
            NEAR(meshTestMaterial(out,of),meshTestMaterial(input,f,source?502:501),0);
            Vec3d points[3];
            for(size_t c=0;c<3;++c) {
                const size_t sc=(source && c>0)?3-c:c; const u32 oi=out.indices[3*of+c], ii=input.indices[3*f+sc];
                points[c]=d3(out.positions[oi]); vecNear(t,points[c],transform.transformPoint(d3(input.positions[ii])),0,"reflected corner position");
                NEAR(out.uvs[oi].x,input.uvs[ii].x,0); NEAR(out.uvs[oi].y,input.uvs[ii].y,0);
            }
            const Vec3d center=source?Vec3d{4,.75,.25}:Vec3d{.5,.5,.5};
            const Vec3d normal=dCross(points[1]-points[0],points[2]-points[0]);
            CHECK(dDot(normal,(points[0]+points[1]+points[2])*(1.0/3.0)-center)>0);
            for(size_t c=0;c<3;++c) CHECK(dDot(d3(out.normals[out.indices[3*of+c]]),normal)>0);
        }
    });
    for(bool exact:{false,true}) suite.add(std::string("mesh/auto_weld_")+(exact?"exact":"near")+"_stationary_uv_degenerates",[exact](Test& t) {
        CanonicalMesh m; m.positions={{exact?0.0f:.001f,0,0},{0,0,0},{1,0,0},{0,1,0},{10,10,10}};
        m.indices={0,1,3,0,2,3}; m.uvs={{.2f,.3f},{.9f,.9f},{1,0},{0,1},{7,8}}; m.hasAuthoredUv=true;
        m.materialPalette={901,902}; m.triMaterialIds={1,2}; m.recomputeBounds();
        const auto before=m; const u32 moved=meshTestLogicalAt(t,m,m.positions[0]);
        const u32 dest=autoWeldSingleVertex(m,moved,.002f); REQUIRE(dest!=kInvalidU32);
        const auto topo=LogicalMeshTopology::build(m); REQUIRE(dest<topo.logicalPositions.size());
        vecNear(t,d3(topo.logicalPositions[dest]),{0,0,0},0,"stationary destination, not midpoint");
        const auto f=meshFacts(m); NEAR(f.vertices,3,0); NEAR(f.faces,1,0); NEAR(f.degenerateFaces,0,0); NEAR(f.orphanVertices,0,0);
        NEAR(surfaceArea(m),.5,1e-12); NEAR(meshTestMaterial(m,0),902,0);
        REQUIRE(m.uvs.size()==m.positions.size());
        for(size_t c=0;c<3;++c) { const u32 out=m.indices[c],in=before.indices[3+c]; NEAR(m.uvs[out].x,before.uvs[in].x,0); NEAR(m.uvs[out].y,before.uvs[in].y,0); }
    });
    suite.add("mesh/auto_weld_outside_tolerance_is_noop",[](Test& t) {
        auto m=meshTestDecorate(triangleMesh()); const auto before=m;
        NEAR(autoWeldSingleVertex(m,meshTestLogicalAt(t,m,{0,0,0}),.01f),kInvalidU32,0);
        CHECK(m.indices==before.indices); NEAR(m.positions.size(),before.positions.size(),0);
        meshTestRetainedFace(t,before,0,m,0);
    });
    suite.add("mesh/soft_selection_folded_strip_geodesic_radius",[](Test& t) {
        CanonicalMesh m;
        const std::array<Vec3f,6> row{{{0,0,0},{1,0,0},{2,0,0},{2,0,1},{1,0,1},{0,0,1}}};
        for(auto p:row) { m.positions.push_back(p); p.y=.2f; m.positions.push_back(p); }
        for(u32 i=0;i<5;++i) { const u32 a=2*i; m.indices.insert(m.indices.end(),{a,a+2,a+3,a,a+3,a+1}); }
        // A disconnected triangle is spatially close to the seed, but unreachable.
        m.positions.insert(m.positions.end(),{{0,0,.1f},{.1f,0,.1f},{0,.1f,.1f}}); m.indices.insert(m.indices.end(),{12,13,14}); m.recomputeBounds();
        const auto topo=LogicalMeshTopology::build(m); const std::array<u32,1> seed{meshTestLogicalAt(t,m,row[0])};
        const auto weights=computeSoftSelectionWeights(topo,seed,3.5f); REQUIRE(weights.size()==topo.logicalVertexCount());
        double last=2;
        for(size_t i=0;i<row.size();++i) {
            const u32 id=meshTestLogicalAt(t,m,row[i]); const double expected=i<3.5?.5*(1+std::cos(testPi*i/3.5)):0;
            NEAR(weights[id],expected,1e-7); CHECK(weights[id]<=last); last=weights[id];
        }
        for(u32 i=12;i<15;++i) NEAR(weights[topo.vertToLogical[i]],0,0);
        for(float w:weights) CHECK(std::isfinite(w) && w>=0 && w<=1);
        const auto zero=computeSoftSelectionWeights(topo,seed,0); NEAR(zero[seed[0]],1,0);
        NEAR(std::count(zero.begin(),zero.end(),0.0f),zero.size()-1,0);
    });
    const std::array<double,8> angles{0,43.999,44,44.0001,44.0005,44.001,45,90};
    for(double angle:angles) {
        std::ostringstream name; name<<std::setprecision(8)<<"mesh/crease_44_strict_angle_"<<angle;
        suite.add(name.str(),[angle](Test& t) {
            auto m=meshTestHinge(angle); const double area=surfaceArea(m); m.computeCreaseNormals();
            // Nominal 44 degrees has Float32 coordinate roundoff. The explicit
            // 44.0001/44.0005 probes are well above that representational error.
            if(angle>=44 && angle<44.001) {
                const auto p=m.positions[m.indices[5]];
                std::ostringstream note; note<<std::setprecision(17)<<"measured Float32 hinge angle="
                    <<std::atan2(static_cast<double>(p.z),-static_cast<double>(p.y))*180/testPi;
                t.note(note.str());
            }
            const bool hard=angle>44; const auto topo=LogicalMeshTopology::build(m);
            NEAR(meshFacts(m).vertices,4,0); NEAR(topo.logicalVertexCount(),4,0); NEAR(m.positions.size(),hard?6:4,0); NEAR(surfaceArea(m),area,1e-14);
            REQUIRE(m.normals.size()==m.positions.size());
            const Vec3d n0{0,0,1}; Vec3d n1{0,m.positions[m.indices[5]].z,-m.positions[m.indices[5]].y}; n1=n1*(1.0/dLength(n1));
            const Vec3d average=(n0+n1)*(1.0/dLength(n0+n1));
            for(size_t face=0;face<2;++face) for(size_t c=0;c<3;++c) {
                const u32 v=m.indices[3*face+c]; const Vec3f p=m.positions[v];
                const Vec3d expected=(!hard && p.y==0 && p.z==0)?average:(face?n1:n0);
                vecNear(t,d3(m.normals[v]),expected,2e-6,"analytic hinge normal");
                NEAR(dLength(d3(m.normals[v])),1,1e-6);
            }
        });
    }
    suite.add("mesh/crease_rejoin_preserves_logical_positions",[](Test& t) {
        auto m=meshTestHinge(60); m.computeCreaseNormals(); NEAR(m.positions.size(),6,0);
        m.creaseAngleDeg=70; recomputeCreaseNormalsPreservingUvs(m); NEAR(m.positions.size(),4,0); NEAR(meshFacts(m).vertices,4,0);
        m.creaseAngleDeg=44; recomputeCreaseNormalsPreservingUvs(m); NEAR(m.positions.size(),6,0); NEAR(meshFacts(m).vertices,4,0);
        NEAR(meshFacts(m).nonManifoldEdges,0,0);
    });
}
// END MESH TESTS

// BEGIN UV TESTS

double uvTestSignedTriangleArea(const CanonicalMesh& mesh, size_t triangle) {
    const auto a = mesh.uvs.at(mesh.indices.at(3 * triangle));
    const auto b = mesh.uvs.at(mesh.indices.at(3 * triangle + 1));
    const auto c = mesh.uvs.at(mesh.indices.at(3 * triangle + 2));
    return 0.5 * ((double(b.x) - a.x) * (double(c.y) - a.y)
                - (double(b.y) - a.y) * (double(c.x) - a.x));
}

double uvTestWorldTriangleArea(const CanonicalMesh& mesh, size_t triangle) {
    const Vec3d a = d3(mesh.positions.at(mesh.indices.at(3 * triangle)));
    const Vec3d b = d3(mesh.positions.at(mesh.indices.at(3 * triangle + 1)));
    const Vec3d c = d3(mesh.positions.at(mesh.indices.at(3 * triangle + 2)));
    return 0.5 * dLength(dCross(b - a, c - a));
}

struct UvTestChart {
    std::vector<size_t> triangles;
    double minU = std::numeric_limits<double>::infinity();
    double minV = std::numeric_limits<double>::infinity();
    double maxU = -std::numeric_limits<double>::infinity();
    double maxV = -std::numeric_limits<double>::infinity();
};

// Connect full UV edges through exact (position, UV) corner identities.
// Normal/shading aliases do not split charts; mere point contact does not join
// them. This geometric chart check is independent of the UV corner statistics.
std::vector<UvTestChart> uvTestCharts(const CanonicalMesh& mesh) {
    const size_t count = mesh.indices.size() / 3;
    TestDsu components(count);
    std::map<std::array<float, 5>, u32> cornerIds;
    std::map<std::pair<u32, u32>, size_t> firstTriangle;
    for (size_t tri = 0; tri < count; ++tri) {
        std::array<u32, 3> ids{};
        for (size_t k = 0; k < 3; ++k) {
            const u32 vi = mesh.indices.at(3 * tri + k);
            const auto p = mesh.positions.at(vi);
            const auto uv = mesh.uvs.at(vi);
            const std::array<float, 5> key{p.x, p.y, p.z, uv.x, uv.y};
            const auto [it, inserted] = cornerIds.emplace(key, static_cast<u32>(cornerIds.size()));
            (void)inserted;
            ids[k] = it->second;
        }
        for (size_t k = 0; k < 3; ++k) {
            const auto endpoints = std::minmax(ids[k], ids[(k + 1) % 3]);
            const std::pair<u32, u32> edge{endpoints.first, endpoints.second};
            const auto [it, inserted] = firstTriangle.emplace(edge, tri);
            if (!inserted) components.join(tri, it->second);
        }
    }
    std::map<size_t, UvTestChart> grouped;
    for (size_t tri = 0; tri < count; ++tri) {
        auto& chart = grouped[components.root(tri)];
        chart.triangles.push_back(tri);
        for (size_t k = 0; k < 3; ++k) {
            const auto uv = mesh.uvs.at(mesh.indices.at(3 * tri + k));
            chart.minU = std::min(chart.minU, double(uv.x));
            chart.minV = std::min(chart.minV, double(uv.y));
            chart.maxU = std::max(chart.maxU, double(uv.x));
            chart.maxV = std::max(chart.maxV, double(uv.y));
        }
    }
    std::vector<UvTestChart> result;
    for (auto& [root, chart] : grouped) {
        (void)root;
        result.push_back(std::move(chart));
    }
    return result;
}

double uvTestTriangleOverlap(const CanonicalMesh& mesh, size_t first, size_t second) {
    std::vector<Vec2d> polygon;
    std::array<Vec2d, 3> clip{};
    for (size_t k = 0; k < 3; ++k) {
        const auto a = mesh.uvs.at(mesh.indices.at(3 * first + k));
        const auto b = mesh.uvs.at(mesh.indices.at(3 * second + k));
        polygon.push_back({a.x, a.y});
        clip[k] = {b.x, b.y};
    }
    const auto cross = [](Vec2d a, Vec2d b) { return a.x * b.y - a.y * b.x; };
    const double orient = cross(clip[1] - clip[0], clip[2] - clip[0]);
    if (std::abs(orient) < 1e-18) return 0;
    const double sign = orient < 0 ? -1.0 : 1.0;
    // Sutherland-Hodgman clipping gives an independent positive-area overlap
    // oracle, including overlaps inside one chart and containing triangles.
    for (size_t edge = 0; edge < 3 && !polygon.empty(); ++edge) {
        const Vec2d a = clip[edge], direction = clip[(edge + 1) % 3] - a;
        const auto distance = [&](Vec2d p) { return sign * cross(direction, p - a); };
        const auto input = polygon;
        polygon.clear();
        Vec2d previous = input.back();
        double dp = distance(previous);
        for (Vec2d current : input) {
            const double dc = distance(current);
            const bool beforeInside = dp >= -1e-14, inside = dc >= -1e-14;
            if (beforeInside != inside) {
                const double fraction = dp / (dp - dc);
                polygon.push_back(previous + (current - previous) * fraction);
            }
            if (inside) polygon.push_back(current);
            previous = current;
            dp = dc;
        }
    }
    double twiceArea = 0;
    for (size_t i = 0; i < polygon.size(); ++i)
        twiceArea += cross(polygon[i], polygon[(i + 1) % polygon.size()]);
    return 0.5 * std::abs(twiceArea);
}

void uvTestGeometryUnchanged(Test& t, const CanonicalMesh& before, const CanonicalMesh& after) {
    REQUIRE(finiteMesh(after));
    REQUIRE(after.indices.size() == before.indices.size());
    CHECK(after.hasAuthoredUv);
    REQUIRE(after.uvs.size() == after.positions.size());
    NEAR(signedVolume(after), signedVolume(before), 1e-10);
    NEAR(surfaceArea(after), surfaceArea(before), 1e-10);
    const auto a = meshFacts(before), b = meshFacts(after);
    CHECK(b.vertices == a.vertices && b.edges == a.edges && b.faces == a.faces);
    CHECK(b.boundaryEdges == a.boundaryEdges && b.nonManifoldEdges == a.nonManifoldEdges);
    CHECK(b.misorientedEdges == a.misorientedEdges && b.components == a.components);
    CHECK(b.nonManifoldVertices == a.nonManifoldVertices && b.euler == a.euler);
    for (size_t corner = 0; corner < before.indices.size(); ++corner)
        vecNear(t, d3(after.positions[after.indices[corner]]),
                   d3(before.positions[before.indices[corner]]), 0.0, "UV edit preserves 3D triangle corners");
}

void uvTestPacked(Test& t, const CanonicalMesh& mesh, size_t chartCount, double margin) {
    REQUIRE(finiteMesh(mesh) && mesh.hasAuthoredUv);
    REQUIRE(mesh.uvs.size() == mesh.positions.size());
    const auto charts = uvTestCharts(mesh);
    NEAR(charts.size(), chartCount, 0.0);
    for (const auto& uv : mesh.uvs) {
        CHECK(uv.x >= -2e-6f && uv.x <= 1.0f + 2e-6f);
        CHECK(uv.y >= -2e-6f && uv.y <= 1.0f + 2e-6f);
    }
    for (const auto& chart : charts) {
        CHECK(chart.minU >= margin - 2e-6 && chart.maxU <= 1.0 - margin + 2e-6);
        CHECK(chart.minV >= margin - 2e-6 && chart.maxV <= 1.0 - margin + 2e-6);
    }
    for (size_t i = 0; i < charts.size(); ++i)
        for (size_t j = i + 1; j < charts.size(); ++j) {
            const auto& a = charts[i]; const auto& b = charts[j];
            const double separation = std::max({b.minU - a.maxU, a.minU - b.maxU,
                                                b.minV - a.maxV, a.minV - b.maxV});
            CHECK(separation >= margin - 2e-6);
        }
    const size_t count = mesh.indices.size() / 3;
    double maxOverlap = 0;
    for (size_t i = 0; i < count; ++i) {
        CHECK(std::abs(uvTestSignedTriangleArea(mesh, i)) > 1e-10);
        for (size_t j = i + 1; j < count; ++j)
            maxOverlap = std::max(maxOverlap, uvTestTriangleOverlap(mesh, i, j));
    }
    NEAR(maxOverlap, 0.0, 1e-10);
}

CanonicalMesh uvTestDisconnectedQuads(bool splitAliases = false) {
    CanonicalMesh mesh;
    const std::array<Vec2f, 3> dimensions{{{2, 1}, {1, 3}, {0.5f, 0.25f}}};
    const std::array<Vec2f, 3> origins{{{3, 2}, {-4, 8}, {10, -5}}};
    for (size_t i = 0; i < 3; ++i) {
        const float x = 4.0f * static_cast<float>(i), w = dimensions[i].x, h = dimensions[i].y;
        const std::array<Vec3f, 4> p{{{x, 0, 0}, {x + w, 0, 0}, {x + w, h, 0}, {x, h, 0}}};
        const auto origin = origins[i];
        const std::array<Vec2f, 4> uv{{origin, origin + Vec2f{w, 0},
                                    origin + Vec2f{w, h}, origin + Vec2f{0, h}}};
        const std::array<u32, 6> local{0, 1, 2, 0, 2, 3};
        const u32 base = static_cast<u32>(mesh.positions.size());
        if (splitAliases) {
            for (u32 corner : local) {
                mesh.indices.push_back(static_cast<u32>(mesh.positions.size()));
                mesh.positions.push_back(p[corner]);
                mesh.uvs.push_back(uv[corner]);
            }
        } else {
            mesh.positions.insert(mesh.positions.end(), p.begin(), p.end());
            mesh.uvs.insert(mesh.uvs.end(), uv.begin(), uv.end());
            for (u32 corner : local) mesh.indices.push_back(base + corner);
        }
    }
    mesh.hasAuthoredUv = true;
    mesh.recomputeBounds();
    return mesh;
}

bool applyTestTransform(CanonicalMesh& mesh, const editor::uv::TransformPlan& plan) {
    std::vector<Vec2f> out(mesh.indices.size());
    std::string error;
    bool changed = false;
    if (!plan.applyFaces(mesh.uvs, mesh.indices, {}, out, changed, error) || !changed) return false;
    for (size_t i = 0; i < out.size(); ++i) mesh.uvs[mesh.indices[i]] = out[i];
    return true;
}

// Packing uses a fraction of the target shelf width before the layout is
// normalized. Recover that width from the measured projected rectangles.
double atlasMargin(const CanonicalMesh& mesh, double padding) {
    double area = 0;
    for (const auto& c : uvTestCharts(mesh)) area += (c.maxU - c.minU) * (c.maxV - c.minV);
    return 1.18 * std::sqrt(area) * padding;
}

void addUvTests(Suite& suite) {
    using Kind = uv_tools::UnwrapMethod;
    struct Projection { Kind kind; u32 axis; const char* name; };
    const std::array<Projection, 8> projections{{
        {Kind::Atlas, 1, "atlas"}, {Kind::Box, 1, "box"},
        {Kind::Planar, 0, "planar_x"}, {Kind::Planar, 1, "planar_y"},
        {Kind::Planar, 2, "planar_z"}, {Kind::Grid, 1, "grid"},
        {Kind::Cylindrical, 1, "cylindrical"}, {Kind::Spherical, 1, "spherical"}}};
    for (const auto& [kind, axis, name] : projections) {
        suite.add(std::string("uv/projection.") + name + ".finite_and_geometry_invariant",
                  [kind, axis](Test& t) {
            auto mesh = boxMesh({-1, -1.5f, -2}, {1, 1.5f, 2});
            const auto before = mesh;
            REQUIRE(test::projectUv(mesh, kind, .012, 1, axis));
            uvTestGeometryUnchanged(t, before, mesh);
            assertClosed(t, mesh);
            NEAR(signedVolume(mesh), 24.0, 1e-10);
            NEAR(surfaceArea(mesh), 52.0, 1e-10);
            if (kind == Kind::Atlas) uvTestPacked(t, mesh, 12, atlasMargin(mesh, .012));
            if (kind == Kind::Grid) uvTestPacked(t, mesh, 12, .012 / 4);
            if (kind == Kind::Box) {
                const auto charts = uvTestCharts(mesh);
                REQUIRE(charts.size() == 6);
                double area = 0;
                for (size_t i = 0; i < mesh.indices.size() / 3; ++i)
                    area += std::abs(uvTestSignedTriangleArea(mesh, i));
                const double width = (1 - 4 * .012) / 3, height = (1 - 3 * .012) / 2;
                NEAR(area, 52 * width * height / 16, 3e-7);
            }
        });
    }

    for (u8 axis = 0; axis < 3; ++axis) for (double scale : {1., .5}) {
        suite.add("uv/planar.analytic_area_axis_" + std::to_string(axis) + (scale == 1 ? "" : "_half"), [axis, scale](Test& t) {
            CanonicalMesh mesh;
            const auto place = [axis](float x, float y) -> Vec3f {
                if (axis == 0) return {0, x, y};
                if (axis == 1) return {x, 0, y};
                return {x, y, 0};
            };
            mesh.positions = {place(0, 0), place(4, 0), place(4, 2), place(0, 2)};
            mesh.indices = {0, 1, 2, 0, 2, 3};
            mesh.recomputeBounds();
            const auto before = mesh;
            REQUIRE(test::projectUv(mesh, Kind::Planar, .02, scale, axis));
            uvTestGeometryUnchanged(t, before, mesh);
            const auto charts = uvTestCharts(mesh);
            REQUIRE(charts.size() == 1);
            const double width = charts[0].maxU - charts[0].minU;
            const double height = charts[0].maxV - charts[0].minV;
            NEAR(std::max(width, height), 0.96 * scale, 2e-7);
            NEAR(std::min(width, height), 0.48 * scale, 2e-7);
            NEAR(charts[0].minU, 0.02, 2e-7);
            NEAR(charts[0].minV, .98 - (axis == 0 ? .96 : .48) * scale, 2e-7);
            const double area = std::abs(uvTestSignedTriangleArea(mesh, 0))
                              + std::abs(uvTestSignedTriangleArea(mesh, 1));
            NEAR(area, 8.0 * (0.96 / 4.0) * (0.96 / 4.0) * scale * scale, 2e-7);
        });
    }

    suite.add("uv/box.physical_metre_area_jacobian", [](Test& t) {
        auto mesh = boxMesh({-1, -1.5f, -2}, {1, 1.5f, 2});
        const auto before = mesh;
        REQUIRE(uv_tools::projectUvBox(mesh));
        uvTestGeometryUnchanged(t, before, mesh);
        for (size_t tri = 0; tri < mesh.indices.size() / 3; ++tri)
            NEAR(std::abs(uvTestSignedTriangleArea(mesh, tri)),
                 uvTestWorldTriangleArea(before, tri), 2e-7);
    });

    for (bool spherical : {false, true}) {
        suite.add(spherical ? "uv/spherical.analytic_angles_and_wrap_seam"
                            : "uv/cylindrical.analytic_angles_and_wrap_seam",
                  [spherical](Test& t) {
            auto mesh = boxMesh({-1, -1.5f, -2}, {1, 1.5f, 2});
            REQUIRE(test::projectUv(mesh, spherical ? Kind::Spherical : Kind::Cylindrical));
            REQUIRE(finiteMesh(mesh) && mesh.uvs.size() == mesh.positions.size());
            for (size_t i = 0; i < mesh.positions.size(); ++i) {
                const Vec3d p = d3(mesh.positions[i]);
                const double longitude = std::atan2(p.x, p.z) / (2 * testPi);
                const double difference = double(mesh.uvs[i].x) - longitude;
                // Seam repair may add one whole U period, so U>1 is legal here.
                NEAR(difference - std::round(difference), 0.0, 2e-7);
                const double expectedV = spherical
                    ? 0.5 - std::asin(p.y / dLength(p)) / testPi : 0.5 - p.y / 3.0;
                NEAR(mesh.uvs[i].y, expectedV, 2e-7);
            }
            for (size_t tri = 0; tri < mesh.indices.size() / 3; ++tri) {
                double lo = 1e30, hi = -1e30;
                for (size_t k = 0; k < 3; ++k) {
                    const double u = mesh.uvs[mesh.indices[3 * tri + k]].x;
                    lo = std::min(lo, u); hi = std::max(hi, u);
                }
                CHECK(hi - lo <= 0.5 + 2e-7);
            }
        });
    }

    for (bool disconnected : {false, true}) {
        suite.add(disconnected ? "uv/atlas.disconnected_charts_density_and_packing"
                               : "uv/atlas.cuboid_charts_density_and_packing",
                  [disconnected](Test& t) {
            auto mesh = disconnected ? uvTestDisconnectedQuads()
                                     : boxMesh({-1, -1.5f, -2}, {1, 1.5f, 2});
            const auto before = mesh;
            const double padding = disconnected ? .04 : .025;
            REQUIRE(test::projectUv(mesh, Kind::Atlas, padding));
            uvTestGeometryUnchanged(t, before, mesh);
            uvTestPacked(t, mesh, disconnected ? 6 : 12, atlasMargin(mesh, padding));
            const double densitySquared = std::abs(uvTestSignedTriangleArea(mesh, 0))
                                        / uvTestWorldTriangleArea(before, 0);
            CHECK(densitySquared > 0);
            for (size_t tri = 0; tri < mesh.indices.size() / 3; ++tri)
                NEAR(std::abs(uvTestSignedTriangleArea(mesh, tri))
                     / uvTestWorldTriangleArea(before, tri), densitySquared, 3e-7);
        });
    }

    for (int scenario = 0; scenario < 6; ++scenario) {
        suite.add("uv/transform.signed_area_determinant_" + std::to_string(scenario),
                  [scenario](Test& t) {
            auto mesh = uvTestDisconnectedQuads();
            const auto before = mesh;
            std::array<double,2> translate{}, scale{1,1};
            double rotation = 0;
            const bool flipU = scenario == 2 || scenario == 3, flipV = scenario == 3;
            if (scenario == 0) translate = {.2, -.4};
            if (scenario == 1) { scale = {2.5, .4}; rotation = 37; translate = {.125, -.25}; }
            if (scenario == 2) { scale = {1.5, .5}; rotation = 19; }
            if (scenario == 3) { scale = {.75, 1.25}; rotation = -91; }
            if (scenario == 4) { scale = {-2, 3}; rotation = -73; translate = {.1, .1}; }
            if (scenario == 5) { scale = {0, 2}; rotation = 13; }
            const double determinant = scale[0] * scale[1] * (flipU ? -1 : 1) * (flipV ? -1 : 1);
            editor::uv::TransformPlan plan{};
            std::string error;
            REQUIRE(editor::uv::validateTransformRequest(translate, scale, flipU, flipV, rotation, {},
                        false, .01, plan, error) == editor::uv::Status::Ok);
            REQUIRE(applyTestTransform(mesh, plan));
            uvTestGeometryUnchanged(t, before, mesh);
            CHECK(mesh.indices == before.indices);
            CHECK(mesh.positions.size() == before.positions.size());
            for (size_t tri = 0; tri < mesh.indices.size() / 3; ++tri) {
                const double expected = uvTestSignedTriangleArea(before, tri) * determinant;
                // UV storage is Float32 and these fixtures include UVs near
                // +/-10; the allowance covers their affine arithmetic ULPs.
                NEAR(uvTestSignedTriangleArea(mesh, tri), expected,
                     8e-6 * std::max(1.0, std::abs(expected)));
            }
        });
    }

    for (bool aliases : {false, true}) {
        suite.add(aliases ? "uv/normalize.shading_aliases_preserve_connected_charts"
                          : "uv/normalize.uniform_scale_preserves_aspect_and_relative_area",
                  [aliases](Test& t) {
            auto mesh = uvTestDisconnectedQuads(aliases);
            const auto before = mesh;
            const auto oldCharts = uvTestCharts(before);
            REQUIRE(oldCharts.size() == 3);
            editor::uv::TransformPlan plan{};
            plan.normalize = true;
            plan.padding = .02;
            REQUIRE(applyTestTransform(mesh, plan));
            uvTestGeometryUnchanged(t, before, mesh);
            uvTestPacked(t, mesh, 3, 0.02);
            const double firstArea = std::abs(uvTestSignedTriangleArea(before, 0));
            const double scaleSquared = std::abs(uvTestSignedTriangleArea(mesh, 0)) / firstArea;
            REQUIRE(scaleSquared > 0);
            for (size_t tri = 0; tri < mesh.indices.size() / 3; ++tri) {
                NEAR(uvTestSignedTriangleArea(mesh, tri),
                     uvTestSignedTriangleArea(before, tri) * scaleSquared, 2e-7);
                for (size_t k = 0; k < 3; ++k) {
                    const u32 a = mesh.indices[3 * tri + k], b = mesh.indices[3 * tri + (k + 1) % 3];
                    const Vec2d oldEdge{double(before.uvs[b].x) - before.uvs[a].x,
                                       double(before.uvs[b].y) - before.uvs[a].y};
                    const Vec2d newEdge{double(mesh.uvs[b].x) - mesh.uvs[a].x,
                                       double(mesh.uvs[b].y) - mesh.uvs[a].y};
                    const double oldSquared = oldEdge.x * oldEdge.x + oldEdge.y * oldEdge.y;
                    const double newSquared = newEdge.x * newEdge.x + newEdge.y * newEdge.y;
                    NEAR(newSquared, oldSquared * scaleSquared, 3e-7);
                }
            }
            // Normalization must preserve each original UV chart as one connected
            // shape, even when its shared corners have shading aliases.
            const auto newCharts = uvTestCharts(mesh);
            CHECK(newCharts.size() == oldCharts.size());
        });
    }
}

// END UV TESTS

void addMeshUvTests(Suite& suite) { addMeshTests(suite); addUvTests(suite); }

// BEGIN SPLINE TESTS

// All cages below are authored directly. Expected curves use the Bernstein
// polynomial in long double, independently of spline_edit::evalCubic.
SplineCageData splineTestPolyline(std::initializer_list<Vec3d> points,
                                  bool closed = false) {
    SplineCageData cage;
    cage.nextId = 100;
    for (Vec3d p : points)
        cage.vertices.push_back({"sv" + std::to_string(cage.vertices.size()), p});
    SplineSequence seq;
    seq.id = "sq0";
    seq.first = 0;
    seq.closed = closed;
    const u32 n = static_cast<u32>(cage.vertices.size());
    const u32 edges = closed ? n : (n ? n - 1 : 0);
    for (u32 i = 0; i < edges; ++i) {
        SplineSegment s;
        s.id = "se" + std::to_string(i);
        s.a = i;
        s.b = (i + 1) % n;
        s.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(s);
    }
    if (!seq.segments.empty()) cage.sequences.push_back(seq);
    return cage;
}

SplineCageData splineTestSquare(bool withCell = false) {
    auto cage = splineTestPolyline(
        {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}}, true);
    if (withCell) {
        SplineCell cell;
        cell.loops.push_back({{0, false}, {1, false}, {2, false}, {3, false}});
        cage.sourceCells.push_back(cell);
    }
    return cage;
}

SplineCageData splineTestAsymmetricCubic() {
    auto cage = splineTestPolyline({{-2, 1.25, 4}, {3.75, -1.5, -2}});
    cage.segments[0].ha = {1.2, 3.8, -0.4};
    cage.segments[0].hb = {-2.2, -2.5, 1.6};
    cage.segments[0].hasBoundary = true;
    cage.segments[0].boundary = true;
    cage.segments[0].hasSoft = true;
    cage.segments[0].soft = true;
    cage.segments[0].approxAngle = 7.0;
    return cage;
}

SplineCageData splineTestThreeBranchStar() {
    SplineCageData cage;
    cage.vertices = {{"c", {0, 0, 0}}, {"x", {4, 0, 0}},
                     {"y", {0, 4, 0}}, {"z", {0, 0, 4}}};
    const std::array<Vec3d, 3> handles{{{1, 0, 0}, {0, 2, 0}, {0, 0, 3}}};
    for (u32 i = 0; i < 3; ++i) {
        SplineSegment segment;
        segment.id = "branch" + std::to_string(i);
        segment.a = 0;
        segment.b = i + 1;
        segment.ha = handles[i];
        cage.segments.push_back(segment);
    }
    return cage;
}

Vec3d splineTestBernstein(const SplineCageData& cage, u32 si, double parameter) {
    const auto& s = cage.segments.at(si);
    const Vec3d a = cage.vertices.at(s.a).pos;
    const Vec3d b = cage.vertices.at(s.b).pos;
    const long double u = parameter, v = 1.0L - u;
    const long double w0 = v * v * v, w1 = 3.0L * v * v * u;
    const long double w2 = 3.0L * v * u * u, w3 = u * u * u;
    const auto coordinate = [&](double p0, double h0, double p3, double h1) {
        return static_cast<double>(w0 * p0 + w1 * (static_cast<long double>(p0) + h0)
            + w2 * (static_cast<long double>(p3) + h1) + w3 * p3);
    };
    return {coordinate(a.x, s.ha.x, b.x, s.hb.x),
            coordinate(a.y, s.ha.y, b.y, s.hb.y),
            coordinate(a.z, s.ha.z, b.z, s.hb.z)};
}

double splineTestNorm(Vec3d v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

void splineTestNear(Test& t, Vec3d actual, Vec3d expected, double tolerance) {
    // A Euclidean error bound, rather than a separate allowance on each axis.
    NEAR(splineTestNorm(actual - expected), 0.0, tolerance);
}

bool splineTestSequenceConnected(const SplineCageData& cage,
                                 const SplineSequence& seq) {
    if (seq.first >= cage.vertices.size() || seq.segments.empty()) return false;
    u32 current = seq.first;
    for (u32 si : seq.segments) {
        if (si >= cage.segments.size()) return false;
        const auto& s = cage.segments[si];
        if (s.a == current) current = s.b;
        else if (s.b == current) current = s.a;
        else return false;
    }
    return !seq.closed || current == seq.first;
}

void splineTestReferences(Test& t, const SplineCageData& cage) {
    for (const auto& v : cage.vertices)
        CHECK(std::isfinite(v.pos.x) && std::isfinite(v.pos.y) && std::isfinite(v.pos.z));
    for (const auto& s : cage.segments) {
        REQUIRE(s.a < cage.vertices.size() && s.b < cage.vertices.size());
        CHECK(s.a != s.b);
        CHECK(std::isfinite(s.ha.x) && std::isfinite(s.ha.y) && std::isfinite(s.ha.z));
        CHECK(std::isfinite(s.hb.x) && std::isfinite(s.hb.y) && std::isfinite(s.hb.z));
    }
    for (const auto& seq : cage.sequences) {
        REQUIRE(seq.first < cage.vertices.size());
        CHECK(splineTestSequenceConnected(cage, seq));
    }
    for (const auto& cell : cage.sourceCells) {
        CHECK(!cell.loops.empty());
        for (const auto& loop : cell.loops) {
            REQUIRE(loop.size() >= 2);
            for (size_t i = 0; i < loop.size(); ++i) {
                const auto& e = loop[i];
                const auto& next = loop[(i + 1) % loop.size()];
                REQUIRE(e.edge < cage.segments.size() && next.edge < cage.segments.size());
                const auto& a = cage.segments[e.edge];
                const auto& b = cage.segments[next.edge];
                const u32 end = e.reversed ? a.a : a.b;
                const u32 start = next.reversed ? b.b : b.a;
                CHECK(end == start);
            }
        }
    }
}

double splineTestRingAreaXY(const SplineCageData& cage,
                            const std::vector<u32>& edges) {
    long double twiceArea = 0;
    for (u32 si : edges) {
        const auto& s = cage.segments.at(si);
        const auto& a = cage.vertices.at(s.a).pos;
        const auto& b = cage.vertices.at(s.b).pos;
        twiceArea += static_cast<long double>(a.x) * b.y
                   - static_cast<long double>(a.y) * b.x;
    }
    return static_cast<double>(twiceArea * 0.5L);
}

double splineTestCellArea(const SplineCageData& cage, const SplineCell& cell) {
    if (cell.loops.size() != 1 || cell.loops[0].size() < 3) return 0;
    std::vector<Vec3d> p;
    for (const auto& ref : cell.loops[0]) {
        const auto& s = cage.segments.at(ref.edge);
        p.push_back(cage.vertices.at(ref.reversed ? s.b : s.a).pos);
    }
    Vec3d twiceArea{};
    for (size_t i = 0; i < p.size(); ++i) {
        const auto& a = p[i];
        const auto& b = p[(i + 1) % p.size()];
        twiceArea = twiceArea + Vec3d{a.y * b.z - a.z * b.y,
                                     a.z * b.x - a.x * b.z,
                                     a.x * b.y - a.y * b.x};
    }
    return splineTestNorm(twiceArea) * 0.5;
}

void addSplineTests(Suite& suite) {
    for (double split : {0.03, 0.17, 0.5, 0.81, 0.97}) {
        suite.add("spline/subdivide.bernstein.t=" + std::to_string(split),
                  [split](Test& t) {
            auto cage = splineTestAsymmetricCubic();
            const auto original = cage;
            const u32 inserted = spline_edit::subdivideSegmentAt(cage, 0, split);
            REQUIRE(inserted < cage.vertices.size());
            REQUIRE(cage.vertices.size() == 3 && cage.segments.size() == 2);
            splineTestNear(t, cage.vertices[inserted].pos,
                          splineTestBernstein(original, 0, split), 1e-9);
            splineTestNear(t, cage.vertices[0].pos, original.vertices[0].pos, 0);
            splineTestNear(t, cage.vertices[1].pos, original.vertices[1].pos, 0);
            CHECK(cage.segments[0].a == 0 && cage.segments[0].b == inserted);
            CHECK(cage.segments[1].a == inserted && cage.segments[1].b == 1);
            // Twenty global parameters including both original endpoints.
            for (int i = 0; i < 20; ++i) {
                const double u = static_cast<double>(i) / 19.0;
                const u32 si = u <= split ? 0u : 1u;
                const double local = u <= split ? u / split : (u - split) / (1.0 - split);
                splineTestNear(t, splineTestBernstein(cage, si, local),
                              splineTestBernstein(original, 0, u), 1e-9);
            }
            for (const auto& s : cage.segments) {
                CHECK(s.hasBoundary && s.boundary && s.hasSoft && s.soft);
                REQUIRE(s.approxAngle.has_value());
                NEAR(*s.approxAngle, 7.0, 0.0);
            }
            REQUIRE(cage.sequences.size() == 1);
            CHECK(cage.sequences[0].segments == std::vector<u32>({0, 1}));
            splineTestReferences(t, cage);
        });
    }

    suite.add("spline/subdivide.forward_and_reversed_cell_loops", [](Test& t) {
        auto cage = splineTestSquare(true);
        SplineCell reverseCell;
        reverseCell.loops.push_back({{0, true}, {3, true}, {2, true}, {1, true}});
        cage.sourceCells.push_back(reverseCell);
        cage.sequences[0].first = 1;
        cage.sequences[0].segments = {0, 3, 2, 1};
        REQUIRE(spline_edit::subdivideSegmentAt(cage, 0, 0.37) == 4);
        REQUIRE(cage.sourceCells.size() == 2);
        CHECK(cage.sourceCells[0].loops[0].size() == 5);
        CHECK(cage.sourceCells[1].loops[0].size() == 5);
        CHECK(cage.sequences[0].segments == std::vector<u32>({4, 0, 3, 2, 1}));
        CHECK(cage.sequences[0].closed);
        splineTestReferences(t, cage);
    });

    suite.add("spline/handles.hard_changes_only_selected_star", [](Test& t) {
        auto cage = splineTestPolyline({{-3, 0, 0}, {0, 0, 0}, {6, 0, 0}});
        cage.segments[0].ha = {0.2, 0.3, 0.4};
        cage.segments[0].hb = {-1, -0.4, 0.2};
        cage.segments[1].ha = {2, 0.8, -0.4};
        cage.segments[1].hb = {-0.3, 0.1, 0.2};
        const auto original = cage;
        REQUIRE(spline_edit::setVertexHandles(cage, std::array{1u}, spline_edit::TangentMode::Hard));
        splineTestNear(t, cage.segments[0].hb, {}, 0);
        splineTestNear(t, cage.segments[1].ha, {}, 0);
        splineTestNear(t, cage.segments[0].ha, original.segments[0].ha, 0);
        splineTestNear(t, cage.segments[1].hb, original.segments[1].hb, 0);
        for (u32 i = 0; i < 3; ++i)
            splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
        CHECK(!spline_edit::vertexHasTangents(cage, 1));
        splineTestReferences(t, cage);
    });

    suite.add("spline/handles.soft_chord_lengths_and_idempotence", [](Test& t) {
        auto cage = splineTestPolyline({{-3, 0, 0}, {0, 0, 0}, {6, 0, 0}});
        cage.segments[0].ha = {0.2, 0.3, 0.4};
        cage.segments[1].hb = {-0.3, 0.1, 0.2};
        const auto original = cage;
        REQUIRE(spline_edit::setVertexHandles(cage, std::array{1u}, spline_edit::TangentMode::Soft));
        splineTestNear(t, cage.segments[0].hb, {-1, 0, 0}, 1e-12);
        splineTestNear(t, cage.segments[1].ha, {2, 0, 0}, 1e-12);
        splineTestNear(t, cage.segments[0].ha, original.segments[0].ha, 0);
        splineTestNear(t, cage.segments[1].hb, original.segments[1].hb, 0);
        CHECK(!spline_edit::setVertexHandles(cage, std::array{1u}, spline_edit::TangentMode::Soft));
        splineTestNear(t, cage.segments[0].hb, {-1, 0, 0}, 1e-12);
        splineTestNear(t, cage.segments[1].ha, {2, 0, 0}, 1e-12);
        splineTestReferences(t, cage);
    });

    suite.add("spline/handles.equal_opposite_vectors", [](Test& t) {
        auto cage = splineTestPolyline({{-3, 0, 0}, {0, 0, 0}, {0, 3, 0}});
        cage.segments[0].hb = {-3, 0, 0};
        cage.segments[1].ha = {0, 1, 0};
        REQUIRE(spline_edit::setVertexHandles(cage, std::array{1u}, spline_edit::TangentMode::Equal));
        const double inv = 2.0 / std::sqrt(10.0);
        splineTestNear(t, cage.segments[0].hb, {-3 * inv, -inv, 0}, 1e-12);
        splineTestNear(t, cage.segments[1].ha, {3 * inv, inv, 0}, 1e-12);
        NEAR(splineTestNorm(cage.segments[0].hb), 2.0, 1e-12);
        NEAR(splineTestNorm(cage.segments[1].ha), 2.0, 1e-12);
        splineTestReferences(t, cage);
    });

    suite.add("spline/handles.equal_branch_lengths_preserve_directions", [](Test& t) {
        auto cage = splineTestThreeBranchStar();
        REQUIRE(spline_edit::setVertexHandles(cage, std::array{0u}, spline_edit::TangentMode::Equal));
        splineTestNear(t, cage.segments[0].ha, {2, 0, 0}, 1e-12);
        splineTestNear(t, cage.segments[1].ha, {0, 2, 0}, 1e-12);
        splineTestNear(t, cage.segments[2].ha, {0, 0, 2}, 1e-12);
        splineTestReferences(t, cage);
    });

    for (bool mirror : {true, false}) {
        suite.add(mirror ? "spline/handles.move_mirrored" : "spline/handles.move_broken",
                  [mirror](Test& t) {
            auto cage = splineTestPolyline({{-3, 0, 0}, {0, 0, 0}, {6, 0, 0}});
            cage.segments[0].hb = {-1, 0, 0};
            cage.segments[1].ha = {2, 0, 0};
            cage.segments[0].ha = {0.5, 0.1, 0};
            cage.segments[1].hb = {-0.5, -0.1, 0};
            const auto original = cage;
            spline_edit::ControlDrag drag;
            REQUIRE(drag.bind(cage,{.activeHandle={0,false}}));
            REQUIRE(drag.setHandle(cage,{0,3,4},!mirror));
            splineTestNear(t, cage.segments[0].hb, {0, 3, 4}, 0);
            splineTestNear(t, cage.segments[1].ha,
                          mirror ? Vec3d{0, -1.2, -1.6} : Vec3d{2, 0, 0}, 1e-12);
            splineTestNear(t, cage.segments[0].ha, original.segments[0].ha, 0);
            splineTestNear(t, cage.segments[1].hb, original.segments[1].hb, 0);
            for (u32 i = 0; i < 3; ++i)
                splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
            splineTestReferences(t, cage);
        });
    }

    suite.add("spline/handles.branch_rotation_preserves_angles_and_lengths", [](Test& t) {
        auto cage = splineTestThreeBranchStar();
        spline_edit::ControlDrag drag;
        REQUIRE(drag.bind(cage,{.activeHandle={0,true}}));
        REQUIRE(drag.setHandle(cage,{0,1,0},false));
        splineTestNear(t, cage.segments[0].ha, {0, 1, 0}, 1e-12);
        splineTestNear(t, cage.segments[1].ha, {-2, 0, 0}, 1e-12);
        splineTestNear(t, cage.segments[2].ha, {0, 0, 3}, 1e-12);
        splineTestReferences(t, cage);
    });

    suite.add("spline/outline.single_edge_exact_distance_and_selection_scope", [](Test& t) {
        auto cage = splineTestPolyline({{0, 0, 0}, {2, 0, 0}, {2, 3, 0}});
        const auto original = cage;
        const auto result = spline_edit::outlineSplineSelection(
            cage, std::array<u32, 1>{0}, 0.25, false);
        REQUIRE(result.size() == 1 && cage.vertices.size() == 5);
        REQUIRE(result[0] < cage.segments.size());
        const auto& s = cage.segments[result[0]];
        splineTestNear(t, cage.vertices[s.a].pos, {0, -0.25, 0}, 1e-12);
        splineTestNear(t, cage.vertices[s.b].pos, {2, -0.25, 0}, 1e-12);
        CHECK(cage.segments.size() == 3);
        CHECK(cage.sourceCells.empty());
        for (u32 i = 0; i < 3; ++i)
            splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
        splineTestReferences(t, cage);
    });

    for (bool connect : {false, true}) {
        suite.add(connect ? "spline/outline.square_connected_offset_and_annulus"
                          : "spline/outline.square_detached_offset",
                  [connect](Test& t) {
            auto cage = splineTestSquare();
            const auto original = cage;
            const auto ring = spline_edit::outlineSplineSelection(
                cage, std::array<u32, 4>{0, 1, 2, 3}, 0.25, connect);
            REQUIRE(ring.size() == 4 && cage.vertices.size() == 8);
            CHECK(cage.segments.size() == (connect ? 12u : 8u));
            CHECK(cage.sourceCells.size() == (connect ? 4u : 0u));
            for (u32 i = 0; i < 4; ++i)
                splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
            for (u32 si : ring) {
                REQUIRE(si < cage.segments.size());
                const auto& s = cage.segments[si];
                const auto& a = cage.vertices[s.a].pos;
                const auto& b = cage.vertices[s.b].pos;
                // Parallel-line offset: each supporting line must be 0.25
                // from the original side; square corners need a miter.
                NEAR(std::abs(a.x), 1.25, 1e-12);
                NEAR(std::abs(a.y), 1.25, 1e-12);
                NEAR(splineTestNorm(b - a), 2.5, 1e-12);
                NEAR(a.z, 0.0, 0.0);
            }
            NEAR(splineTestRingAreaXY(cage, ring), 6.25, 1e-12);
            if (connect && cage.sourceCells.size() == 4) {
                double area = 0;
                std::map<u32, unsigned> incidence;
                for (const auto& cell : cage.sourceCells) {
                    REQUIRE(cell.loops.size() == 1 && cell.loops[0].size() == 4);
                    area += splineTestCellArea(cage, cell);
                    for (const auto& e : cell.loops[0]) ++incidence[e.edge];
                }
                NEAR(area, 6.25 - 4.0, 1e-12);
                unsigned boundary = 0, interior = 0;
                for (const auto& [edge, n] : incidence) {
                    (void)edge;
                    CHECK(n == 1 || n == 2);
                    boundary += n == 1;
                    interior += n == 2;
                }
                CHECK(boundary == 8 && interior == 4);
            }
            splineTestReferences(t, cage);
        });
    }

    suite.add("spline/bevel.right_angle_radius_midpoint_and_tangency", [](Test& t) {
        auto cage = splineTestPolyline({{-2, 0, 0}, {0, 0, 0}, {0, 2, 0}});
        REQUIRE(spline_edit::bevelSplineVertices(cage, std::array<u32, 1>{1}, 0.25) == 1);
        REQUIRE(cage.vertices.size() == 4 && cage.segments.size() == 3);
        const auto& arc = cage.segments[2];
        splineTestNear(t, cage.vertices[arc.a].pos, {-0.25, 0, 0}, 1e-12);
        splineTestNear(t, cage.vertices[arc.b].pos, {0, 0.25, 0}, 1e-12);
        const double q = 0.25 / std::sqrt(2.0);
        splineTestNear(t, splineTestBernstein(cage, 2, 0.5), {-0.25 + q, 0.25 - q, 0}, 1e-9);
        CHECK(arc.ha.x > 0 && arc.hb.y < 0);
        NEAR(arc.ha.y, 0.0, 0.0);
        NEAR(arc.ha.z, 0.0, 0.0);
        NEAR(arc.hb.x, 0.0, 0.0);
        NEAR(arc.hb.z, 0.0, 0.0);
        const double kappa = 4.0 * (std::sqrt(2.0) - 1.0) / 3.0;
        NEAR(splineTestNorm(arc.ha), 0.25 * kappa, 1e-9);
        NEAR(splineTestNorm(arc.hb), 0.25 * kappa, 1e-9);
        CHECK(arc.hasSoft && arc.soft);
        // Sequence continuity is checked separately below, so it cannot hide
        // the geometric quarter-circle checks.
    });

    suite.add("spline/bevel.preserves_closed_sequence_and_source_cell", [](Test& t) {
        auto cage = splineTestSquare(true);
        REQUIRE(spline_edit::bevelSplineVertices(cage, std::array<u32, 1>{0}, 0.25) == 1);
        REQUIRE(cage.vertices.size() == 5 && cage.segments.size() == 5);
        REQUIRE(cage.sequences.size() == 1 && cage.sourceCells.size() == 1);
        CHECK(cage.sequences[0].closed);
        CHECK(cage.sequences[0].segments.size() == 5);
        REQUIRE(cage.sourceCells[0].loops.size() == 1);
        CHECK(cage.sourceCells[0].loops[0].size() == 5);
        splineTestReferences(t, cage);
    });

    suite.add("spline/extrude.adjacent_segments_share_one_rail_and_translate_curves", [](Test& t) {
        auto cage = splineTestPolyline({{0, 0, 0}, {2, 0, 0}, {2, 1, 0}});
        cage.segments[0].ha = {0.4, 0.3, 0.2};
        cage.segments[0].hb = {-0.3, 0.2, -0.1};
        const auto original = cage;
        const Vec3d offset{0.25, -0.5, 3};
        const auto frontier = spline_edit::extrudeSplineSegments(
            cage, std::array<u32, 2>{0, 1}, offset);
        REQUIRE(frontier.size() == 2);
        CHECK(cage.vertices.size() == 6 && cage.segments.size() == 7);
        REQUIRE(cage.sourceCells.size() == 2);
        for (u32 i = 0; i < 3; ++i)
            splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
        for (u32 k = 0; k < 2; ++k) {
            REQUIRE(frontier[k] < cage.segments.size());
            for (int i = 0; i < 20; ++i) {
                const double u = static_cast<double>(i) / 19.0;
                splineTestNear(t, splineTestBernstein(cage, frontier[k], u),
                              splineTestBernstein(original, k, u) + offset, 1e-12);
            }
        }
        std::map<u32, unsigned> incidence;
        for (const auto& cell : cage.sourceCells) {
            REQUIRE(cell.loops.size() == 1 && cell.loops[0].size() == 4);
            for (const auto& e : cell.loops[0]) ++incidence[e.edge];
        }
        unsigned shared = 0;
        for (const auto& [edge, n] : incidence) {
            (void)edge;
            CHECK(n <= 2);
            shared += n == 2;
        }
        CHECK(shared == 1);
        splineTestReferences(t, cage);
    });

    suite.add("spline/extrude.closed_square_wall_area_and_incidence", [](Test& t) {
        auto cage = splineTestSquare();
        const auto frontier = spline_edit::extrudeSplineSegments(
            cage, std::array<u32, 4>{0, 1, 2, 3}, {0, 0, 3});
        REQUIRE(frontier.size() == 4 && cage.sourceCells.size() == 4);
        CHECK(cage.vertices.size() == 8 && cage.segments.size() == 12);
        double area = 0;
        std::map<u32, unsigned> incidence;
        for (const auto& cell : cage.sourceCells) {
            area += splineTestCellArea(cage, cell);
            for (const auto& e : cell.loops[0]) ++incidence[e.edge];
        }
        NEAR(area, 8.0 * 3.0, 1e-12);
        unsigned boundary = 0, interior = 0;
        for (const auto& [edge, n] : incidence) {
            (void)edge;
            CHECK(n == 1 || n == 2);
            boundary += n == 1;
            interior += n == 2;
        }
        CHECK(boundary == 8 && interior == 4);
        splineTestReferences(t, cage);
    });

    suite.add("spline/delete.degree_two_preserves_outer_controls", [](Test& t) {
        auto cage = splineTestPolyline({{0, 0, 0}, {1, 0, 0}, {4, 0, 0}});
        cage.segments[0].ha = {0.4, 0.2, 0};
        cage.segments[1].hb = {-0.7, -0.1, 0};
        spline_edit::SplineSelection selection;
        selection.vertices = {1};
        CHECK(spline_edit::deleteSplineSelection(cage, selection, true) > 0);
        REQUIRE(cage.vertices.size() == 2 && cage.segments.size() == 1);
        CHECK(selection.empty());
        splineTestNear(t, cage.vertices[cage.segments[0].a].pos, {0, 0, 0}, 0);
        splineTestNear(t, cage.vertices[cage.segments[0].b].pos, {4, 0, 0}, 0);
        splineTestNear(t, cage.segments[0].ha, {0.4, 0.2, 0}, 0);
        splineTestNear(t, cage.segments[0].hb, {-0.7, -0.1, 0}, 0);
        splineTestReferences(t, cage);
    });

    suite.add("spline/delete.degree_two_inverts_verified_de_casteljau_split", [](Test& t) {
        auto cage = splineTestAsymmetricCubic();
        const auto original = cage;
        const u32 knot = spline_edit::subdivideSegmentAt(cage, 0, 0.37);
        REQUIRE(knot < cage.vertices.size());
        spline_edit::SplineSelection selection;
        selection.vertices = {knot};
        CHECK(spline_edit::deleteSplineSelection(cage, selection, true) > 0);
        REQUIRE(cage.vertices.size() == 2 && cage.segments.size() == 1);
        splineTestNear(t, cage.segments[0].ha, original.segments[0].ha, 1e-9);
        splineTestNear(t, cage.segments[0].hb, original.segments[0].hb, 1e-9);
        for (int i = 0; i < 20; ++i) {
            const double u = static_cast<double>(i) / 19.0;
            splineTestNear(t, splineTestBernstein(cage, 0, u),
                          splineTestBernstein(original, 0, u), 1e-9);
        }
        splineTestReferences(t, cage);
    });

    suite.add("spline/delete.adjacent_degree_two_run_keeps_connected_chain", [](Test& t) {
        auto cage = splineTestPolyline(
            {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}, {4, 0, 0}});
        spline_edit::SplineSelection selection;
        selection.vertices = {1, 2, 3};
        CHECK(spline_edit::deleteSplineSelection(cage, selection, true) > 0);
        CHECK(selection.empty());
        CHECK(cage.vertices.size() == 2);
        REQUIRE(cage.segments.size() == 1);
        splineTestNear(t, cage.vertices[cage.segments[0].a].pos, {0, 0, 0}, 0);
        splineTestNear(t, cage.vertices[cage.segments[0].b].pos, {4, 0, 0}, 0);
        REQUIRE(cage.sequences.size() == 1);
        splineTestReferences(t, cage);
    });

    suite.add("spline/delete.degree_two_closed_sequence_remains_closed", [](Test& t) {
        auto cage = splineTestSquare(true);
        spline_edit::SplineSelection selection;
        selection.vertices = {1};
        CHECK(spline_edit::deleteSplineSelection(cage, selection, true) > 0);
        REQUIRE(cage.vertices.size() == 3 && cage.segments.size() == 3);
        REQUIRE(cage.sequences.size() == 1);
        CHECK(cage.sequences[0].closed);
        REQUIRE(cage.sourceCells.size() == 1 && cage.sourceCells[0].loops.size() == 1);
        CHECK(cage.sourceCells[0].loops[0].size() == 3);
        splineTestReferences(t, cage);
    });

    suite.add("spline/delete.explicit_segment_is_cut_without_dissolve", [](Test& t) {
        auto cage = splineTestSquare(true);
        spline_edit::SplineSelection selection;
        selection.segments = {1};
        CHECK(spline_edit::deleteSplineSelection(cage, selection, true) > 0);
        CHECK(cage.vertices.size() == 4 && cage.segments.size() == 3);
        CHECK(cage.sourceCells.empty());
        CHECK(selection.empty());
        REQUIRE(cage.sequences.size() == 1);
        CHECK(!cage.sequences[0].closed);
        // Explicit cuts need not preserve a single ordered sequence; the
        // source cell referencing the removed boundary must be invalidated.
        for (const auto& s : cage.segments)
            CHECK(!((s.a == 1 && s.b == 2) || (s.a == 2 && s.b == 1)));
    });

    suite.add("spline/auto_weld.stationary_position_degenerate_removal_and_remaps", [](Test& t) {
        auto cage = splineTestPolyline(
            {{0, 0, 0}, {2, 0, 0}, {2, 1, 0}, {0, 1, 0}, {0, 0.0001, 0}}, true);
        SplineCell cell;
        cell.loops.push_back({{0, false}, {1, false}, {2, false}, {3, false}, {4, false}});
        cage.sourceCells.push_back(cell);
        const Vec3d stationary = cage.vertices[0].pos;
        const u32 target = spline_edit::autoWeldSplineVertex(cage, 4, 0.001);
        REQUIRE(target < cage.vertices.size());
        splineTestNear(t, cage.vertices[target].pos, stationary, 0);
        CHECK(cage.vertices.size() == 4 && cage.segments.size() == 4);
        REQUIRE(cage.sequences.size() == 1 && cage.sourceCells.size() == 1);
        CHECK(cage.sequences[0].closed && cage.sequences[0].segments.size() == 4);
        CHECK(cage.sourceCells[0].loops[0].size() == 4);
        std::vector<unsigned> degree(cage.vertices.size());
        for (const auto& s : cage.segments) {
            REQUIRE(s.a < degree.size() && s.b < degree.size());
            ++degree[s.a]; ++degree[s.b];
        }
        for (unsigned d : degree) CHECK(d == 2);
        splineTestReferences(t, cage);
    });

    for (bool distinctCurve : {false, true}) {
        suite.add(distinctCurve ? "spline/auto_weld.retains_distinct_parallel_curves"
                                : "spline/auto_weld.coincident_span_keeps_stationary_span",
                  [distinctCurve](Test& t) {
            auto cage = splineTestPolyline({{0, 0, 0}, {2, 0, 0}});
            cage.segments[0].ha = {0.5, 0, 0};
            cage.segments[0].hb = {-0.5, 0, 0};
            cage.vertices.push_back({"moved", {0, 0.0001, 0}});
            auto movingSpan = cage.segments[0];
            movingSpan.id = "moving_span";
            movingSpan.a = 2;
            if (distinctCurve) movingSpan.ha = {0.5, 0.75, 0};
            cage.segments.push_back(movingSpan);
            const auto stationarySpan = cage.segments[0];
            const u32 target = spline_edit::autoWeldSplineVertex(cage, 2, 0.001);
            REQUIRE(target < cage.vertices.size());
            splineTestNear(t, cage.vertices[target].pos, {0, 0, 0}, 0);
            CHECK(cage.vertices.size() == 2);
            CHECK(cage.segments.size() == (distinctCurve ? 2u : 1u));
            const auto it = std::find_if(cage.segments.begin(), cage.segments.end(),
                [&](const auto& s) { return s.id == stationarySpan.id; });
            REQUIRE(it != cage.segments.end());
            splineTestNear(t, it->ha, stationarySpan.ha, 0);
            splineTestNear(t, it->hb, stationarySpan.hb, 0);
            if (distinctCurve && cage.segments.size() == 2)
                CHECK(splineTestNorm(splineTestBernstein(cage, 0, 0.5)
                                  - splineTestBernstein(cage, 1, 0.5)) > 0.1);
            splineTestReferences(t, cage);
        });
    }

    suite.add("spline/auto_weld.outside_tolerance_is_noop", [](Test& t) {
        auto cage = splineTestAsymmetricCubic();
        const auto original = cage;
        CHECK(spline_edit::autoWeldSplineVertex(cage, 1, 0.001) == kInvalidU32);
        CHECK(cage.vertices.size() == original.vertices.size());
        CHECK(cage.segments.size() == original.segments.size());
        for (u32 i = 0; i < 2; ++i)
            splineTestNear(t, cage.vertices[i].pos, original.vertices[i].pos, 0);
        splineTestNear(t, cage.segments[0].ha, original.segments[0].ha, 0);
        splineTestNear(t, cage.segments[0].hb, original.segments[0].hb, 0);
        splineTestReferences(t, cage);
    });
}

// END SPLINE TESTS

// BEGIN CAD TESTS
// Analytic fixtures deliberately avoid the production primitive generators.
void cadAppendCage(SplineCageData& target, SplineCageData source) {
    const u32 vertexBase=static_cast<u32>(target.vertices.size());
    const u32 segmentBase=static_cast<u32>(target.segments.size());
    const std::string prefix="cad_hole_";
    for (auto& vertex:source.vertices) { vertex.id=prefix+vertex.id; target.vertices.push_back(vertex); }
    for (auto& segment:source.segments) {
        segment.a+=vertexBase; segment.b+=vertexBase;
        segment.id=prefix+segment.id; segment.sequence=prefix+segment.sequence;
        target.segments.push_back(segment);
    }
    for (auto& sequence:source.sequences) {
        sequence.id=prefix+sequence.id;
        if (sequence.first!=kInvalidU32) sequence.first+=vertexBase;
        for (u32& index:sequence.segments) index+=segmentBase;
        target.sequences.push_back(sequence);
    }
    target.nextId+=source.nextId;
}
SplineCageData cadSquareProfile(double side, double holeRadius=0) {
    const double h=side/2;
    auto profile=lineCage({{-h,-h,0},{h,-h,0},{h,h,0},{-h,h,0}},true);
    profile.approxAngle=2;
    if (holeRadius>0) cadAppendCage(profile,circleCage(holeRadius));
    return profile;
}
void cadAssertAttributes(Test& t, const CanonicalMesh& mesh) {
    CHECK(finiteMesh(mesh));
    CHECK(!mesh.hasAuthoredUv);
    CHECK(mesh.uvs.empty() || mesh.uvs.size()==mesh.positions.size());
    CHECK(mesh.triEdgeFlags.size()==mesh.indices.size()/3);
    CHECK(mesh.normals.size()==mesh.positions.size());
    double normalLengthError=0;
    for (const Vec3f n:mesh.normals)
        normalLengthError=std::max(normalLengthError,std::abs(dLength(d3(n))-1.0));
    NEAR(normalLengthError,0,2e-5);
}
void cadAssertCapSize(Test& t, const CanonicalMesh& mesh, double z, double halfWidth) {
    size_t count=0;
    double maxX=0,maxY=0;
    for (Vec3f p:mesh.positions) if (std::abs(p.z-z)<2e-6) {
        ++count; maxX=std::max(maxX,std::abs(static_cast<double>(p.x)));
        maxY=std::max(maxY,std::abs(static_cast<double>(p.y)));
    }
    CHECK(count>=4);
    NEAR(maxX,halfWidth,3e-6); NEAR(maxY,halfWidth,3e-6);
}
// Integrate A(s)=(S-2s)^2-pi*(r+s)^2 through one end bevel. With
// no hole the second term is absent. I1=int s dz and I2=int s^2 dz
// are closed forms for a straight chamfer or a circular quarter fillet.
double cadFilletDeficit(double side, double holeRadius, double b, bool round) {
    const double i1=round?b*b*(1-testPi/4):b*b/2;
    const double i2=round?b*b*b*(5.0/3-testPi/2):b*b*b/3;
    const double perimeter=4*side+(holeRadius>0?2*testPi*holeRadius:0);
    const double quadratic=4-(holeRadius>0?testPi:0);
    return perimeter*i1-quadratic*i2;
}
void cadAssertRingRadius(Test& t, const CanonicalMesh& mesh, double z, double radius,
                         double cx=0, double cy=0) {
    size_t count=0; double maxError=0;
    for (Vec3f p:mesh.positions) if (std::abs(p.z-z)<2e-6) {
        ++count; maxError=std::max(maxError,std::abs(std::hypot(p.x-cx,p.y-cy)-radius));
    }
    CHECK(count>0);
    // The four-cubic circle has <= 2.73e-4 relative radial error.
    NEAR(maxError,0,2.8e-4*radius+2e-6);
}
SplineCageData cadCircle(double radius, u8 axis=2) {
    auto profile=circleCage(radius,axis);
    profile.approxAngle=2;
    return profile;
}
void addCadTests(Suite& suite) {
    suite.add("cad/extrude_square_circular_hole_volume_area_normals",[](Test& t) {
        constexpr double side=4,r=0.6,depth=2.5;
        cad::ExtrudeParams p; p.depth=depth; p.bevelSize=0;
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.extrude=p},{cadSquareProfile(side,r)},out));
        assertClosed(t,out); cadAssertAttributes(t,out);
        CHECK(meshFacts(out).euler==0); // One through hole: genus one.
        const double area=side*side-testPi*r*r;
        // Cubic-circle radial error and chord area error at 2 degrees
        // together are below 0.1% of the circular contribution.
        NEAR(signedVolume(out),area*depth,0.001*testPi*r*r*depth);
        NEAR(surfaceArea(out),2*area+(4*side+2*testPi*r)*depth,0.004);
        size_t badCapNormals=0,badHoleNormals=0,badOuterNormals=0;
        for (size_t i=0;i<out.indices.size();i+=3) {
            const Vec3d a=d3(out.positions[out.indices[i]]),b=d3(out.positions[out.indices[i+1]]),c=d3(out.positions[out.indices[i+2]]);
            const Vec3d normal=dCross(b-a,c-a),center=(a+b+c)*(1.0/3);
            if (std::abs(a.z)<1e-6&&std::abs(b.z)<1e-6&&std::abs(c.z)<1e-6) badCapNormals+=normal.z>=0;
            else if (std::abs(a.z-depth)<1e-6&&std::abs(b.z-depth)<1e-6&&std::abs(c.z-depth)<1e-6) badCapNormals+=normal.z<=0;
            else if (std::hypot(center.x,center.y)<r+0.01) badHoleNormals+=normal.x*center.x+normal.y*center.y>=0;
            else badOuterNormals+=normal.x*center.x+normal.y*center.y<=0;
        }
        NEAR(badCapNormals,0,0); NEAR(badHoleNormals,0,0); NEAR(badOuterNormals,0,0);
    });
    for (int direction=0;direction<3;++direction) {
        const std::array<std::string,3> labels{"negative_depth","oblique_profile","reversed_profile"};
        suite.add("cad/extrude_hole_"+labels[direction],[direction](Test& t) {
            constexpr double side=4,r=0.6;
            cad::ExtrudeParams p; p.depth=2.5; p.bevelSize=0;
            if (direction==0) p.depth=-p.depth;
            auto profile=cadSquareProfile(side,r);
            const auto rotation=Mat4d::rotationX(direction==1?0.7:direction==2?testPi:0.);
            const auto normal=rotation.transformVector({0,0,1});
            for (auto& v:profile.vertices) v.pos=rotation.transformPoint(v.pos);
            for (auto& s:profile.segments) {
                s.ha=rotation.transformVector(s.ha);
                s.hb=rotation.transformVector(s.hb);
            }
            CanonicalMesh out;
            REQUIRE(test::generatorMesh({.extrude=p},{profile},out));
            assertClosed(t,out); cadAssertAttributes(t,out);
            const double expected=(side*side-testPi*r*r)*std::abs(p.depth);
            NEAR(signedVolume(out),expected,0.001*testPi*r*r*std::abs(p.depth));
            double lo=std::numeric_limits<double>::infinity(),hi=-lo;
            for (const auto v:out.positions) {
                const auto h=dot(d3(v),normal);
                lo=std::min(lo,h); hi=std::max(hi,h);
            }
            NEAR(hi-lo,std::abs(p.depth),2e-6);
        });
    }
    for (bool startRound:{false,true}) for (bool endRound:{false,true}) {
        suite.add(std::string("cad/extrude_independent_fillets_")+(startRound?"round":"flat")+"_"+(endRound?"round":"flat"),
                  [startRound,endRound](Test& t) {
            constexpr double side=4,depth=3,start=0.15,end=0.35;
            cad::ExtrudeParams p; p.depth=depth; p.bevelSize=0.9;
            p.startBevelSize=start; p.endBevelSize=end;
            p.startBevelRound=startRound; p.endBevelRound=endRound;
            CanonicalMesh out;
            REQUIRE(test::generatorMesh({.extrude=p},{cadSquareProfile(side)},out));
            assertClosed(t,out); cadAssertAttributes(t,out); CHECK(meshFacts(out).euler==2);
            cadAssertCapSize(t,out,0,side/2-start); cadAssertCapSize(t,out,depth,side/2-end);
            const double expected=side*side*depth-cadFilletDeficit(side,0,start,startRound)-cadFilletDeficit(side,0,end,endRound);
            // A conservative eight-chord error bound for each fillet is
            // the difference between a circular sector and its inscribed
            // triangles, b^2 * (pi/4 - 4*sin(pi/16)). Multiplying
            // by |dA/d(inset)| <= 4S bounds the resulting volume deficit.
            const double integratedInsetError=testPi/4-4*std::sin(testPi/16);
            const double tolerance=4*side*integratedInsetError*((startRound?start*start:0)+(endRound?end*end:0))+2e-5;
            NEAR(signedVolume(out),expected,tolerance);
        });
    }
    suite.add("cad/extrude_hole_independent_round_flat_fillets",[](Test& t) {
        constexpr double side=4,r=0.6,depth=3,start=0.15,end=0.35;
        cad::ExtrudeParams p; p.depth=depth; p.bevelSize=0;
        p.startBevelSize=start; p.endBevelSize=end;
        p.startBevelRound=true; p.endBevelRound=false;
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.extrude=p},{cadSquareProfile(side,r)},out));
        assertClosed(t,out); cadAssertAttributes(t,out); CHECK(meshFacts(out).euler==0);
        cadAssertCapSize(t,out,0,side/2-start); cadAssertCapSize(t,out,depth,side/2-end);
        const double expected=(side*side-testPi*r*r)*depth-cadFilletDeficit(side,r,start,true)-cadFilletDeficit(side,r,end,false);
        const double arcBound=(4*side+2*testPi*r)*start*start*(testPi/4-4*std::sin(testPi/16));
        NEAR(signedVolume(out),expected,arcBound+0.001*testPi*(r+end)*(r+end)*depth);
    });
    suite.add("cad/extrude_disabled_start_cap_ignores_start_fillet",[](Test& t) {
        cad::ExtrudeParams p; p.depth=3; p.capStart=false; p.startBevelSize=0.8;
        p.endBevelSize=0.2; p.endBevelRound=false;
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.extrude=p},{cadSquareProfile(4)},out));
        cadAssertAttributes(t,out);
        const auto facts=meshFacts(out);
        NEAR(facts.boundaryEdges,4,0); NEAR(facts.nonManifoldEdges,0,0);
        NEAR(facts.degenerateFaces,0,0); NEAR(facts.misorientedEdges,0,0);
        cadAssertCapSize(t,out,0,2); cadAssertCapSize(t,out,3,1.8);
    });
    for (u8 axis=0;axis<3;++axis) for (double angle:{90.0,180.0,360.0}) {
        const std::string axisName=std::string(1,"XYZ"[axis]);
        suite.add("cad/lathe_"+axisName+"_"+std::to_string(static_cast<int>(angle))+"_pole_weld_and_caps",
                  [axis,angle](Test& t) {
            constexpr double r=1.25,h=3;
            auto profilePoint=[axis](double radius,double height)->Vec3d {
                if (axis==0) return {height,radius,0};
                if (axis==1) return {radius,height,0};
                return {radius,0,height};
            };
            auto profile=lineCage({profilePoint(0,0),profilePoint(r,0),profilePoint(r,h),profilePoint(0,h)},true);
            profile.approxAngle=2;
            const auto pivot=axis==0?Mat4d::rotationZ(-testPi/2):axis==1?Mat4d::identity():Mat4d::rotationX(testPi/2);
            CanonicalMesh out;
            REQUIRE(test::generatorMesh({.type=SplineShapeType::Lathe,.lathe={.angleDeg=angle},.latheAxis=pivot},
                                        {profile},out));
            assertClosed(t,out); cadAssertAttributes(t,out);
            const auto facts=meshFacts(out); NEAR(facts.euler,2,0);
            const bool full=angle==360;
            const auto segments=std::lround(angle/profile.approxAngle);
            NEAR(facts.vertices,2+2*(segments+(full?0:1)),0);
            NEAR(out.indices.size()/3,4*segments+(full?0:4),0);
            // A cubic quadrant is accurate to 2.73e-4 in radius. At 2
            // degrees the additional chord area error is below 2.1e-4.
            const double smoothVolume=angle*testPi/360*r*r*h;
            NEAR(signedVolume(out),smoothVolume,smoothVolume*0.001);
            std::set<std::tuple<float,float,float>> poles;
            for (const auto v:out.positions) {
                const double radius=axis==0?std::hypot(v.y,v.z):axis==1?std::hypot(v.x,v.z):std::hypot(v.x,v.y);
                if (radius<1e-7) poles.emplace(v.x,v.y,v.z);
            }
            NEAR(poles.size(),2,0);
        });
    }
    suite.add("cad/lathe_quarter_open_profile_has_two_open_cuts",[](Test& t) {
        auto profile=lineCage({{1,0,0},{1,2,0}});
        profile.approxAngle=2;
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.type=SplineShapeType::Lathe,.lathe={.angleDeg=90}}, {profile},out));
        NEAR(surfaceArea(out),testPi,0.001*testPi);
        cadAssertAttributes(t,out);
        const auto facts=meshFacts(out);
        NEAR(facts.boundaryEdges,2+2*45,0); NEAR(facts.nonManifoldEdges,0,0);
        NEAR(facts.misorientedEdges,0,0); NEAR(facts.degenerateFaces,0,0);
    });
    suite.add("cad/sweep_circle_straight_cylinder",[](Test& t) {
        constexpr double r=0.4,h=3,cx=0.3,cy=-0.4;
        auto profile=cadCircle(r);
        for (auto& v:profile.vertices) v.pos=v.pos+Vec3d{cx,cy,0};
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.type=SplineShapeType::Sweep},
                                   {profile,lineCage({{cx,cy,0},{cx,cy,h}})},out));
        assertClosed(t,out); cadAssertAttributes(t,out); CHECK(meshFacts(out).euler==2);
        NEAR(signedVolume(out),testPi*r*r*h,0.001*testPi*r*r*h);
        NEAR(surfaceArea(out),2*testPi*r*(h+r),0.002*2*testPi*r*(h+r));
        cadAssertRingRadius(t,out,0,r,cx,cy); cadAssertRingRadius(t,out,h,r,cx,cy);
    });
    suite.add("cad/lathe_taper_analytic_frustum",[](Test& t) {
        constexpr double r=0.4,h=3,s0=0.7,s1=1.6;
        auto profile=lineCage({{0,0,0},{r*s0,0,0},{r*s1,0,h},{0,0,h}},true);
        profile.approxAngle=2;
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.type=SplineShapeType::Lathe,.latheAxis=Mat4d::rotationX(testPi/2)},
                                    {profile},out));
        assertClosed(t,out); cadAssertAttributes(t,out);
        const double expected=testPi*r*r*h*(s0*s0+s0*s1+s1*s1)/3;
        NEAR(signedVolume(out),expected,0.001*expected);
        const double ra=r*s0,rb=r*s1;
        const double area=testPi*(ra+rb)*std::hypot(h,rb-ra)+testPi*(ra*ra+rb*rb);
        NEAR(surfaceArea(out),area,0.002*area);
        for (const auto& v:out.positions) {
            const double radius=std::hypot(v.x,v.y);
            if (radius>1e-6) NEAR(radius,std::abs(v.z)<1e-6?ra:rb,2.8e-4*rb+2e-6);
        }
    });
    suite.add("cad/sweep_circle_dense_straight_path",[](Test& t) {
        constexpr double r=0.4,h=3;
        std::vector<Vec3d> knots;
        for (int i=0;i<=128;++i) knots.push_back({0,0,h*i/128});
        CanonicalMesh out;
        REQUIRE(test::generatorMesh({.type=SplineShapeType::Sweep},{cadCircle(r),lineCage(knots)},out));
        assertClosed(t,out); cadAssertAttributes(t,out);
        NEAR(signedVolume(out),testPi*r*r*h,0.001*testPi*r*r*h);
        double radialError=0;
        for (const auto v:out.positions)
            radialError=std::max(radialError,std::abs(std::hypot(v.x,v.y)-r));
        NEAR(radialError,0,2.8e-4*r+2e-6);
        cadAssertRingRadius(t,out,0,r); cadAssertRingRadius(t,out,h,r);
    });
    suite.add("cad/sweep_circle_oblique_tangent_and_parallel",[](Test& t) {
        constexpr double r=0.4,h=3,dx=1;
        const auto path=lineCage({{0,0,0},{dx,0,h}});
        for (const bool parallel:{false,true}) {
            CanonicalMesh out;
            REQUIRE(test::generatorMesh({.type=SplineShapeType::Sweep,.sweep={.parallelMovement=parallel}},
                                        {cadCircle(r),path},out));
            assertClosed(t,out); cadAssertAttributes(t,out);
            const double expected=testPi*r*r*(parallel?h:std::hypot(h,dx));
            NEAR(signedVolume(out),expected,0.001*expected);
        }
    });
    suite.add("cad/sweep_circle_quarter_arc_volume",[](Test& t) {
        constexpr double major=3,minor=0.25;
        const double k=4*(std::sqrt(2.0)-1)/3;
        auto path=lineCage({{major,0,0},{0,0,major}});
        path.segments[0].ha={0,0,k*major}; path.segments[0].hb={k*major,0,0};
        path.approxAngle=2;
        CanonicalMesh out;
        auto section=cadCircle(minor);
        for (auto& v:section.vertices) v.pos.x+=major; // Center of section on the first path endpoint.
        REQUIRE(test::generatorMesh({.type=SplineShapeType::Sweep},{section,path},out));
        assertClosed(t,out); cadAssertAttributes(t,out); CHECK(meshFacts(out).euler==2);
        const double expected=testPi*minor*minor*(testPi*major/2);
        NEAR(signedVolume(out),expected,0.003*expected);
        // Points lie on the quarter-torus tube to cubic-circle and endpoint
        // chord-tangent accuracy, independent of the surface evaluator.
        double maxTubeError=0;
        for (const auto v:out.positions) {
            const double tubeRadius=std::hypot(std::hypot(v.x,v.z)-major,v.y);
            maxTubeError=std::max(maxTubeError,std::abs(tubeRadius-minor));
        }
        NEAR(maxTubeError,0,0.002*major);
    });
    for (bool reversed:{false,true}) {
        suite.add(std::string("cad/sweep_closed_circle_")+(reversed?"reversed":"direct"),[reversed](Test& t) {
            constexpr double major=3,minor=0.25;
            const auto section=cadCircle(minor);
            const auto path=cadCircle(major,1);
            CanonicalMesh out;
            REQUIRE(test::generatorMesh({.type=SplineShapeType::Sweep},
                                        {reversed?path:section,reversed?section:path},out));
            assertClosed(t,out); cadAssertAttributes(t,out); CHECK(meshFacts(out).euler==0);
            const double expected=2*testPi*testPi*major*minor*minor;
            NEAR(signedVolume(out),expected,0.003*expected);
            NEAR(surfaceArea(out),4*testPi*testPi*major*minor,0.005*4*testPi*testPi*major*minor);
            double radialError=0;
            for (const auto v:out.positions) {
                const double radius=std::hypot(std::hypot(v.x,v.z)-major,v.y);
                radialError=std::max(radialError,std::abs(radius-minor));
            }
            NEAR(radialError,0,0.002*major);
        });
    }
}
// END CAD TESTS

// BEGIN RETOPO UNITE TESTS

namespace rt_oracle {

CanonicalMesh octasphere(unsigned levels = 2, bool irregular = false) {
    // An independently authored octahedron, recursively projected to a unit
    // sphere; no Frame primitive/generator/subdivision is used for this fixture.
    CanonicalMesh m;
    m.positions = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    m.indices = {0,2,4,2,1,4,1,3,4,3,0,4,
                 2,0,5,1,2,5,3,1,5,0,3,5};
    for (unsigned level=0; level<levels; ++level) {
        std::map<std::pair<u32,u32>,u32> mids;
        auto midpoint = [&](u32 a,u32 b) {
            const auto key=std::minmax(a,b);
            const auto it=mids.find(key);
            if(it!=mids.end()) return it->second;
            const Vec3d s=d3(m.positions[a])+d3(m.positions[b]);
            const Vec3d p=s*(1.0/dLength(s));
            const u32 id=static_cast<u32>(m.positions.size());
            m.positions.push_back(p.toFloat());
            mids.emplace(key,id);
            return id;
        };
        std::vector<u32> next;
        for(size_t f=0;f<m.indices.size();f+=3) {
            const u32 a=m.indices[f], b=m.indices[f+1], c=m.indices[f+2];
            const u32 ab=midpoint(a,b), bc=midpoint(b,c), ca=midpoint(c,a);
            const u32 triangles[]={a,ab,ca,ab,b,bc,ca,bc,c,ab,bc,ca};
            next.insert(next.end(),std::begin(triangles),std::end(triangles));
        }
        m.indices=std::move(next);
    }
    if(irregular) {
        for(auto& p:m.positions) {
            const double r=1.0+0.07*std::sin(3.0*p.x+5.0*p.y+7.0*p.z)+0.015*p.x*p.y;
            p={static_cast<float>(1.31*r*p.x),static_cast<float>(0.87*r*p.y),
               static_cast<float>(0.73*r*p.z)};
        }
    }
    m.creaseAngleDeg=180.0f;
    m.recomputeBounds();
    return m;
}

CanonicalMesh regularTetrahedron() {
    CanonicalMesh m;
    m.positions={{1,1,1},{1,-1,-1},{-1,1,-1},{-1,-1,1}};
    m.indices={0,1,2,0,3,1,0,2,3,1,3,2};
    for(size_t f=0;f<m.indices.size();f+=3) {
        const Vec3d a=d3(m.positions[m.indices[f]]);
        const Vec3d b=d3(m.positions[m.indices[f+1]]);
        const Vec3d c=d3(m.positions[m.indices[f+2]]);
        if(dDot(dCross(b-a,c-a),a+b+c)<0) std::swap(m.indices[f+1],m.indices[f+2]);
    }
    m.creaseAngleDeg=180.0f;
    m.recomputeBounds();
    return m;
}

double segmentDistanceSq(Vec3d p,Vec3d a,Vec3d b) {
    const Vec3d ab=b-a;
    const double ab2=dDot(ab,ab);
    const double t=ab2>0?std::clamp(dDot(p-a,ab)/ab2,0.0,1.0):0.0;
    const Vec3d q=p-(a+ab*t);
    return dDot(q,q);
}

double triangleDistanceSq(Vec3d p,Vec3d a,Vec3d b,Vec3d c) {
    // Orthogonal plane projection plus independent barycentric inclusion;
    // outside the projected triangle, the closest point lies on an edge.
    const Vec3d ab=b-a, ac=c-a, n=dCross(ab,ac);
    const double n2=dDot(n,n);
    if(n2>1e-28) {
        const Vec3d q=p-n*(dDot(p-a,n)/n2), aq=q-a;
        const double aa=dDot(ab,ab), cc=dDot(ac,ac), acb=dDot(ab,ac);
        const double den=aa*cc-acb*acb;
        if(den>1e-28) {
            const double u=(dDot(aq,ab)*cc-dDot(aq,ac)*acb)/den;
            const double v=(dDot(aq,ac)*aa-dDot(aq,ab)*acb)/den;
            if(u>=0 && v>=0 && u+v<=1) {
                const double planeDot=dDot(p-a,n);
                return planeDot*planeDot/n2;
            }
        }
    }
    return std::min({segmentDistanceSq(p,a,b),segmentDistanceSq(p,b,c),
                     segmentDistanceSq(p,c,a)});
}

double distanceToMesh(Vec3d p,const CanonicalMesh& mesh) {
    double best=std::numeric_limits<double>::infinity();
    for(size_t f=0;f+2<mesh.indices.size();f+=3)
        best=std::min(best,triangleDistanceSq(p,d3(mesh.positions[mesh.indices[f]]),
             d3(mesh.positions[mesh.indices[f+1]]),d3(mesh.positions[mesh.indices[f+2]])));
    return std::sqrt(best);
}

double sampledDirectedDistance(const CanonicalMesh& from,const CanonicalMesh& to,unsigned steps=4,
                               Vec3d* worstPoint=nullptr) {
    // Includes every source vertex, edge samples and triangle interiors.
    // This finite sample maximum is NOT advertised as a continuous Hausdorff proof.
    double maximum=0;
    for(size_t f=0;f+2<from.indices.size();f+=3) {
        const Vec3d a=d3(from.positions[from.indices[f]]);
        const Vec3d b=d3(from.positions[from.indices[f+1]]);
        const Vec3d c=d3(from.positions[from.indices[f+2]]);
        for(unsigned i=0;i<=steps;++i) for(unsigned j=0;j+i<=steps;++j) {
            const double u=double(i)/steps, v=double(j)/steps;
            const Vec3d point=a*(1-u-v)+b*u+c*v;
            const double distance=distanceToMesh(point,to);
            if(distance>maximum) {
                maximum=distance;
                if(worstPoint) *worstPoint=point;
            }
        }
    }
    return maximum;
}

double vertexSetDistance(const CanonicalMesh& from,const CanonicalMesh& to,double divisor=1.0) {
    double maximum=0;
    for(const auto& p:from.positions) {
        double best=std::numeric_limits<double>::infinity();
        for(const auto& q:to.positions) best=std::min(best,dLength(d3(p)-d3(q)*(1.0/divisor)));
        maximum=std::max(maximum,best);
    }
    return maximum;
}

bool containsPosition(const CanonicalMesh& m,Vec3d p,double tol=1e-7) {
    for(const auto& q:m.positions) if(dLength(p-d3(q))<=tol) return true;
    return false;
}

void checkGeneratedNormals(Test& t,const CanonicalMesh& m) {
    CHECK(m.normals.size()==m.positions.size());
    bool finiteUnit=m.normals.size()==m.positions.size();
    for(const auto& n:m.normals)
        finiteUnit=finiteUnit && std::isfinite(n.x) && std::isfinite(n.y) &&
                   std::isfinite(n.z) && std::abs(dLength(d3(n))-1.0)<3e-5;
    CHECK(finiteUnit);
    bool sameHemisphere=finiteUnit;
    if(finiteUnit) for(size_t f=0;f<m.indices.size();f+=3) {
        const Vec3d a=d3(m.positions[m.indices[f]]);
        const Vec3d b=d3(m.positions[m.indices[f+1]]);
        const Vec3d c=d3(m.positions[m.indices[f+2]]);
        const Vec3d cr=dCross(b-a,c-a);
        const double magnitude=dLength(cr);
        if(magnitude==0) { sameHemisphere=false; continue; }
        for(unsigned k=0;k<3;++k)
            sameHemisphere=sameHemisphere && dDot(cr,d3(m.normals[m.indices[f+k]]))/magnitude>=-1e-5;
    }
    CHECK(sameHemisphere);
}

void checkCap(Test& t,const CanonicalMesh& m,Vec3d point,Vec3d normal,double area) {
    const Vec3d n=normal*(1.0/dLength(normal));
    double measured=0;
    size_t count=0;
    bool outward=true;
    for(size_t f=0;f<m.indices.size();f+=3) {
        const Vec3d a=d3(m.positions[m.indices[f]]);
        const Vec3d b=d3(m.positions[m.indices[f+1]]);
        const Vec3d c=d3(m.positions[m.indices[f+2]]);
        if(std::max({std::abs(dDot(a-point,n)),std::abs(dDot(b-point,n)),
                     std::abs(dDot(c-point,n))})>2e-6) continue;
        const Vec3d cr=dCross(b-a,c-a);
        measured+=0.5*dLength(cr);
        outward=outward && dDot(cr,n)<0;
        ++count;
    }
    CHECK(count>0);
    CHECK(outward);
    NEAR(measured,area,2e-5);
}

double windingAt(const CanonicalMesh& m,Vec3d p) {
    // Independent solid-angle integral. A closed outward shell contributes +1;
    // an inward cavity shell contributes -1.
    double sum=0;
    for(size_t f=0;f<m.indices.size();f+=3) {
        const Vec3d a=d3(m.positions[m.indices[f]])-p;
        const Vec3d b=d3(m.positions[m.indices[f+1]])-p;
        const Vec3d c=d3(m.positions[m.indices[f+2]])-p;
        const double la=dLength(a),lb=dLength(b),lc=dLength(c);
        sum+=2.0*std::atan2(dDot(a,dCross(b,c)),
                la*lb*lc+dDot(a,b)*lc+dDot(b,c)*la+dDot(c,a)*lb);
    }
    return sum/(4.0*std::acos(-1.0));
}

void checkCenteredCavityOrientation(Test& t,const CanonicalMesh& m) {
    // Fixture-specific: outer cube half-width 1; cavity half-width 0.5.
    // Inner faces point INTO the cavity, hence a negative radial dot product.
    bool innerInward=true,outerOutward=true;
    size_t innerFaces=0,outerFaces=0;
    for(size_t f=0;f<m.indices.size();f+=3) {
        const Vec3d a=d3(m.positions[m.indices[f]]);
        const Vec3d b=d3(m.positions[m.indices[f+1]]);
        const Vec3d c=d3(m.positions[m.indices[f+2]]);
        const Vec3d center=(a+b+c)*(1.0/3.0);
        const double radialDot=dDot(dCross(b-a,c-a),center);
        if(std::max({std::abs(center.x),std::abs(center.y),std::abs(center.z)})<0.65) {
            ++innerFaces; innerInward=innerInward && radialDot<0;
        } else {
            ++outerFaces; outerOutward=outerOutward && radialDot>0;
        }
    }
    CHECK(innerFaces>0); CHECK(outerFaces>0);
    CHECK(innerInward); CHECK(outerOutward);
}

void checkThinWallCenter(Test& t,const CanonicalMesh& m,double thickness,double tol) {
    double lo=std::numeric_limits<double>::infinity();
    double hi=-std::numeric_limits<double>::infinity();
    size_t nearCenter=0;
    for(const auto& p:m.positions) if(std::abs(p.x)<0.6 && std::abs(p.y)<0.6) {
        lo=std::min(lo,double(p.z)); hi=std::max(hi,double(p.z)); ++nearCenter;
    }
    CHECK(nearCenter>=2);
    NEAR(hi-lo,thickness,tol);
}

} // namespace rt_oracle

void addRetopoUniteTests(Suite& suite) {
    suite.add("oracles/point_triangle_distance_analytic_probes",[](Test& t) {
        const Vec3d a{0,0,0},b{2,0,0},c{0,2,0};
        NEAR(rt_oracle::triangleDistanceSq({0.5,0.5,3},a,b,c),9.0,1e-14);
        NEAR(rt_oracle::triangleDistanceSq({2,2,0},a,b,c),2.0,1e-14);
        NEAR(rt_oracle::triangleDistanceSq({-1,-1,0},a,b,c),2.0,1e-14);
        NEAR(rt_oracle::triangleDistanceSq({2,2,3},a,b,c),11.0,1e-14);
        NEAR(rt_oracle::triangleDistanceSq({1,1,0},a,b,b),1.0,1e-14);
        const auto box=boxMesh({-1,-1,-1},{1,1,1});
        NEAR(rt_oracle::distanceToMesh({0,0,0},box),1.0,1e-14);
        NEAR(rt_oracle::distanceToMesh({2,2,2},box),std::sqrt(3.0),1e-14);
        NEAR(rt_oracle::distanceToMesh({1,0.5,-0.5},box),0.0,1e-14);
    });
    suite.add("retopology/qem_scale_invariance_1x_10x",[](Test& t) {
        const auto input=rt_oracle::octasphere(2,true);
        assertClosed(t,input);
        CanonicalMesh ten=input, oneOut, tenOut;
        for(auto& p:ten.positions) p=p*10.0f;
        ten.recomputeBounds();
        cad::RetopoParams params;
        params.targetRatio=0.5f;
        params.preserveHardEdges=false;
        REQUIRE(cad::retopologizeQem(input,params,oneOut));
        REQUIRE(cad::retopologizeQem(ten,params,tenOut));
        assertClosed(t,oneOut); assertClosed(t,tenOut);
        CHECK(oneOut.indices.size()<input.indices.size());
        CHECK(oneOut.indices.size()==tenOut.indices.size());
        const double normalizedVertexError=rt_oracle::vertexSetDistance(oneOut,tenOut,10);
        t.note("1x/10x normalized vertex-set error="+std::to_string(normalizedVertexError));
        NEAR(normalizedVertexError,0.0,2e-5);
        NEAR(signedVolume(tenOut)/1000.0,signedVolume(oneOut),3e-5);
        NEAR(surfaceArea(tenOut)/100.0,surfaceArea(oneOut),5e-5);
        rt_oracle::checkGeneratedNormals(t,oneOut);
    });

    for(double scale:{1.0,10.0}) suite.add("retopology/qem_max_deviation_"+std::to_string(int(scale))+"x",
        [scale](Test& t) {
        auto input=rt_oracle::octasphere(2,true);
        for(auto& p:input.positions) p=p*static_cast<float>(scale);
        input.recomputeBounds();
        cad::RetopoParams params;
        params.targetRatio=0.25f; params.maxDeviation=0.035*scale;
        params.preserveHardEdges=false;
        CanonicalMesh out;
        REQUIRE(cad::retopologizeQem(input,params,out));
        assertClosed(t,out);
        CHECK(out.indices.size()<input.indices.size());
        Vec3d forwardPoint{},reversePoint{};
        const double forward=rt_oracle::sampledDirectedDistance(out,input,6,&forwardPoint);
        const double reverse=rt_oracle::sampledDirectedDistance(input,out,6,&reversePoint);
        t.note("forward="+std::to_string(forward)+", reverse="+std::to_string(reverse)+
               ", bound="+std::to_string(params.maxDeviation));
        t.note("forward witness=("+std::to_string(forwardPoint.x)+","+std::to_string(forwardPoint.y)+","+
               std::to_string(forwardPoint.z)+"), reverse witness=("+std::to_string(reversePoint.x)+","+
               std::to_string(reversePoint.y)+","+std::to_string(reversePoint.z)+")");
        CHECK(forward<=params.maxDeviation+2e-6*scale);
        CHECK(reverse<=params.maxDeviation+2e-6*scale);
    });

    suite.add("retopology/qem_max_deviation_after_smoothing",[](Test& t) {
        const auto input=rt_oracle::octasphere(2,true);
        cad::RetopoParams params;
        params.targetRatio=0.4f; params.maxDeviation=0.002;
        params.preserveHardEdges=false; params.smoothIterations=3;
        CanonicalMesh out;
        REQUIRE(cad::retopologizeQem(input,params,out));
        assertClosed(t,out);
        const double forward=rt_oracle::sampledDirectedDistance(out,input,5);
        const double reverse=rt_oracle::sampledDirectedDistance(input,out,5);
        t.note("post-smooth forward="+std::to_string(forward)+", reverse="+std::to_string(reverse)+
               ", hard maxDeviation="+std::to_string(params.maxDeviation));
        CHECK(forward<=params.maxDeviation+2e-6);
        CHECK(reverse<=params.maxDeviation+2e-6);
    });

    suite.add("retopology/isotropic_box_exact_surface",[](Test& t) {
        const auto input=boxMesh({-1,-1,-1},{1,1,1});
        CanonicalMesh out;
        REQUIRE(cad::isotropicRemesh(input,0.55f,3,true,out));
        assertClosed(t,out);
        CHECK(out.indices.size()>input.indices.size());
        NEAR(signedVolume(out),8.0,2e-5);
        NEAR(surfaceArea(out),24.0,3e-5);
        double maxSurfaceError=0;
        for(const auto& p:out.positions) {
            const double x=std::abs(p.x), y=std::abs(p.y), z=std::abs(p.z);
            maxSurfaceError=std::max(maxSurfaceError,std::max({x-1.0,y-1.0,z-1.0,
                                      std::abs(std::max({x,y,z})-1.0)}));
        }
        NEAR(maxSurfaceError,0.0,2e-6);
        rt_oracle::checkGeneratedNormals(t,out);
    });

    suite.add("retopology/isotropic_curved_reference_reprojection",[](Test& t) {
        const auto input=rt_oracle::octasphere(1,true);
        CanonicalMesh out;
        REQUIRE(cad::isotropicRemesh(input,0.30f,3,false,out));
        assertClosed(t,out);
        CHECK(out.indices.size()>input.indices.size());
        double maxVertexDistance=0;
        for(const auto& p:out.positions)
            maxVertexDistance=std::max(maxVertexDistance,rt_oracle::distanceToMesh(d3(p),input));
        NEAR(maxVertexDistance,0.0,3e-6);
        CHECK(signedVolume(out)>0);
        rt_oracle::checkGeneratedNormals(t,out);
    });

    for(bool smooth:{false,true}) suite.add(smooth?"retopology/loop_single_triangle_1_to_4":
        "retopology/flat_single_triangle_1_to_4",[smooth](Test& t) {
        CanonicalMesh input;
        input.positions={{0,0,0},{2,0,0},{0,2,0}};
        input.indices={0,1,2}; input.recomputeBounds();
        CanonicalMesh out;
        REQUIRE(cad::subdivideMesh(input,1,smooth,out));
        CHECK(out.indices.size()==12);
        const auto facts=meshFacts(out);
        CHECK(facts.valid);
        CHECK(facts.vertices==6);
        CHECK(facts.boundaryEdges==6);
        CHECK(facts.nonManifoldEdges==0);
        CHECK(facts.misorientedEdges==0);
        CHECK(facts.degenerateFaces==0);
        CHECK(facts.euler==1);
        for(const Vec3d p:{Vec3d{1,0,0},Vec3d{1,1,0},Vec3d{0,1,0}})
            CHECK(rt_oracle::containsPosition(out,p));
        if(smooth) {
            // Loop boundary even-vertex weights: 3/4 self + 1/8 each neighbour.
            for(const Vec3d p:{Vec3d{0.25,0.25,0},Vec3d{1.5,0.25,0},Vec3d{0.25,1.5,0}})
                CHECK(rt_oracle::containsPosition(out,p));
            NEAR(surfaceArea(out),1.25,1e-7);
        } else {
            for(const auto& p:input.positions) CHECK(rt_oracle::containsPosition(out,d3(p)));
            NEAR(surfaceArea(out),2.0,1e-7);
        }
        rt_oracle::checkGeneratedNormals(t,out);
    });

    suite.add("retopology/loop_closed_tetrahedron",[](Test& t) {
        const auto input=rt_oracle::regularTetrahedron();
        assertClosed(t,input);
        CanonicalMesh out;
        REQUIRE(cad::subdivideMesh(input,1,true,out));
        assertClosed(t,out);
        CHECK(out.indices.size()==input.indices.size()*4);
        CHECK(meshFacts(out).vertices==10);
        // Valence-three Loop beta=3/16, with neighbour sum=-p, gives p/4.
        for(const auto& p:input.positions)
            CHECK(rt_oracle::containsPosition(out,d3(p)*0.25));
        // Every odd point is (3/8)(a+b)+(1/8)(c+d)=(a+b)/4.
        for(size_t a=0;a<4;++a) for(size_t b=a+1;b<4;++b)
            CHECK(rt_oracle::containsPosition(out,(d3(input.positions[a])+d3(input.positions[b]))*0.25));
        CHECK(signedVolume(out)>0);
    });

    suite.add("retopology/taubin_fixed_boundary_and_exact_fan_response",[](Test& t) {
        CanonicalMesh m;
        m.positions={{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0},{0,0,0.4f}};
        m.indices={0,1,4,1,2,4,2,3,4,3,0,4};
        m.recomputeBounds();
        const auto before=m;
        REQUIRE(cad::smoothMeshTaubin(m,1,0.45f,-0.47f,true));
        for(size_t i=0;i<4;++i) CHECK(rt_oracle::containsPosition(m,d3(before.positions[i]),0));
        const double z=double(before.positions[4].z)*(1.0-double(0.45f))*(1.0-double(-0.47f));
        CHECK(rt_oracle::containsPosition(m,{0,0,z},2e-7));
        const auto facts=meshFacts(m);
        CHECK(facts.faces==4);
        CHECK(facts.boundaryEdges==4);
        CHECK(facts.nonManifoldEdges==0);
        CHECK(facts.misorientedEdges==0);
        CHECK(facts.degenerateFaces==0);
    });

    suite.add("retopology/taubin_closed_exact_spectral_response",[](Test& t) {
        auto m=rt_oracle::regularTetrahedron();
        const auto before=m;
        REQUIRE(cad::smoothMeshTaubin(m,1,0.45f,-0.47f,true));
        assertClosed(t,m);
        const double q=(1.0-4.0*double(0.45f)/3.0)*(1.0-4.0*double(-0.47f)/3.0);
        for(const auto& p:before.positions)
            CHECK(rt_oracle::containsPosition(m,d3(p)*q,3e-7));
        NEAR(signedVolume(m),signedVolume(before)*q*q*q,3e-6);
        NEAR(surfaceArea(m),surfaceArea(before)*q*q,3e-6);
        t.note("one default Taubin pair leaves volume fraction "+
               std::to_string(signedVolume(m)/signedVolume(before))+
               " (header's volume-preserving wording is approximate)");
    });

    for(unsigned axis=0;axis<3;++axis) suite.add("retopology/plane_slice_half_axis_"+std::to_string(axis),
        [axis](Test& t) {
        const auto input=boxMesh({-1,-1,-1},{1,1,1});
        const Vec3f n=axis==0?Vec3f{1,0,0}:axis==1?Vec3f{0,1,0}:Vec3f{0,0,1};
        CanonicalMesh out;
        REQUIRE(cad::sliceMeshWithPlane(input,{0,0,0},n,true,true,out) == cad::PlaneSliceResult::Sliced);
        assertClosed(t,out);
        NEAR(signedVolume(out),4.0,2e-6);
        NEAR(surfaceArea(out),16.0,2e-6);
        bool inHalf=true;
        for(const auto& p:out.positions) inHalf=inHalf && dDot(d3(p),d3(n))>=-2e-6;
        CHECK(inHalf);
        rt_oracle::checkCap(t,out,{0,0,0},d3(n),4.0);
    });

    suite.add("retopology/plane_slice_oblique_central_half",[](Test& t) {
        const auto input=boxMesh({-1,-1,-1},{1,1,1});
        CanonicalMesh out;
        REQUIRE(cad::sliceMeshWithPlane(input,{0,0,0},{1,1,1},true,true,out) == cad::PlaneSliceResult::Sliced);
        assertClosed(t,out);
        // Diagnostic only: this clone never replaces the exact-incidence oracle.
        // Fixed representatives, no transitive chain-welding; tolerance is
        // 1e-6 times this fixture's longest dimension (2).
        auto rounded=out;
        std::vector<Vec3f> representatives;
        double snapDistance=0;
        for(auto& p:rounded.positions) {
            const Vec3d before=d3(p);
            bool matched=false;
            for(const auto& representative:representatives)
                if(dLength(before-d3(representative))<=2e-6) {
                    p=representative; matched=true; break;
                }
            if(!matched) representatives.push_back(p);
            snapDistance=std::max(snapDistance,dLength(d3(p)-before));
        }
        const auto roundedFacts=meshFacts(rounded);
        std::ostringstream displacement;
        displacement<<std::scientific<<std::setprecision(9)<<snapDistance;
        t.note("diagnostic 1e-6 relative proximity merge: boundaryEdges="+
               std::to_string(roundedFacts.boundaryEdges)+", components="+
               std::to_string(roundedFacts.components)+", max displacement="+
               displacement.str());
        NEAR(signedVolume(out),4.0,3e-5);
        // Central section is a regular hexagon with side sqrt(2), area 3 sqrt(3).
        NEAR(surfaceArea(out),12.0+3.0*std::sqrt(3.0),5e-5);
        rt_oracle::checkCap(t,out,{0,0,0},{1,1,1},3.0*std::sqrt(3.0));
    });

    suite.add("retopology/plane_slice_off_origin_volume",[](Test& t) {
        const auto input=boxMesh({-1,-1,-1},{1,1,1});
        CanonicalMesh out;
        REQUIRE(cad::sliceMeshWithPlane(input,{0,0.25f,0},{0,1,0},true,true,out) == cad::PlaneSliceResult::Sliced);
        assertClosed(t,out);
        NEAR(signedVolume(out),3.0,3e-6);
        NEAR(surfaceArea(out),14.0,3e-6);
        rt_oracle::checkCap(t,out,{0,0.25,0},{0,1,0},4.0);
    });

    suite.add("retopology/plane_slice_keeps_both_halves",[](Test& t) {
        const auto input=boxMesh({-1,-1,-1},{1,1,1});
        CanonicalMesh out;
        REQUIRE(cad::sliceMeshWithPlane(input,{0,0.25f,0},{0,1,0},false,false,out) == cad::PlaneSliceResult::Sliced);
        assertClosed(t,out);
        NEAR(signedVolume(out),8.0,3e-6);
        NEAR(surfaceArea(out),24.0,3e-6);
        CHECK(out.indices.size()>input.indices.size());
    });

    for(bool fast:{true,false}) {
        const std::string mode=fast?"fast":"qef";
        for(unsigned scenario=0;scenario<4;++scenario) {
            const std::array<std::string,4> names={"disjoint","overlap","cavity","subcell_thin_wall"};
            suite.add("unite/exact_"+names[scenario]+"_"+mode,[fast,scenario](Test& t) {
                auto a=boxMesh({0,0,0},{1,1,1}), b=boxMesh({2,0,0},{3,1,1});
                double volume=2,area=12;
                size_t components=2;
                if(scenario==1) {
                    b=boxMesh({0.5f,0,0},{1.5f,1,1});
                    volume=1.5;area=8;components=1;
                } else if(scenario==2) {
                    a=boxMesh({-1,-1,-1},{1,1,1});
                    b=boxMesh({-0.5f,-0.5f,-0.5f},{0.5f,0.5f,0.5f});
                    volume=7;area=30;components=2;
                } else if(scenario==3) {
                    a=boxMesh({-1,-1,0},{1,1,0.01f});
                    volume=4.0*double(0.01f); area=8.0+8.0*double(0.01f);
                    components=1;
                }
                std::vector<cad::UniteOperand> ops={{&a,Mat4d::identity()}};
                if(scenario!=3) ops.push_back({&b,Mat4d::identity()});
                cad::UniteParams p;p.resolution=24;p.smoothingMm=0;p.fast=fast;p.optimize=0;
                CanonicalMesh out;
                REQUIRE(cad::computeMeshUnite(ops,p,out));
                assertClosed(t,out,components);
                NEAR(signedVolume(out),volume,3e-6);
                NEAR(surfaceArea(out),area,4e-6);
                CHECK(meshFacts(out).euler==static_cast<long long>(2*components));
                rt_oracle::checkGeneratedNormals(t,out);
                if(scenario==2) {
                    rt_oracle::checkCenteredCavityOrientation(t,out);
                    NEAR(rt_oracle::windingAt(out,{0,0,0}),0.0,2e-6);
                    NEAR(rt_oracle::windingAt(out,{0.75,0,0}),1.0,2e-6);
                    NEAR(rt_oracle::windingAt(out,{2,0,0}),0.0,2e-6);
                }
            });
        }

        for(unsigned scenario=0;scenario<4;++scenario) {
            const std::array<std::string,4> names={"disjoint","overlap","cavity","resolved_thin_wall"};
            suite.add("unite/smoothed_"+names[scenario]+"_"+mode,[fast,scenario](Test& t) {
                auto a=boxMesh({0,0,0},{1,1,1}), b=boxMesh({2,0,0},{3,1,1});
                double expected=2, tolerance=0.10;
                size_t components=2;
                if(scenario==1) {
                    b=boxMesh({0.5f,0,0},{1.5f,1,1});
                    expected=1.5;tolerance=0.075;components=1;
                } else if(scenario==2) {
                    a=boxMesh({-1,-1,-1},{1,1,1});
                    b=boxMesh({-0.5f,-0.5f,-0.5f},{0.5f,0.5f,0.5f});
                    expected=7;tolerance=0.21;components=2;
                } else if(scenario==3) {
                    a=boxMesh({-1,-1,0},{1,1,0.2f});
                    expected=4.0*double(0.2f);tolerance=0.08;components=1;
                }
                std::vector<cad::UniteOperand> ops={{&a,Mat4d::identity()}};
                if(scenario!=3) ops.push_back({&b,Mat4d::identity()});
                cad::UniteParams p;p.resolution=48;p.smoothingMm=50.0;p.fast=fast;p.optimize=0;
                CanonicalMesh out;
                REQUIRE(cad::computeMeshUnite(ops,p,out));
                assertClosed(t,out,components);
                // Smoothed surfaces intentionally differ from sharp analytic solids.
                // Explicit engineering budgets: 5% simple solids, 3% cavity shell,
                // 10% resolved wall; these are not exact sharp-volume claims.
                t.note("smoothed volume="+std::to_string(signedVolume(out))+
                       ", sharp analytic volume="+std::to_string(expected)+
                       ", absolute budget="+std::to_string(tolerance));
                NEAR(signedVolume(out),expected,tolerance);
                rt_oracle::checkGeneratedNormals(t,out);
                if(scenario==2) {
                    rt_oracle::checkCenteredCavityOrientation(t,out);
                    NEAR(rt_oracle::windingAt(out,{0,0,0}),0.0,2e-4);
                    NEAR(rt_oracle::windingAt(out,{0.75,0,0}),1.0,2e-4);
                }
                if(scenario==3)
                    rt_oracle::checkThinWallCenter(t,out,double(0.2f),0.002);
            });
        }

        suite.add("unite/smoothed_subcell_opposing_wall_"+mode,[fast](Test& t) {
            // A 0.01-thick plate is thinner than one 2/24 lattice cell.
            // Smoothing support 0.002 is below half the wall thickness: the
            // opposing-wall contract should not delete or collapse this plate.
            const auto input=boxMesh({-1,-1,0},{1,1,0.01f});
            const cad::UniteOperand op{&input,Mat4d::identity()};
            cad::UniteParams p;p.resolution=24;p.smoothingMm=2.0;p.fast=fast;p.optimize=0;
            CanonicalMesh out;
            const bool ok=cad::computeMeshUnite(std::span<const cad::UniteOperand>(&op,1),p,out);
            CHECK(ok);
            CHECK(!out.indices.empty());
            if(!ok || out.indices.empty()) return; // Structural prerequisites already failed above.
            assertClosed(t,out);
            NEAR(signedVolume(out),4.0*double(0.01f),0.004);
            rt_oracle::checkThinWallCenter(t,out,double(0.01f),0.002);
        });
    }
}

// END RETOPO UNITE TESTS
} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf;
    Suite suite; addMeshUvTests(suite); addSplineTests(suite); addCadTests(suite); addRetopoUniteTests(suite);
    std::string filter;
    for (int i=1;i<argc;++i) {
        const std::string arg=argv[i];
        if (arg=="--list") { for (const auto& item:suite.cases) std::cout << item.first << '\n'; return 0; }
        if (arg.rfind("--filter=",0)==0) { filter=arg.substr(9); continue; }
        if (arg=="--help") { std::cout << "test_geometry_tools [--list] [--filter=substring]\n"; return 0; }
        std::cerr << "Unknown argument: " << arg << '\n'; return 2;
    }
    return suite.run(filter);
}
