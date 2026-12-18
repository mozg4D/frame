// Standalone CPU conformance matrix. Deliberately not registered in CMake.
// Build the pristine portable archives first; compile this translation unit as
// documented in work/pro-w2c-parametric-physics.md. Every failure stays active.
#include "geometry/primitives.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/canonical_mesh.hpp"
#include "scene/scene_store.hpp"
#include "scene/morph_physics.hpp"
#include "editor/command_bus.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace w2c {
using namespace frame;
constexpr double pi = std::numbers::pi_v<double>;

std::string num(double x) { std::ostringstream o; o << std::setprecision(17) << x; return o.str(); }
std::string vec(Vec3d v) { return "(" + num(v.x) + "," + num(v.y) + "," + num(v.z) + ")"; }
Vec3d dvec(Vec3f v) { return {v.x, v.y, v.z}; }
bool finite(Vec3d v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(Vec3f v) { return finite(dvec(v)); }
bool finite(Vec2f v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool exact(double a, double b) { return std::bit_cast<uint64_t>(a) == std::bit_cast<uint64_t>(b); }
bool exact(float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); }
bool exact(Vec3d a, Vec3d b) { return exact(a.x,b.x) && exact(a.y,b.y) && exact(a.z,b.z); }
bool exact(Vec3f a, Vec3f b) { return exact(a.x,b.x) && exact(a.y,b.y) && exact(a.z,b.z); }
bool exact(Vec2f a, Vec2f b) { return exact(a.x,b.x) && exact(a.y,b.y); }
template<class T, class F> bool sameVector(const std::vector<T>& a, const std::vector<T>& b, F f) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), f);
}
std::string cell(std::string s) {
    for (char& c : s) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return s;
}

struct SectionStats { size_t cases=0, passed=0, failed=0, failedCases=0; };
struct Suite {
    std::map<std::string,SectionStats> stats;
    std::string section, caseId, source, filter;
    bool active=false, caseFailed=false;
    bool begin(std::string sec, std::string id, std::string src) {
        section=std::move(sec); caseId=std::move(id); source=std::move(src);
        active=filter.empty() || caseId.find(filter)!=std::string::npos;
        caseFailed=false;
        if (active) ++stats[section].cases;
        return active;
    }
    bool check(bool ok, const std::string& label, const std::string& actual="", const std::string& expected="", const std::string& src="") {
        if (!active) return ok;
        auto& st=stats[section];
        if (ok) { ++st.passed; return true; }
        ++st.failed;
        if (!caseFailed) { ++st.failedCases; caseFailed=true; }
        std::cout << "FAIL\t" << cell(section) << '\t' << cell(caseId) << '\t' << cell(label)
                  << '\t' << cell(actual) << '\t' << cell(expected) << '\t' << cell(src.empty()?source:src) << '\n';
        return false;
    }
    bool near(const std::string& label, double actual, double expected, double absTol, double relTol=0.0, const std::string& src="") {
        const double tol=absTol+relTol*std::abs(expected);
        return check(std::isfinite(actual) && std::isfinite(expected) && std::abs(actual-expected)<=tol,
                     label,num(actual),num(expected)+" +/- "+num(tol),src);
    }
    bool nearVec(const std::string& label, Vec3d actual, Vec3d expected, double tol, const std::string& src="") {
        return check(finite(actual) && length(actual-expected)<=tol,label,vec(actual),vec(expected)+" distance <= "+num(tol),src);
    }
    void note(const std::string& message) const { std::cout << "NOTE\t" << cell(message) << '\n'; }
    int finish() const {
        size_t cases=0, passed=0, failed=0, failedCases=0;
        std::cout << "SUMMARY\tsection\tcases\tassertions_passed\tassertions_failed\tfailed_cases\n";
        for (const auto& [name,st] : stats) {
            std::cout << "SUMMARY\t" << name << '\t' << st.cases << '\t' << st.passed << '\t' << st.failed << '\t' << st.failedCases << '\n';
            cases+=st.cases; passed+=st.passed; failed+=st.failed; failedCases+=st.failedCases;
        }
        std::cout << "TOTAL\t" << cases << '\t' << passed << '\t' << failed << '\t' << failedCases << '\n';
        return failed ? 1 : 0;
    }
};

// Small strict fixture JSON reader: no dependency on the implementation under
// test, no copied DIN dimensions/length lists, and no permissive missing keys.
struct Json {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind=Kind::Null;
    double number=0; bool boolean=false; std::string str;
    std::vector<Json> arr; std::map<std::string,Json> obj;
    const Json& at(const std::string& key) const {
        auto it=obj.find(key); if(kind!=Kind::Object || it==obj.end()) throw std::runtime_error("JSON missing key: "+key);
        return it->second;
    }
    const Json* find(const std::string& key) const { auto it=obj.find(key); return it==obj.end()?nullptr:&it->second; }
    double numeric() const { if(kind!=Kind::Number) throw std::runtime_error("JSON expected number"); return number; }
    const std::string& text() const { if(kind!=Kind::String) throw std::runtime_error("JSON expected string"); return str; }
};
class JsonReader {
    std::string input; size_t p=0;
    [[noreturn]] void error() const { throw std::runtime_error("Invalid JSON at byte "+std::to_string(p)); }
    void ws() { while(p<input.size() && (input[p]==' '||input[p]=='\t'||input[p]=='\r'||input[p]=='\n')) ++p; }
    bool take(char c) { ws(); if(p<input.size()&&input[p]==c) {++p;return true;} return false; }
    unsigned hex4() { unsigned v=0; for(int i=0;i<4;++i) { if(p>=input.size()) error(); char c=input[p++]; unsigned n=(c>='0'&&c<='9')?unsigned(c-'0'):(c>='a'&&c<='f')?unsigned(c-'a'+10):(c>='A'&&c<='F')?unsigned(c-'A'+10):16u; if(n>15) error(); v=v*16+n; } return v; }
    static void utf8(std::string& o,unsigned cp) {
        if(cp<0x80) o+=char(cp);
        else if(cp<0x800) { o+=char(0xc0|(cp>>6)); o+=char(0x80|(cp&63)); }
        else if(cp<0x10000) { o+=char(0xe0|(cp>>12)); o+=char(0x80|((cp>>6)&63)); o+=char(0x80|(cp&63)); }
        else { o+=char(0xf0|(cp>>18)); o+=char(0x80|((cp>>12)&63)); o+=char(0x80|((cp>>6)&63)); o+=char(0x80|(cp&63)); }
    }
    std::string string() {
        if(!take('"')) error();
        std::string o;
        while(p<input.size()) {
            unsigned char c=input[p++]; if(c=='"') return o; if(c<32) error();
            if(c!='\\') {o+=char(c);continue;} if(p==input.size()) error();
            switch(input[p++]) {
            case '"':o+='"';break; case '\\':o+='\\';break; case '/':o+='/';break;
            case 'b':o+='\b';break;case 'f':o+='\f';break;case 'n':o+='\n';break;case 'r':o+='\r';break;case 't':o+='\t';break;
            case 'u': { unsigned cp=hex4(); if(cp>=0xd800&&cp<=0xdbff) { if(p+2>input.size()||input[p++]!='\\'||input[p++]!='u') error(); unsigned lo=hex4(); if(lo<0xdc00||lo>0xdfff) error(); cp=0x10000+((cp-0xd800)<<10)+(lo-0xdc00); } else if(cp>=0xdc00&&cp<=0xdfff) error(); utf8(o,cp);break; }
            default:error();
            }
        }
        error();
    }
    Json value(unsigned depth) {
        if(depth>100) error();
        ws(); if(p==input.size()) error(); Json v;
        if(input[p]=='{') { ++p;v.kind=Json::Kind::Object; if(take('}')) return v; do { auto key=string();if(!take(':'))error(); auto child=value(depth+1);if(!v.obj.emplace(std::move(key),std::move(child)).second)error(); }while(take(','));if(!take('}'))error();return v; }
        if(input[p]=='[') { ++p;v.kind=Json::Kind::Array;if(take(']'))return v;do{v.arr.push_back(value(depth+1));}while(take(','));if(!take(']'))error();return v; }
        if(input[p]=='"') {v.kind=Json::Kind::String;v.str=string();return v;}
        for(auto literal : {std::string_view("true"),std::string_view("false"),std::string_view("null")}) if(input.compare(p,literal.size(),literal)==0) {p+=literal.size();v.kind=literal=="null"?Json::Kind::Null:Json::Kind::Bool;v.boolean=literal=="true";return v;}
        size_t start=p; if(input[p]=='-') ++p; if(p==input.size())error();
        if(input[p]=='0')++p;else{if(input[p]<'1'||input[p]>'9')error();while(p<input.size()&&input[p]>='0'&&input[p]<='9')++p;}
        if(p<input.size()&&input[p]=='.'){++p;size_t b=p;while(p<input.size()&&input[p]>='0'&&input[p]<='9')++p;if(p==b)error();}
        if(p<input.size()&&(input[p]=='e'||input[p]=='E')){++p;if(p<input.size()&&(input[p]=='+'||input[p]=='-'))++p;size_t b=p;while(p<input.size()&&input[p]>='0'&&input[p]<='9')++p;if(p==b)error();}
        auto r=std::from_chars(input.data()+start,input.data()+p,v.number);if(r.ec!=std::errc{}||r.ptr!=input.data()+p||!std::isfinite(v.number))error();v.kind=Json::Kind::Number;return v;
    }
public:
    explicit JsonReader(std::string text):input(std::move(text)){}
    Json parse(){auto v=value(0);ws();if(p!=input.size())error();return v;}
};
Json readJson(const std::filesystem::path& path) {
    std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("Cannot read "+path.string());
    return JsonReader(std::string(std::istreambuf_iterator<char>(f),{})).parse();
}

bool sameMesh(const CanonicalMesh& a,const CanonicalMesh& b) {
    return a.name==b.name && sameVector(a.positions,b.positions,[](auto x,auto y){return exact(x,y);})
        && sameVector(a.normals,b.normals,[](auto x,auto y){return exact(x,y);})
        && sameVector(a.uvs,b.uvs,[](auto x,auto y){return exact(x,y);})
        && a.indices==b.indices && a.vertexEdgeFlags==b.vertexEdgeFlags
        && sameVector(a.vertexSoftWeights,b.vertexSoftWeights,[](auto x,auto y){return exact(x,y);})
        && a.triEdgeFlags==b.triEdgeFlags && a.triCurvatureMask==b.triCurvatureMask && a.triCellIds==b.triCellIds
        && a.triMaterialIds==b.triMaterialIds && a.materialPalette==b.materialPalette
        && a.hasAuthoredUv==b.hasAuthoredUv && a.hasCustomUvProjection==b.hasCustomUvProjection
        && exact(a.creaseAngleDeg,b.creaseAngleDeg)
        && exact(a.bounds.min,b.bounds.min) && exact(a.bounds.max,b.bounds.max)
        && exact(a.sphere.x,b.sphere.x) && exact(a.sphere.y,b.sphere.y)
        && exact(a.sphere.z,b.sphere.z) && exact(a.sphere.r,b.sphere.r)
        && std::equal(std::begin(a.uvProjectionMatrix.m),std::end(a.uvProjectionMatrix.m),std::begin(b.uvProjectionMatrix.m),[](auto x,auto y){return exact(x,y);});
}
bool sameCage(const SplineCageData& a,const SplineCageData& b) {
    if(a.version!=b.version||a.nextId!=b.nextId||!exact(a.approxAngle,b.approxAngle))return false;
    if(!sameVector(a.vertices,b.vertices,[](const auto& x,const auto& y){return x.id==y.id&&exact(x.pos,y.pos);}))return false;
    if(!sameVector(a.segments,b.segments,[](const auto& x,const auto& y){return x.id==y.id&&x.a==y.a&&x.b==y.b&&exact(x.ha,y.ha)&&exact(x.hb,y.hb)&&x.sequence==y.sequence&&x.hasSoft==y.hasSoft&&x.soft==y.soft&&x.hasBoundary==y.hasBoundary&&x.boundary==y.boundary&&x.approxAngle==y.approxAngle;}))return false;
    if(!sameVector(a.sequences,b.sequences,[](const auto& x,const auto& y){return x.id==y.id&&x.closed==y.closed&&x.first==y.first&&x.segments==y.segments;}))return false;
    if(!sameVector(a.freeHandles,b.freeHandles,[](const auto& x,const auto& y){return x.vertex==y.vertex&&exact(x.in,y.in)&&exact(x.out,y.out);}))return false;
    if(a.sourceCells.size()!=b.sourceCells.size())return false;
    for(size_t i=0;i<a.sourceCells.size();++i){const auto& x=a.sourceCells[i].loops;const auto& y=b.sourceCells[i].loops;if(x.size()!=y.size())return false;for(size_t j=0;j<x.size();++j)if(!sameVector(x[j],y[j],[](auto e,auto f){return e.edge==f.edge&&e.reversed==f.reversed;}))return false;}
    return true;
}

struct EdgeCount { size_t uses=0; int balance=0; };
using Edge=std::pair<u32,u32>;
struct MeshMetrics {
    Vec3d lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
    double scale=0,signedVolume=0,minArea=INFINITY,maxNormalError=0,weldTolerance=0;
    size_t invalidPositions=0,invalidNormals=0,invalidUvs=0,invalidIndices=0,degenerateTriangles=0;
    size_t boundaryEdges=0,nonManifoldEdges=0,misorientedEdges=0,collapsedTriangles=0;
    std::vector<u32> logical; std::vector<Vec3d> logicalPositions;
    std::map<Edge,EdgeCount> edges;
    long long euler=0;
};
struct GridKey { long long x,y,z; bool operator==(const GridKey&)const=default; };
struct GridHash { size_t operator()(const GridKey& k)const { return std::hash<long long>{}(k.x)^(std::hash<long long>{}(k.y)*0x9e3779b9u)^(std::hash<long long>{}(k.z)*0x85ebca6bu); } };
MeshMetrics measureMesh(const CanonicalMesh& mesh,bool topology=true) {
    MeshMetrics m;
    for(auto p:mesh.positions){if(!finite(p)){++m.invalidPositions;continue;}m.lo.x=std::min(m.lo.x,double(p.x));m.lo.y=std::min(m.lo.y,double(p.y));m.lo.z=std::min(m.lo.z,double(p.z));m.hi.x=std::max(m.hi.x,double(p.x));m.hi.y=std::max(m.hi.y,double(p.y));m.hi.z=std::max(m.hi.z,double(p.z));}
    if(!mesh.positions.empty()&&finite(m.lo)&&finite(m.hi))m.scale=std::max({m.hi.x-m.lo.x,m.hi.y-m.lo.y,m.hi.z-m.lo.z});
    for(auto n:mesh.normals){if(!finite(n)){++m.invalidNormals;continue;}m.maxNormalError=std::max(m.maxNormalError,std::abs(length(dvec(n))-1.0));}
    for(auto uv:mesh.uvs)if(!finite(uv))++m.invalidUvs;
    for(auto i:mesh.indices)if(i>=mesh.positions.size())++m.invalidIndices;
    // Scale-relative welding identifies float shading aliases and pole roundoff.
    // It never subdivides edges or repairs gaps, T-junctions or triangle winding.
    m.weldTolerance=std::max(m.scale*1e-6,1e-30);
    if(topology&&m.invalidPositions==0){
        std::unordered_map<GridKey,std::vector<u32>,GridHash> grid;
        for(auto fp:mesh.positions){Vec3d p=dvec(fp);GridKey k{llround((p.x-m.lo.x)/m.weldTolerance),llround((p.y-m.lo.y)/m.weldTolerance),llround((p.z-m.lo.z)/m.weldTolerance)};u32 found=kInvalidU32;
            for(int x=-1;x<=1&&found==kInvalidU32;++x)for(int y=-1;y<=1&&found==kInvalidU32;++y)for(int z=-1;z<=1&&found==kInvalidU32;++z){auto it=grid.find({k.x+x,k.y+y,k.z+z});if(it!=grid.end())for(u32 j:it->second)if(length(p-m.logicalPositions[j])<=m.weldTolerance){found=j;break;}}
            if(found==kInvalidU32){found=static_cast<u32>(m.logicalPositions.size());m.logicalPositions.push_back(p);grid[k].push_back(found);}m.logical.push_back(found);
        }
    }
    std::set<u32> used; size_t faces=0; long double volume=0;
    for(size_t t=0;t+2<mesh.indices.size();t+=3){u32 a=mesh.indices[t],b=mesh.indices[t+1],c=mesh.indices[t+2];if(a>=mesh.positions.size()||b>=mesh.positions.size()||c>=mesh.positions.size())continue;
        Vec3d p=dvec(mesh.positions[a]),q=dvec(mesh.positions[b]),r=dvec(mesh.positions[c]);double area=0.5*length(cross(q-p,r-p));m.minArea=std::min(m.minArea,area);if(!std::isfinite(area)||area<=m.scale*m.scale*1e-14)++m.degenerateTriangles;
        // Accumulate in double/long double, not in Float32 world units.
        volume+=static_cast<long double>(dot(p,cross(q,r)))/6.0L;
        if(topology&&m.logical.size()==mesh.positions.size()){a=m.logical[a];b=m.logical[b];c=m.logical[c];if(a==b||b==c||a==c)++m.collapsedTriangles;++faces;used.insert(a);used.insert(b);used.insert(c);for(auto [i,j]:{Edge{a,b},Edge{b,c},Edge{c,a}}){auto& e=m.edges[std::minmax(i,j)];++e.uses;e.balance+=i<j?1:-1;}}
    }
    m.signedVolume=static_cast<double>(volume);m.euler=static_cast<long long>(used.size())-static_cast<long long>(m.edges.size())+static_cast<long long>(faces);
    for(auto [edge,e]:m.edges){(void)edge;if(e.uses==1)++m.boundaryEdges;else if(e.uses!=2)++m.nonManifoldEdges;if(e.uses==2&&e.balance!=0)++m.misorientedEdges;}
    return m;
}
MeshMetrics validateMesh(Suite& s,const CanonicalMesh& mesh,bool closed,bool requireNonempty=true) {
    const auto m=measureMesh(mesh,closed);
    if(requireNonempty)s.check(!mesh.positions.empty()&&!mesh.indices.empty(),"nonempty geometry",std::to_string(mesh.positions.size())+" vertices, "+std::to_string(mesh.indices.size()/3)+" triangles",">0 vertices and triangles");
    s.check(mesh.indices.size()%3==0,"triangle index arity",std::to_string(mesh.indices.size()),"multiple of 3");
    s.check(m.invalidPositions==0,"finite positions",std::to_string(m.invalidPositions),"0 invalid");
    s.check(mesh.normals.size()==mesh.positions.size(),"normal count",std::to_string(mesh.normals.size()),std::to_string(mesh.positions.size()));
    s.check(m.invalidNormals==0,"finite normals",std::to_string(m.invalidNormals),"0 invalid");
    s.near("unit normals (worst error)",m.maxNormalError,0,2e-5);
    s.check(mesh.uvs.empty()||mesh.uvs.size()==mesh.positions.size(),"UV count",std::to_string(mesh.uvs.size()),"0 or vertex count");
    s.check(m.invalidUvs==0,"finite UVs",std::to_string(m.invalidUvs),"0 invalid");
    s.check(m.invalidIndices==0,"valid indices",std::to_string(m.invalidIndices),"0 invalid");
    s.check(m.degenerateTriangles==0,"nondegenerate triangle areas",std::to_string(m.degenerateTriangles)+" degenerate, minArea="+num(m.minArea),"0; area > span^2*1e-14");
    if(closed){
        s.check(m.collapsedTriangles==0,"no collapsed logical triangles",std::to_string(m.collapsedTriangles),"0");
        s.check(m.boundaryEdges==0,"watertight edge incidence",std::to_string(m.boundaryEdges)+" boundary edges; weld="+num(m.weldTolerance),"0 boundary edges");
        s.check(m.nonManifoldEdges==0,"manifold edge incidence",std::to_string(m.nonManifoldEdges),"0 edges with incidence >2");
        s.check(m.misorientedEdges==0,"consistent edge orientation",std::to_string(m.misorientedEdges),"0 paired edges with equal direction");
        s.check(std::isfinite(m.signedVolume)&&m.signedVolume>0,"positive signed volume",num(m.signedVolume),">0");
    }
    return m;
}

// BEGIN SOLIDS SECTION
double soSinc(double a) { return std::sin(a)/a; }
double soSphereVolume(double r) { return 4.0*pi*r*r*r/3.0; }
double soAzimuthFactor(unsigned n) { return soSinc(2*pi/n); }
double soLatitudeFactor(unsigned n) { double c=std::cos(pi/(2*n));return c*c; }
void soVolumes(Suite& s,const MeshMetrics& m,double analytic,double faceted) {
    // Independent regular-polygon/frustum formulas give the discretization
    // deficit; a 1e-5 relative allowance covers Float32 geometry, not defects.
    s.near("analytic signed volume within tessellation deficit",m.signedVolume,analytic,
           std::abs(analytic-faceted)+std::abs(analytic)*1e-5);
    s.near("exact faceted signed volume",m.signedVolume,faceted,std::abs(faceted)*1e-5);
}
void soTopology(Suite& s,const MeshMetrics& m,long long euler) {
    s.check(m.euler==euler,"logical Euler characteristic",std::to_string(m.euler),std::to_string(euler));
}
void soRadialRange(Suite& s,const CanonicalMesh& mesh,double expectedMin,double expectedMax,bool includeAxis=false) {
    double rmin=INFINITY,rmax=0;
    for(auto p:mesh.positions){double r=std::hypot(double(p.x),double(p.z));if(includeAxis||r>expectedMax*1e-6)rmin=std::min(rmin,r);rmax=std::max(rmax,r);}
    if(expectedMin>=0)s.near("radial minimum",rmin,expectedMin,expectedMax*2e-6);
    s.near("radial maximum",rmax,expectedMax,expectedMax*2e-6);
}
bool soSameMatrix(const Mat4d& a,const Mat4d& b) {
    return std::equal(std::begin(a.m),std::end(a.m),std::begin(b.m),[](double x,double y){return exact(x,y);});
}
double soKnotLengthUnitRadius() {
    // Analytic derivative of the documented (3,5) sinusoidal centreline,
    // integrated independently using Simpson quadrature (16384 panels).
    auto speed=[](double t){double c=std::cos(5*t),q=std::sin(5*t);double a=.65+.35*c,da=-1.75*q;return std::sqrt(da*da+9*a*a+4.41*c*c);};
    constexpr unsigned n=16384;double h=2*pi/n,sum=speed(0)+speed(2*pi);
    for(unsigned i=1;i<n;++i)sum+=(i%2?4:2)*speed(i*h);
    return sum*h/3;
}

void testSolids(Suite& s) {
    const std::array<double,3> scalesMm{0.01,100.0,10000.0};
    const std::array<SplineShapeType,5> shapes{SplineShapeType::Cube,SplineShapeType::Cylinder,SplineShapeType::Tube,SplineShapeType::Sphere,SplineShapeType::Capsule};
    struct Tier {const char* name;double angle;unsigned segments;};
    const std::array<Tier,3> tiers{{{"minimum",60,16},{"default",15,24},{"high",3,72}}};
    for(auto shape:shapes)for(double mm:scalesMm)for(auto tier:tiers){
        const double a=mm*.001,r=.5*a,h=1.5*a;
        const std::string id="ParamSolid "+std::string(splineShapeTypeName(shape))+" scaleMm="+num(mm)+" angle="+num(tier.angle)+" segments="+std::to_string(tier.segments)+" size=(s,1.5s,2s) diameter=s inner=.5s height=1.5s";
        if(!s.begin("solids",id,"native/src/geometry/frame_parametric.cpp::generateParamSolid / MeshBuilder"))continue;
        parametric::ParamSolidDesc d;d.shape=shape;d.sizeX=a;d.sizeY=h;d.sizeZ=2*a;d.diameter=a;d.outerDiameter=a;d.innerDiameter=.5*a;d.height=h;d.totalHeight=h+a;d.approxAngleDeg=tier.angle;
        CanonicalMesh m,repeated;
        s.check(parametric::generateParamSolid(d,m),"generateParamSolid returned true","false","true");
        s.check(parametric::generateParamSolid(d,repeated)&&sameMesh(m,repeated),"repeat build byte-identical scalar fields","different geometry","identical geometry");
        auto q=validateMesh(s,m,true);soTopology(s,q,shape==SplineShapeType::Tube?0:2);
        const double az=soAzimuthFactor(tier.segments),tol=a*3e-6;
        if(shape==SplineShapeType::Cube){
            s.nearVec("authored minimum corner",q.lo,{0,0,0},tol);s.nearVec("authored size",q.hi,{a,h,2*a},tol);
            soVolumes(s,q,a*h*2*a,a*h*2*a);
        }else if(shape==SplineShapeType::Cylinder||shape==SplineShapeType::Tube){
            s.near("bottom mounting Y",q.lo.y,0,tol);s.near("top Y",q.hi.y,h,tol);
            soRadialRange(s,m,shape==SplineShapeType::Tube?.25*a:r,r);
            double ideal=pi*(r*r-(shape==SplineShapeType::Tube?.0625*a*a:0))*h;
            soVolumes(s,q,ideal,ideal*az);
        }else if(shape==SplineShapeType::Sphere){
            s.near("south pole Y",q.lo.y,-r,tol);s.near("north pole Y",q.hi.y,r,tol);
            double maxRadiusError=0;for(auto p:m.positions)maxRadiusError=std::max(maxRadiusError,std::abs(length(dvec(p))-r));
            s.near("authored sphere centre/radius error",maxRadiusError,0,tol);
            soVolumes(s,q,soSphereVolume(r),soSphereVolume(r)*az*soLatitudeFactor(tier.segments/2));
        }else{
            s.near("centred capsule minimum Y",q.lo.y,-h/2-r,tol);s.near("centred capsule maximum Y",q.hi.y,h/2+r,tol);
            double maxRadiusError=0;for(auto p:m.positions){Vec3d v=dvec(p);v.y-=std::clamp(v.y,-h/2,h/2);maxRadiusError=std::max(maxRadiusError,std::abs(length(v)-r));}
            s.near("capsule distance from centre segment",maxRadiusError,0,tol);
            unsigned hemi=std::max(5u,tier.segments/4);
            soVolumes(s,q,pi*r*r*h+soSphereVolume(r),az*(pi*r*r*h+soSphereVolume(r)*soLatitudeFactor(2*hemi)));
        }
    }

    // The low-level primitives API deliberately builds centred meshes; authored
    // min-corner/bottom-centre origins belong to generateParamSolid above.
    for(double mm:scalesMm){const double a=mm*.001;
        for(bool bevel:{false,true}){
            std::string id=std::string("primitives::")+(bevel?"makeBeveledBox":"makeCube")+" scaleMm="+num(mm)+" size=(s,1.3s,.7s) bevel=.08s";
            if(!s.begin("solids",id,"native/src/geometry/primitives.cpp::"+std::string(bevel?"makeBeveledBox":"makeCube")))continue;
            auto build=[&]{return bevel?primitives::makeBeveledBox(float(a),float(1.3*a),float(.7*a),float(.08*a)):primitives::makeCube(float(a),float(1.3*a),float(.7*a));};
            auto m=build();auto q=validateMesh(s,m,true);soTopology(s,q,2);s.check(sameMesh(m,build()),"repeat build determinism","different","identical");
            s.nearVec("centred lower bounds",q.lo,{-a/2,-.65*a,-.35*a},a*2e-6);s.nearVec("centred upper bounds",q.hi,{a/2,.65*a,.35*a},a*2e-6);
            double b=bevel?.08*a:0;double ideal=a*(1.3*a)*(.7*a)-2*b*b*(3*a)+16*b*b*b/3;
            soVolumes(s,q,ideal,ideal);
        }
        for(unsigned tier=0;tier<3;++tier){
            const char* tierName=tiers[tier].name;
            for(const std::string kind:{"Cylinder","Tube","Sphere","Cone","Capsule","Torus","HeroTorusKnot"}){
                unsigned u=24,v=14;double ideal=0,faceted=0;
                if(kind=="Cylinder"||kind=="Cone")u=std::array<unsigned,3>{kind=="Cone"?6u:3u,24,96}[tier];
                if(kind=="Tube")u=std::array<unsigned,3>{6,28,96}[tier];
                if(kind=="Sphere"){u=std::array<unsigned,3>{3,24,96}[tier];v=std::array<unsigned,3>{2,14,48}[tier];}
                if(kind=="Capsule"){u=std::array<unsigned,3>{8,24,96}[tier];v=std::array<unsigned,3>{3,8,24}[tier];}
                if(kind=="Torus"){u=std::array<unsigned,3>{3,28,96}[tier];v=std::array<unsigned,3>{3,14,48}[tier];}
                if(kind=="HeroTorusKnot"){u=std::array<unsigned,3>{18,256,512}[tier];v=std::array<unsigned,3>{3,32,64}[tier];}
                const std::string dimensions=kind=="Torus"?" majorRadius=s minorRadius=.25s":kind=="HeroTorusKnot"?" radius=s tubeRadius=.22s":kind=="Tube"?" outerRadius=.5s innerRadius=.25s height=1.5s":" radius=.5s height=1.5s";
                std::string id="primitives::make"+kind+" scaleMm="+num(mm)+" tier="+tierName+" u="+std::to_string(u)+" v="+std::to_string(v)+dimensions;
                if(!s.begin("solids",id,"native/src/geometry/primitives.cpp::make"+kind))continue;
                auto build=[&]() {
                    if(kind=="Cylinder")return primitives::makeCylinder(float(.5*a),float(1.5*a),u);
                    if(kind=="Tube")return primitives::makeTube(float(.5*a),float(.25*a),float(1.5*a),u);
                    if(kind=="Sphere")return primitives::makeSphere(float(.5*a),u,v);
                    if(kind=="Cone")return primitives::makeCone(float(.5*a),float(1.5*a),u);
                    if(kind=="Capsule")return primitives::makeCapsule(float(.5*a),float(1.5*a),u,v);
                    if(kind=="Torus")return primitives::makeTorus(float(a),float(.25*a),u,v);
                    return primitives::makeHeroTorusKnot(float(a),u,v);
                };
                auto m=build();auto q=validateMesh(s,m,true);soTopology(s,q,(kind=="Tube"||kind=="Torus"||kind=="HeroTorusKnot")?0:2);
                s.check(sameMesh(m,build()),"repeat build determinism","different","identical");
                const double r=.5*a,az=soAzimuthFactor(u);
                if(kind=="Cylinder"||kind=="Tube"||kind=="Cone"){
                    s.near("centred bottom Y",q.lo.y,-.75*a,a*2e-6);s.near("centred top Y",q.hi.y,.75*a,a*2e-6);
                    soRadialRange(s,m,kind=="Tube"?.25*a:r,r);
                    ideal=pi*r*r*1.5*a;if(kind=="Tube")ideal-=pi*.0625*a*a*1.5*a;if(kind=="Cone")ideal/=3;faceted=ideal*az;
                }else if(kind=="Sphere"){
                    ideal=soSphereVolume(r);faceted=ideal*az*soLatitudeFactor(v);
                    s.near("centred bottom Y",q.lo.y,-r,a*2e-6);s.near("centred top Y",q.hi.y,r,a*2e-6);
                }else if(kind=="Capsule"){
                    ideal=pi*r*r*1.5*a+soSphereVolume(r);faceted=az*(pi*r*r*1.5*a+soSphereVolume(r)*soLatitudeFactor(2*v));
                    s.near("centred bottom Y",q.lo.y,-1.25*a,a*2e-6);s.near("centred top Y",q.hi.y,1.25*a,a*2e-6);
                }else if(kind=="Torus"){
                    ideal=2*pi*pi*a*(.25*a)*(.25*a);faceted=ideal*az*soAzimuthFactor(v);
                }else{
                    ideal=pi*(.22*a)*(.22*a)*a*soKnotLengthUnitRadius();
                    // This curved tube uses a forward-difference moving frame.
                    // A conservative curvature/radial discretization bound is
                    // explicit; no exact-facet oracle is claimed for the knot.
                    const double relativeBound=std::min(.95,64*std::pow(2*pi/u,2)+std::pow(2*pi/v,2)/6+2e-4);
                    s.near("analytic swept-tube signed volume",q.signedVolume,ideal,ideal*relativeBound);
                }
                if(kind!="HeroTorusKnot")soVolumes(s,q,ideal,faceted);
            }
            unsigned n=std::array<unsigned,3>{1,4,32}[tier];
            if(!s.begin("solids","primitives::makePlane scaleMm="+num(mm)+" segX="+std::to_string(n)+" segZ="+std::to_string(n),"native/src/geometry/primitives.cpp::makePlane"))continue;
            auto plane=primitives::makePlane(float(a),float(.7*a),n,n);auto q=validateMesh(s,plane,false);auto topology=measureMesh(plane,true);
            s.nearVec("plane centred minimum",q.lo,{-a/2,0,-.35*a},a*2e-6);s.nearVec("plane centred maximum",q.hi,{a/2,0,.35*a},a*2e-6);
            double area=0;for(size_t i=0;i+2<plane.indices.size();i+=3){auto p=dvec(plane.positions[plane.indices[i]]),b=dvec(plane.positions[plane.indices[i+1]]),c=dvec(plane.positions[plane.indices[i+2]]);area+=length(cross(b-p,c-p))*.5;}
            s.near("plane analytic area",area,.7*a*a,.7*a*a*1e-5);s.check(topology.boundaryEdges==4*n,"plane boundary edge count",std::to_string(topology.boundaryEdges),std::to_string(4*n));soTopology(s,topology,1);
            s.check(sameMesh(plane,primitives::makePlane(float(a),float(.7*a),n,n)),"plane determinism","different","identical");
        }
    }

    // Creation, parameter edits and Make Editable must not compensate origins
    // twice or override an explicitly authored pivot.
    for(auto shape:shapes){
        if(!s.begin("solids","scene authored-origin lifecycle shape="+std::string(splineShapeTypeName(shape))+" initial=.1m edited=.17m local=(2,3,4) pivot=(.013,-.007,.019)","native/src/scene/scene_store.cpp::evaluateCadGenerators / setParamSolidDesc / bakeGeneratorToEntities"))continue;
        SceneStore scene;std::vector<CanonicalMesh> meshes;std::vector<u32> rebuilt;
        EntityCreateDesc ed;ed.kind=EntityKind::ParamSolid;ed.name="origin";ed.local=Mat4d::translation({2,3,4});ed.paramSolidDesc.shape=shape;
        const auto id=scene.createEntity(ed);s.check(scene.evaluateCadGenerators(meshes,rebuilt),"initial evaluation","false","true");
        u32 slot=scene.toDense(id);s.check(soSameMatrix(scene.localTransforms()[slot],ed.local),"creation preserves placement","changed","original transform");s.check(soSameMatrix(scene.localPivots()[slot],Mat4d::identity()),"default authored pivot is identity","changed","identity");
        const Mat4d pivot=Mat4d::translation({.013,-.007,.019});scene.setLocalPivot(id,pivot);
        auto d=ed.paramSolidDesc;d.sizeX=d.sizeY=d.sizeZ=d.diameter=d.outerDiameter=d.height=.17;d.innerDiameter=.085;d.totalHeight=.34;scene.setParamSolidDesc(id,d);rebuilt.clear();s.check(scene.evaluateCadGenerators(meshes,rebuilt),"parameter reevaluation","false","true");
        slot=scene.toDense(id);s.check(soSameMatrix(scene.localTransforms()[slot],ed.local),"edit preserves placement","changed","original transform");s.check(soSameMatrix(scene.localPivots()[slot],pivot),"edit preserves explicit pivot","changed","explicit pivot");
        const u32 meshId=scene.meshIndices()[slot];s.check(meshId<meshes.size(),"evaluated mesh exists",std::to_string(meshId),"valid index");
        if(meshId<meshes.size()){
            const auto q=measureMesh(meshes[meshId],false);
            if(shape==SplineShapeType::Cube)s.nearVec("edited cube minimum corner",q.lo,{0,0,0},1e-7);
            if(shape==SplineShapeType::Cylinder||shape==SplineShapeType::Tube)s.near("edited bottom origin",q.lo.y,0,1e-7);
        }
        const auto baked=scene.bakeGeneratorToEntities(id,false);s.check(baked.size()==1,"Make Editable result count",std::to_string(baked.size()),"1");
        if(baked.size()==1){u32 b=scene.toDense(baked[0]);s.check(soSameMatrix(scene.localTransforms()[b],ed.local),"bake preserves placement","changed","original transform");s.check(soSameMatrix(scene.localPivots()[b],pivot),"bake preserves explicit pivot","changed","explicit pivot");s.check(scene.meshIndices()[b]==meshId,"bake retains local geometry without origin shift",std::to_string(scene.meshIndices()[b]),std::to_string(meshId));}
    }
}
// END SOLIDS SECTION

// BEGIN HARDWARE SECTION
struct HwReference {
    std::string family,kind,size;
    std::map<std::string,double> dimensions;
    double get(const std::string& field) const {
        const auto it=dimensions.find(field);
        if(it==dimensions.end())throw std::runtime_error("Hardware reference "+family+" lacks "+field);
        return it->second;
    }
};
std::string hwShort(double v) { std::ostringstream o;o<<std::setprecision(10)<<v;return o.str(); }
constexpr const char* hwSource="native/src/geometry/frame_parametric.cpp::generateParamSolid; MeshBuilder::addRevolvedWall/addHexToCircleCap/addHexSocketTop/finalize";
struct HwSlice {
    Vec3d lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
    double minR=INFINITY,maxR=-INFINITY;
    size_t count=0;
};
template<class Predicate> HwSlice hwSlice(const CanonicalMesh& mesh,Predicate include) {
    HwSlice a;
    for(auto p:mesh.positions)if(finite(p)&&include(p)){
        ++a.count;const double r=std::hypot(double(p.x),double(p.z));a.minR=std::min(a.minR,r);a.maxR=std::max(a.maxR,r);
        a.lo.x=std::min(a.lo.x,double(p.x));a.lo.y=std::min(a.lo.y,double(p.y));a.lo.z=std::min(a.lo.z,double(p.z));
        a.hi.x=std::max(a.hi.x,double(p.x));a.hi.y=std::max(a.hi.y,double(p.y));a.hi.z=std::max(a.hi.z,double(p.z));
    }
    return a;
}
bool hwCountersunk(const std::string& f) {return f=="DIN 7991"||f=="DIN 965 H"||f=="DIN 7982 C-H";}
parametric::ParamSolidDesc hwDescriptor(const HwReference& r,double lengthMm,double scale=0.001) {
    parametric::ParamSolidDesc d;
    d.shape=r.kind=="nut"?SplineShapeType::Nut:r.kind=="washer"?SplineShapeType::Washer:SplineShapeType::Bolt;
    d.hardwareType=r.family;d.hardwareSize=r.size;d.boltLength=lengthMm*scale;d.unitScale=scale;d.approxAngleDeg=15;
    return d;
}
// Every dimensional oracle below comes from the independent JSON row. Slices
// distinguish a hex head from its wider flange and a shaft from its tip bevel.
void hwDimensions(Suite& s,const HwReference& r,const parametric::ParamSolidDesc& d,const CanonicalMesh& mesh) {
    const double sc=d.unitScale,planeTol=sc*1e-4;
    const auto all=hwSlice(mesh,[](auto){return true;});
    auto near=[&](const std::string& key,double actual,double expectedMm){s.near(key+" [scene units]",actual,expectedMm*sc,sc*2e-6,2e-6);};
    auto ring=[&](double yMm){return hwSlice(mesh,[&](auto p){return std::abs(double(p.y)-yMm*sc)<=planeTol;});};
    const auto mounting=ring(0);
    s.check(mounting.count>0,"authored mounting-plane vertices at Y=0",std::to_string(mounting.count),">0");
    if(r.kind=="nut") {
        near("nominal through-bore diameter",2*all.minR,r.get("d"));
        if(r.family=="rivet nut"||r.family=="rivet nut CSK") {
            const bool csk=r.family=="rivet nut CSK";
            near("body bottom Y",all.lo.y,-r.get("L"));
            near("head top Y",all.hi.y,csk?0:r.get("K"));
            near("head outer diameter",2*all.maxR,r.get("head"));
            const auto body=ring(-r.get("L"));
            near("body outer diameter at bottom",2*body.maxR,r.get("body"));
            s.check(r.get("hole")>r.get("body"),"reference installation hole clears body",num(r.get("hole")),"> "+num(r.get("body")));
            const auto neck=ring(csk?-r.get("K"):0);
            s.check(neck.count>0,"head/body mounting or neck ring",std::to_string(neck.count),">0 at Y="+num(csk?-r.get("K")*sc:0));
        } else if(r.family=="T-slot slide") {
            near("mounting minimum Y",all.lo.y,0);near("overall height",all.hi.y,r.get("h"));
            near("T-slot body X width",all.hi.x-all.lo.x,r.get("w"));
            near("T-slot body Z length",all.hi.z-all.lo.z,r.get("l"));
            const auto top=ring(r.get("h"));near("T-slot crown width",top.hi.x-top.lo.x,r.get("crown"));
            const auto shoulder=ring(r.get("h")-r.get("h1"));
            s.check(shoulder.count>0,"T-slot shoulder at h-h1",std::to_string(shoulder.count),">0 vertices at "+num((r.get("h")-r.get("h1"))*sc));
        } else {
            near("mounting minimum Y",all.lo.y,0);near("overall height",all.hi.y,r.get("h"));
            const double hexY=r.family=="self-locking"?0:r.get("h");
            const auto hex=ring(hexY);
            near("hex width across flats",hex.hi.z-hex.lo.z,r.get("s"));
            near("hex width across opposite corners",2*hex.maxR,2*r.get("s")/std::sqrt(3.0));
            if(r.family=="flange") {
                near("flange outer diameter",2*all.maxR,r.get("flange"));
                const auto shoulder=ring(r.get("c"));
                s.check(shoulder.count>0,"flange shoulder at c",std::to_string(shoulder.count),">0 vertices at "+num(r.get("c")*sc));
            } else if(r.family=="self-locking") {
                const auto shoulder=ring(r.get("m"));
                s.check(shoulder.count>0,"locking collar starts at m",std::to_string(shoulder.count),">0 vertices at "+num(r.get("m")*sc));
            }
        }
    } else if(r.kind=="washer") {
        near("mounting minimum Y",all.lo.y,0);
        near("inner diameter",2*all.minR,r.get("id"));near("outer diameter",2*all.maxR,r.get("od"));
        const double height=r.family=="DIN 127A"?r.get("h"):r.family=="DIN 6797J"?r.get("e"):r.get("t");
        near("free overall height",all.hi.y,height);
        if(r.family=="DIN 6797J") {
            const double outer=r.get("od")*sc*.5;
            const auto rim=hwSlice(mesh,[&](auto p){return std::abs(std::hypot(double(p.x),double(p.z))-outer)<planeTol;});
            near("outer ring material thickness",rim.hi.y-rim.lo.y,r.get("t"));
        } else if(r.family=="DIN 127A") {
            // Compare vertical edge lengths, independently of vertex order and
            // of how the helix is triangulated or its normals are split.
            size_t verticalEdges=0;double worst=0;
            for(size_t t=0;t+2<mesh.indices.size();t+=3)for(unsigned e=0;e<3;++e){
                const u32 i=mesh.indices[t+e],j=mesh.indices[t+(e+1)%3];if(i>=mesh.positions.size()||j>=mesh.positions.size())continue;
                const auto p=mesh.positions[i],q=mesh.positions[j];
                if(std::hypot(double(p.x)-q.x,double(p.z)-q.z)<=planeTol&&std::abs(double(p.y)-q.y)>planeTol){++verticalEdges;worst=std::max(worst,std::abs(std::abs(double(p.y)-q.y)-r.get("t")*sc));}
            }
            s.check(verticalEdges>0,"spring washer thickness edges present",std::to_string(verticalEdges),">0");
            s.near("spring washer thickness edge worst error",worst,0,sc*2e-6,0);
        }
    } else {
        const bool csk=hwCountersunk(r.family);const double h=r.get("h");
        s.near("nominal axial length: mounting plane to tip",-all.lo.y,d.boltLength,sc*2e-6,2e-6);
        near("head top Y",all.hi.y,csk?0:h);
        s.near("overall axial envelope",all.hi.y-all.lo.y,d.boltLength+(csk?0:h*sc),sc*2e-6,2e-6);
        const auto shank=hwSlice(mesh,[&](auto p){return double(p.y)<-planeTol&&(!csk||double(p.y)<=-h*sc+planeTol);});
        s.check(shank.count>0,"nominal shank region exists",std::to_string(shank.count),">0");
        near("nominal thread-envelope diameter",2*shank.maxR,r.get("d"));
        if(r.family=="DIN 933"||r.family=="DIN 6921") {
            const auto top=ring(h);near("hex head across flats",top.hi.z-top.lo.z,r.get("drive"));
            near("hex head across corners",2*top.maxR,2*r.get("drive")/std::sqrt(3.0));
            if(r.family=="DIN 6921")near("head flange outer diameter",2*all.maxR,r.get("head"));
        } else {
            near("head outer diameter",2*all.maxR,r.get("head"));
        }
        if(csk) {
            const double shaftR=r.get("d")*sc*.5;
            const auto neck=hwSlice(mesh,[&](auto p){return double(p.y)<-planeTol&&std::abs(std::hypot(double(p.x),double(p.z))-shaftR)<=planeTol;});
            near("countersunk head depth from neck",-neck.hi.y,h);
        }
    }
}
void hwScaleCovariance(Suite& s,const parametric::ParamSolidDesc& metres,const CanonicalMesh& mesh) {
    auto mm=metres;mm.unitScale=1;mm.boltLength=metres.boltLength/metres.unitScale;
    CanonicalMesh other;
    if(!s.check(parametric::generateParamSolid(mm,other),"millimetre-unit build succeeds","false","true"))return;
    s.check(mesh.indices.size()==other.indices.size(),"unit conversion preserves triangle count",std::to_string(other.indices.size()/3),std::to_string(mesh.indices.size()/3));
    bool valid=mesh.indices.size()==other.indices.size();double positionError=0,normalError=0,span=0;
    for(size_t j=0;j<std::min(mesh.indices.size(),other.indices.size());++j){
        const u32 a=mesh.indices[j],b=other.indices[j];
        if(a>=mesh.positions.size()||b>=other.positions.size()||a>=mesh.normals.size()||b>=other.normals.size()){valid=false;continue;}
        const Vec3d x=dvec(mesh.positions[a]),y=dvec(other.positions[b])*metres.unitScale;
        if(!finite(x)||!finite(y)||!finite(mesh.normals[a])||!finite(other.normals[b])){valid=false;continue;}
        positionError=std::max(positionError,length(x-y));span=std::max(span,length(x));
        normalError=std::max(normalError,length(dvec(mesh.normals[a])-dvec(other.normals[b])));
    }
    s.check(valid,"unit conversion has valid paired triangle corners",valid?"valid":"invalid","valid");
    s.near("metres/mm triangle-corner position covariance",positionError,0,std::max(span*3e-6,1e-12));
    s.near("metres/mm triangle-corner normal covariance",normalError,0,2e-4);
}
void testHardware(Suite& s,const std::filesystem::path& root) {
    const Json dimensions=readJson(root/"tests/hardware-reference.json");
    const Json lengths=readJson(root/"tests/hardware-length-reference.json");
    std::vector<HwReference> refs;
    for(const auto& [family,data]:dimensions.at("families").obj) {
        const auto& columns=data.at("columns").arr;
        for(const auto& row:data.at("rows").arr){
            if(row.arr.size()!=columns.size())throw std::runtime_error("Hardware reference row/column size mismatch: "+family);
            HwReference r;r.family=family;r.kind=data.at("kind").text();
            for(size_t j=0;j<columns.size();++j)r.dimensions.emplace(columns[j].text(),row.arr[j].numeric());
            r.size=(family=="DIN 7982 C-H"?"ST":"M")+hwShort(r.get("d"));
            if(family=="T-slot slide")r.size=hwShort(r.get("slot"))+"/M"+hwShort(r.get("d"));
            refs.push_back(std::move(r));
        }
    }
    auto lengthRow=[&](const HwReference& r)->const Json*{
        for(const auto& [key,f]:lengths.at("families").obj){(void)key;if(f.at("label").text()==r.family)return f.at("rows").find(r.size);}return nullptr;
    };
    auto findReference=[&](const std::string& family,const std::string& size)->const HwReference*{
        for(const auto& r:refs)if(r.family==family&&r.size==size)return &r;
        return nullptr;
    };
    size_t lengthCount=0,lengthSizeCount=0;
    for(const auto& [family,f]:lengths.at("families").obj){(void)family;lengthSizeCount+=f.at("rows").obj.size();for(const auto& [size,row]:f.at("rows").obj){(void)size;lengthCount+=row.at("lengths").arr.size();}}
    if(s.begin("hardware","hardware/reference-fixture-coverage","tests/hardware-reference.json; tests/hardware-length-reference.json")){
        s.check(dimensions.at("units").text()=="mm"&&lengths.at("units").text()=="mm","fixture units",dimensions.at("units").text()+","+lengths.at("units").text(),"mm,mm");
        s.check(dimensions.at("families").obj.size()==19,"all hardware reference families",std::to_string(dimensions.at("families").obj.size()),"19");
        s.check(refs.size()==137,"all hardware dimension rows",std::to_string(refs.size()),"137 (50 nut, 32 washer, 55 bolt)");
        s.check(lengthSizeCount==55,"all length family/size combinations",std::to_string(lengthSizeCount),"55");
        s.check(lengthCount==1204,"all independently listed bolt lengths",std::to_string(lengthCount),"1204");
    }
    s.note("Hardware: JSON threads are nominal envelopes, not helical manufacturing geometry. Pitch is validated as reference metadata only: the public ParamSolidDesc/CanonicalMesh API exposes no thread pitch. Axial envelope length is tested; no claim of separate threaded/unthreaded regions or manufactured helical pitch.");
    for(const auto& r:refs){
        double lengthMm=20;
        if(r.kind=="bolt"){
            const Json* row=lengthRow(r);if(!row||row->at("lengths").arr.empty())throw std::runtime_error("Missing independent length row for "+r.family+" "+r.size);
            lengthMm=row->at("lengths").arr.front().numeric();
        }
        const auto d=hwDescriptor(r,lengthMm);
        const std::string id="hardware/reference/"+r.family+"/"+r.size+"/Lmm="+hwShort(lengthMm)+"/angle=15/unitScale=0.001";
        if(!s.begin("hardware",id,hwSource))continue;
        if(r.kind=="bolt")s.check(std::isfinite(r.get("pitch"))&&r.get("pitch")>0&&r.get("pitch")<r.get("d"),"independent reference pitch metadata (no helical geometry)",num(r.get("pitch")),"0 < pitch_mm < nominal_d_mm","tests/hardware-reference.json::families."+r.family);
        CanonicalMesh mesh,again;
        if(!s.check(parametric::generateParamSolid(d,mesh),"reference geometry builds","false","true"))continue;
        validateMesh(s,mesh,true);hwDimensions(s,r,d,mesh);
        s.check(parametric::generateParamSolid(d,again)&&sameMesh(mesh,again),"byte-identical geometry on repeated build","different or failed","identical positions/normals/UVs/indices/flags");
        hwScaleCovariance(s,d,mesh);
    }
    for(const auto& [family,f]:lengths.at("families").obj)for(const auto& [size,row]:f.at("rows").obj){
        const std::string label=f.at("label").text();const HwReference* ref=findReference(label,size);
        if(!ref)throw std::runtime_error("No independent dimensions for "+label+" "+size);
        double previous=0;
        for(const auto& entry:row.at("lengths").arr){
            const double lengthMm=entry.numeric();const bool ordered=std::isfinite(lengthMm)&&lengthMm>previous;previous=lengthMm;
            const std::string id="hardware/length/"+family+"/"+size+"/Lmm="+hwShort(lengthMm)+"/angle=15/unitScale=0.001";
            if(!s.begin("hardware",id,hwSource))continue;
            s.check(ordered,"catalogue lengths finite, positive and strictly increasing",num(lengthMm),"greater than preceding length","tests/hardware-length-reference.json::families."+family+".rows."+size);
            const auto d=hwDescriptor(*ref,lengthMm);CanonicalMesh mesh;
            if(!s.check(parametric::generateParamSolid(d,mesh),"listed length builds","false","true"))continue;
            validateMesh(s,mesh,true);hwDimensions(s,*ref,d,mesh);
        }
    }
    // The independent JSON tables intentionally cover fewer sizes than the C++
    // extension. Exercise every additional supported M1.6..M30 row, but assert
    // only independent nominal-size/origin/topology and unit-covariance facts;
    // do not copy private head-dimension tables into this test as an "oracle".
    const std::array<double,14> diameterSweep={1.6,2,2.5,3,4,5,6,8,10,12,16,20,24,30};
    for(const auto& [family,kind]:std::array<std::pair<std::string,std::string>,3>{{{"regular","nut"},{"DIN 125","washer"},{"DIN 912","bolt"}}})for(double diameter:diameterSweep){
        const std::string size="M"+hwShort(diameter);if(findReference(family,size))continue;
        HwReference r;r.family=family;r.kind=kind;r.size=size;r.dimensions.emplace("d",diameter);
        const double lengthMm=std::max(20.0,4*diameter);const auto d=hwDescriptor(r,lengthMm);
        const std::string id="hardware/extension/"+family+"/"+size+"/Lmm="+hwShort(lengthMm)+"/angle=15/unitScale=0.001";
        if(!s.begin("hardware",id,hwSource))continue;
        CanonicalMesh mesh,again;if(!s.check(parametric::generateParamSolid(d,mesh),"extended size builds","false","true"))continue;
        const auto metrics=validateMesh(s,mesh,true);const auto all=hwSlice(mesh,[](auto){return true;});
        const double tol=d.unitScale*2e-6;
        if(kind=="bolt"){
            s.near("under-head nominal axial length",-metrics.lo.y,d.boltLength,tol,2e-6);
            const auto shank=hwSlice(mesh,[](auto p){return p.y<0;});
            s.near("extended nominal thread-envelope diameter",2*shank.maxR,diameter*d.unitScale,tol,2e-6);
            s.check(metrics.hi.y>0,"head above mounting plane",num(metrics.hi.y),">0");
        }else{
            s.near("grounded mounting minimum Y",metrics.lo.y,0,tol);
            if(kind=="nut")s.near("extended nominal through-bore diameter",2*all.minR,diameter*d.unitScale,tol,2e-6);
            else s.check(2*all.minR>diameter*d.unitScale,"washer clearance exceeds nominal thread diameter",num(2*all.minR),"> "+num(diameter*d.unitScale));
        }
        s.check(parametric::generateParamSolid(d,again)&&sameMesh(mesh,again),"extended size byte determinism","different or failed","identical geometry");
        hwScaleCovariance(s,d,mesh);
    }
    s.note("Hardware M1.6..M30 extensions: full listed dimensions come from JSON for 137 rows; 16 additional regular-nut/DIN125/DIN912 rows test nominal size, origins, topology, finite data, exact repeats and unit covariance. Their head dimensions are not independently covered by the narrower JSON tables.");
}
// END HARDWARE SECTION

// BEGIN PLANTS SPLINES SECTION
Vec3d psBezierPoint(const SplineCageData& cage,const SplineSegment& e,double t) {
    const double u=1-t;
    const Vec3d a=cage.vertices[e.a].pos,b=cage.vertices[e.b].pos;
    return a*(u*u*u)+(a+e.ha)*(3*u*u*t)+(b+e.hb)*(3*u*t*t)+b*(t*t*t);
}
double psSequenceLength(const SplineCageData& cage,const SplineSequence& seq) {
    double result=0;
    for(u32 id:seq.segments) {
        if(id>=cage.segments.size()) return NAN;
        const auto& e=cage.segments[id];
        if(e.a>=cage.vertices.size()||e.b>=cage.vertices.size()) return NAN;
        Vec3d previous=cage.vertices[e.a].pos;
        for(unsigned k=1;k<=64;++k) {
            Vec3d current=psBezierPoint(cage,e,double(k)/64);
            result+=length(current-previous);previous=current;
        }
    }
    return result;
}
double psSequenceArea(const SplineCageData& cage,const SplineSequence& seq) {
    double result=0;
    for(u32 id:seq.segments) {
        if(id>=cage.segments.size()) return NAN;
        const auto& e=cage.segments[id];
        if(e.a>=cage.vertices.size()||e.b>=cage.vertices.size()) return NAN;
        Vec3d previous=cage.vertices[e.a].pos;
        for(unsigned k=1;k<=64;++k) {
            Vec3d current=psBezierPoint(cage,e,double(k)/64);
            result+=(previous.x*current.y-current.x*previous.y)/2;previous=current;
        }
    }
    return result;
}
bool psValidateCage(Suite& s,const SplineCageData& cage,bool expectedClosed) {
    s.check(!cage.vertices.empty()&&!cage.segments.empty()&&!cage.sequences.empty(),
            "nonempty spline cage",std::to_string(cage.vertices.size())+" vertices, "+
            std::to_string(cage.segments.size())+" segments, "+std::to_string(cage.sequences.size())+" sequences",">0 each");
    size_t invalidPoints=0,invalidHandles=0,invalidEndpoints=0,invalidRefs=0;
    size_t membershipErrors=0,continuityErrors=0,closureErrors=0,invalidFreeHandles=0;
    std::set<std::string> vertexIds,edgeIds,sequenceIds;
    for(const auto& v:cage.vertices) { if(!finite(v.pos))++invalidPoints;vertexIds.insert(v.id); }
    for(const auto& e:cage.segments) {
        if(!finite(e.ha)||!finite(e.hb))++invalidHandles;
        if(e.a>=cage.vertices.size()||e.b>=cage.vertices.size())++invalidEndpoints;
        edgeIds.insert(e.id);
    }
    for(const auto& h:cage.freeHandles)
        if(h.vertex>=cage.vertices.size()||!finite(h.in)||!finite(h.out))++invalidFreeHandles;
    std::vector<unsigned> membership(cage.segments.size(),0);
    double totalLength=0;
    for(const auto& seq:cage.sequences) {
        sequenceIds.insert(seq.id);
        if(seq.closed!=expectedClosed)++closureErrors;
        if(seq.first>=cage.vertices.size()||seq.segments.empty()) {++invalidRefs;continue;}
        u32 next=seq.first;
        for(u32 id:seq.segments) {
            if(id>=cage.segments.size()) {++invalidRefs;continue;}
            ++membership[id];const auto& e=cage.segments[id];
            if(e.sequence!=seq.id)++membershipErrors;
            if(e.a!=next)++continuityErrors;
            next=e.b;
        }
        if(expectedClosed ? next!=seq.first : next==seq.first)++continuityErrors;
        double l=psSequenceLength(cage,seq);
        s.check(std::isfinite(l)&&l>0,"positive curve length "+seq.id,num(l),">0 finite");
        totalLength+=l;
    }
    for(unsigned n:membership)if(n!=1)++membershipErrors;
    s.check(invalidPoints==0,"finite control positions",std::to_string(invalidPoints),"0 invalid");
    s.check(invalidHandles==0&&invalidFreeHandles==0,"finite valid relative handles",std::to_string(invalidHandles)+" segment, "+std::to_string(invalidFreeHandles)+" free","0 invalid");
    s.check(invalidEndpoints==0&&invalidRefs==0,"valid segment/sequence indices",std::to_string(invalidEndpoints)+" endpoints, "+std::to_string(invalidRefs)+" sequence refs","0 invalid");
    s.check(membershipErrors==0,"exactly one consistent sequence per segment",std::to_string(membershipErrors),"0 membership errors");
    s.check(continuityErrors==0,"contiguous sequence connectivity",std::to_string(continuityErrors),"0 discontinuities");
    s.check(closureErrors==0,"authored closed/open flags",std::to_string(closureErrors),expectedClosed?"all closed":"all open");
    s.check(vertexIds.size()==cage.vertices.size()&&edgeIds.size()==cage.segments.size()&&sequenceIds.size()==cage.sequences.size(),"unique stable control/edge/sequence IDs");
    s.check(std::isfinite(totalLength)&&totalLength>0,"finite positive total curve length",num(totalLength),">0 finite");
    return invalidPoints==0&&invalidHandles==0&&invalidEndpoints==0&&invalidRefs==0&&!cage.sequences.empty();
}
bool psBuildSpline(Suite& s,const parametric::ParamSplineDesc& p,SplineCageData& cage) {
    SplineCageData repeated;
    bool ok=parametric::generateParamSpline(p,cage);
    s.check(ok,"generateParamSpline succeeds");
    bool repeatedOk=parametric::generateParamSpline(p,repeated);
    s.check(repeatedOk,"repeat generation succeeds");
    s.check(sameCage(cage,repeated),"byte-exact repeated cage values and topology");
    if(!ok)return false;
    return psValidateCage(s,cage,p.shape!=SplineShapeType::Helix);
}
void psCheckPlanarity(Suite& s,const SplineCageData& cage) {
    double worst=0;
    for(const auto& v:cage.vertices)worst=std::max(worst,std::abs(v.pos.z));
    for(const auto& e:cage.segments)worst=std::max({worst,std::abs(e.ha.z),std::abs(e.hb.z)});
    s.near("XY planarity of controls and handles",worst,0,1e-14);
}
void psCheckRadialPeriod(Suite& s,const SplineCageData& cage,u32 teeth,double tol) {
    if(cage.sequences.empty())return;
    const auto& seq=cage.sequences[0];
    bool divisible=!seq.segments.empty()&&seq.segments.size()%teeth==0;
    s.check(divisible,"whole number of spans per tooth",std::to_string(seq.segments.size()),"multiple of teeth="+std::to_string(teeth));
    if(!divisible)return;
    const size_t stride=seq.segments.size()/teeth;
    const double angle=2*pi/teeth,cs=std::cos(angle),sn=std::sin(angle);
    auto rotate=[&](Vec3d p){return Vec3d{cs*p.x-sn*p.y,sn*p.x+cs*p.y,p.z};};
    double worst=0;
    for(size_t i=0;i<seq.segments.size();++i) {
        const auto& a=cage.segments[seq.segments[i]];
        const auto& b=cage.segments[seq.segments[(i+stride)%seq.segments.size()]];
        worst=std::max({worst,length(rotate(cage.vertices[a.a].pos)-cage.vertices[b.a].pos),
                        length(rotate(a.ha)-b.ha),length(rotate(a.hb)-b.hb)});
    }
    s.near("tooth rotational periodicity, positions and handles",worst,0,tol);
}
void testSplines(Suite& s) {
    const std::string src="native/src/geometry/frame_parametric.cpp:generateParamSpline";
    for(double mm:{0.01,100.0,10000.0}) {
        const double size=mm*0.001;
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Square;p.side1=size;p.side2=1.5*size;
        if(s.begin("Splines","Square sizeMm="+num(mm)+" side2/side1=1.5",src)) {
            SplineCageData c;if(psBuildSpline(s,p,c)) {
                psCheckPlanarity(s,c);
                Vec3d lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
                for(const auto& v:c.vertices){lo.x=std::min(lo.x,v.pos.x);lo.y=std::min(lo.y,v.pos.y);lo.z=std::min(lo.z,v.pos.z);hi.x=std::max(hi.x,v.pos.x);hi.y=std::max(hi.y,v.pos.y);hi.z=std::max(hi.z,v.pos.z);}
                s.nearVec("authored minimum corner",lo,{},size*1e-12,"native/src/geometry/frame_parametric.cpp:1231-1237 generateParamSpline Square; native/src/geometry/spline_edit.cpp:164 makeSquareSpline");
                s.nearVec("authored square dimensions",hi-lo,{size,1.5*size,0},size*1e-12);
                s.near("analytic rectangle perimeter",psSequenceLength(c,c.sequences[0]),5*size,size*1e-11);
                s.check(c.vertices.size()==4&&c.segments.size()==4&&c.sequences.size()==1,"square topology counts",std::to_string(c.vertices.size())+" vertices, "+std::to_string(c.segments.size())+" segments","4 vertices,4 segments,1 sequence");
            }
        }
        p.shape=SplineShapeType::Circle;p.diameter=size;
        if(s.begin("Splines","Circle diameterMm="+num(mm),src)) {
            SplineCageData c;if(psBuildSpline(s,p,c)) {
                psCheckPlanarity(s,c);double worst=0;
                for(const auto& v:c.vertices)worst=std::max(worst,std::abs(length(v.pos)-size/2));
                s.near("analytic circle endpoint radius",worst,0,size*1e-12,0,"native/src/geometry/frame_parametric.cpp:1241 generateParamSpline Circle; native/src/geometry/spline_edit.cpp:120 makeCircleSpline");
                s.near("circle cubic circumference approximation",psSequenceLength(c,c.sequences[0]),pi*size,0,0.0003);
                s.check(c.vertices.size()==4&&c.segments.size()==4&&c.sequences.size()==1,"circle four-span topology");
            }
        }
        for(u32 faces:{3u,6u,64u}) {
            p.shape=SplineShapeType::Polyhedron;p.faces=faces;
            if(!s.begin("Splines","Polyhedron diameterMm="+num(mm)+" faces="+std::to_string(faces),src))continue;
            SplineCageData c;if(!psBuildSpline(s,p,c))continue;
            psCheckPlanarity(s,c);double worst=0,handle=0;
            for(const auto& v:c.vertices)worst=std::max(worst,std::abs(length(v.pos)-size/2));
            for(const auto& e:c.segments)handle=std::max({handle,length(e.ha),length(e.hb)});
            s.near("analytic polygon endpoint radius",worst,0,size*1e-12,0,"native/src/geometry/frame_parametric.cpp:1245 generateParamSpline Polyhedron; native/src/geometry/spline_edit.cpp:229 makeNGonSpline");
            s.near("straight polygon handles",handle,0,0);
            s.near("analytic regular polygon perimeter",psSequenceLength(c,c.sequences[0]),faces*size*std::sin(pi/faces),size*1e-11);
            s.check(c.vertices.size()==faces&&c.segments.size()==faces&&c.sequences.size()==1,"polygon topology counts",std::to_string(c.vertices.size())+" vertices",std::to_string(faces)+" vertices/segments,1 sequence");
        }
    }
    struct PsHelix {double turns,start,end,pitch;};
    for(const PsHelix p0:std::array<PsHelix,4>{{{0.01,0.02,0.02,0.01},{5,0.02,0.02,0.01},{64,0.02,0.02,0.01},{2.25,0.02,0.05,0.03}}}) {
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Helix;p.turns=p0.turns;p.startDiameter=p0.start;p.endDiameter=p0.end;p.pitch=p0.pitch;
        if(!s.begin("Splines","Helix turns="+num(p.turns)+" startDiameter="+num(p.startDiameter)+" endDiameter="+num(p.endDiameter)+" pitch="+num(p.pitch),src))continue;
        SplineCageData c;if(!psBuildSpline(s,p,c))continue;
        s.nearVec("Helix authored first point",c.vertices.front().pos,{},0);
        s.nearVec("analytic helix endpoint",c.vertices.back().pos,{p.endDiameter/2*std::cos(2*pi*p.turns)-p.startDiameter/2,p.pitch*p.turns,p.endDiameter/2*std::sin(2*pi*p.turns)},1e-12);
        const size_t n=size_t(std::ceil(4*p.turns));
        s.check(c.segments.size()==n&&c.vertices.size()==n+1&&c.sequences.size()==1,"helix connected open-chain counts",std::to_string(c.segments.size())+" segments",std::to_string(n)+" segments; vertices=segments+1");
        if(p.startDiameter==p.endDiameter)s.near("analytic constant-radius helix length",psSequenceLength(c,c.sequences[0]),p.turns*std::hypot(pi*p.startDiameter,p.pitch),0,0.0003);
    }
    struct PsText {const char* text;const char* label;size_t firstGlyphVertices;size_t totalVertices;};
    // Independent contour counts and the L/П bearings come from the committed
    // original-font fixtures, tests/scenes/text-glyph-reference.json, not from
    // the native builder's output. Descenders are not the authored baseline.
    for(const PsText t:std::array<PsText,3>{{{"Line1","ASCII Line1",6,42},{"Привет мир","Cyrillic Привет мир",8,100},{"Line1\nLine2","multiline Line1\\nLine2",6,87}}}) {
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Text;p.text=t.text;p.textHeight=0.1;
        if(!s.begin("Splines",std::string("Text ")+t.label+" textHeight=0.1",src))continue;
        SplineCageData c;if(!psBuildSpline(s,p,c))continue;
        psCheckPlanarity(s,c);
        s.check(c.vertices.size()==t.totalVertices&&c.segments.size()==t.totalVertices,"original glyph contour counts",std::to_string(c.vertices.size())+" vertices, "+std::to_string(c.segments.size())+" segments",std::to_string(t.totalVertices)+" of each");
        if(c.vertices.size()>=t.firstGlyphVertices) {
            double minX=INFINITY,minY=INFINITY;
            for(size_t i=0;i<t.firstGlyphVertices;++i){minX=std::min(minX,c.vertices[i].pos.x);minY=std::min(minY,c.vertices[i].pos.y);}
            s.near("first glyph left bearing from left-baseline origin",minX,0.135*p.textHeight,3e-8*p.textHeight);
            s.near("first-line baseline Y",minY,0,3e-8*p.textHeight);
        }
        if(p.text.find('\n')!=std::string::npos) {
            parametric::ParamSplineDesc first=p;first.text="Line1";
            parametric::ParamSplineDesc second=p;second.text="Line2";
            SplineCageData a,b;bool ok=parametric::generateParamSpline(first,a)&&parametric::generateParamSpline(second,b);
            s.check(ok,"separate line fixtures generate");
            if(ok&&s.check(c.vertices.size()==a.vertices.size()+b.vertices.size(),"multiline concatenates glyph controls")) {
                double firstError=0,secondError=0;
                for(size_t i=0;i<a.vertices.size();++i)firstError=std::max(firstError,length(c.vertices[i].pos-a.vertices[i].pos));
                for(size_t i=0;i<b.vertices.size();++i)secondError=std::max(secondError,length(c.vertices[a.vertices.size()+i].pos-(b.vertices[i].pos+Vec3d{0,-1.842*p.textHeight,0})));
                s.near("multiline first-line origin unchanged",firstError,0,0);
                s.near("multiline left reset and independent baseline advance",secondError,0,1e-14);
            }
        }
    }
    // The origin placement above tolerates Float32 scalar precision; this
    // separate assertion explicitly checks the stronger Float64 font contract.
    if(s.begin("Splines","Text exact-font-baseline L textHeight=0.1","AGENTS.md:111; native/src/geometry/frame_font_data.hpp:kNumbers; native/src/geometry/frame_parametric.cpp:EmbeddedFontCache::readNum")) {
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Text;p.text="L";p.textHeight=0.1;
        SplineCageData c;if(psBuildSpline(s,p,c)) {
            double minY=INFINITY;for(const auto& v:c.vertices)minY=std::min(minY,v.pos.y);
            s.near("shared Float64 baseline scalar fidelity",minY,0,1e-14);
        }
    }
    for(u32 teeth:{4u,12u,20u,64u,200u})for(double module:{0.5,2.0,5.0}) {
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Gear;p.teeth=teeth;p.moduleMm=module;
        const double m=module*p.unitScale,rp=m*teeth/2,root=std::max(0.05*m,rp-1.25*m),tip=rp+m;
        p.boreDiameter=0.4*root;
        if(!s.begin("Splines","Gear teeth="+std::to_string(teeth)+" moduleMm="+num(module)+" boreDiameter="+num(p.boreDiameter)+" unitScale=0.001",src))continue;
        SplineCageData c;if(!psBuildSpline(s,p,c))continue;
        psCheckPlanarity(s,c);psCheckRadialPeriod(s,c,teeth,1e-10*tip);
        double minR=INFINITY,maxR=0;
        for(u32 id:c.sequences[0].segments){const auto& v=c.vertices[c.segments[id].a].pos;double r=std::hypot(v.x,v.y);minR=std::min(minR,r);maxR=std::max(maxR,r);}
        s.near("independent involute root-radius envelope",minR,root,1e-11*tip);
        s.near("independent involute addendum-radius envelope",maxR,tip,1e-11*tip);
        double area=psSequenceArea(c,c.sequences[0]);s.check(area>0&&std::isfinite(area),"gear outer-loop winding",num(area),"positive sampled signed area");
        if(s.check(c.sequences.size()==2,"gear outer plus bore loop count",std::to_string(c.sequences.size()),"2")) {
            double boreError=0;for(u32 id:c.sequences[1].segments)boreError=std::max(boreError,std::abs(length(c.vertices[c.segments[id].a].pos)-p.boreDiameter/2));
            s.near("gear bore radius",boreError,0,tip*1e-12);
            double boreArea=psSequenceArea(c,c.sequences[1]);s.check(boreArea<0,"gear bore opposite winding",num(boreArea),"negative sampled signed area");
        }
    }
    struct PsPulleyProfile {const char* name;double pitch,pld;};
    for(const auto profile:std::array<PsPulleyProfile,5>{{{"GT2",2,.254},{"GT3",3,.381},{"GT5",5,.5715},{"H3M",3,.381},{"H5M",5,.5715}}})for(u32 teeth:{8u,20u,200u}) {
        parametric::ParamSplineDesc p;p.shape=SplineShapeType::Pulley;p.teeth=teeth;p.pulleyProfile=profile.name;p.boreDiameter=0.0001;
        const double outer=(teeth*profile.pitch/(2*pi)-profile.pld)*p.unitScale;
        if(!s.begin("Splines","Pulley profile="+p.pulleyProfile+" teeth="+std::to_string(teeth)+" boreDiameter=0.0001 unitScale=0.001",src))continue;
        SplineCageData c;if(!psBuildSpline(s,p,c))continue;
        psCheckPlanarity(s,c);psCheckRadialPeriod(s,c,teeth,outer*1e-10);
        s.check(c.sequences[0].segments.size()==5*teeth,"five spans per timing tooth",std::to_string(c.sequences[0].segments.size()),std::to_string(5*teeth));
        double maxR=0;for(u32 id:c.sequences[0].segments){const auto& v=c.vertices[c.segments[id].a].pos;maxR=std::max(maxR,std::hypot(v.x,v.y));}
        s.near("independent pitch/PLD outer-radius envelope",maxR,outer,outer*1e-11);
        double area=psSequenceArea(c,c.sequences[0]);s.check(area>0&&std::isfinite(area),"pulley outer-loop winding",num(area),"positive sampled signed area");
        if(s.check(c.sequences.size()==2,"pulley outer plus bore loop count",std::to_string(c.sequences.size()),"2")) {
            double boreError=0;for(u32 id:c.sequences[1].segments)boreError=std::max(boreError,std::abs(length(c.vertices[c.segments[id].a].pos)-p.boreDiameter/2));
            s.near("pulley bore radius",boreError,0,1e-14);
            double boreArea=psSequenceArea(c,c.sequences[1]);s.check(boreArea<0,"pulley bore opposite winding",num(boreArea),"negative sampled signed area");
        }
    }
}
void psCheckWoodyGroundRings(Suite& s,const CanonicalMesh& mesh,const plants::PlantParams& p) {
    // Sleeves are deliberately open. Recover their true boundary loops after
    // welding shading aliases; never cap sleeves or split T-junctions here.
    CanonicalMesh bark;bark.positions=mesh.positions;
    for(size_t t=0;t<mesh.indices.size()/3&&t<mesh.triMaterialIds.size();++t)
        if(mesh.triMaterialIds[t]==1)for(size_t j=0;j<3;++j)bark.indices.push_back(mesh.indices[3*t+j]);
    if(!s.check(!bark.indices.empty(),"woody preset contains bark triangles"))return;
    const auto m=measureMesh(bark,true);
    if(m.invalidPositions||m.invalidIndices||m.logical.empty())return;
    std::vector<std::vector<u32>> adjacency(m.logicalPositions.size());
    for(const auto& [e,count]:m.edges)if(count.uses==1){adjacency[e.first].push_back(e.second);adjacency[e.second].push_back(e.first);}
    std::vector<bool> visited(adjacency.size(),false);
    size_t baseRings=0;double minY=INFINITY,maxY=-INFINITY;bool cyclic=true;
    for(u32 start=0;start<adjacency.size();++start) {
        if(visited[start]||adjacency[start].empty())continue;
        std::vector<u32> component{start};visited[start]=true;
        for(size_t i=0;i<component.size();++i)for(u32 next:adjacency[component[i]])if(!visited[next]){visited[next]=true;component.push_back(next);}
        Vec3d center{};for(u32 v:component)center=center+m.logicalPositions[v];center=center*(1.0/double(component.size()));
        if(length(center)>std::max(m.scale*2e-6,1e-12))continue;
        ++baseRings;cyclic=cyclic&&component.size()>=3;
        for(u32 v:component){cyclic=cyclic&&adjacency[v].size()==2;minY=std::min(minY,m.logicalPositions[v].y);maxY=std::max(maxY,m.logicalPositions[v].y);}
    }
    const size_t expected=p.preset==plants::PlantPreset::Palm?1:std::clamp(p.trunks,1u,7u);
    s.check(baseRings==expected,"recover all trunk-bottom boundary rings",std::to_string(baseRings),std::to_string(expected));
    s.check(cyclic,"trunk-bottom boundaries are simple cycles");
    const double tol=std::max(m.scale*2e-7,1e-12);
    s.check(baseRings>0&&std::isfinite(minY)&&std::isfinite(maxY)&&std::max(std::abs(minY),std::abs(maxY))<=tol,
            "woody trunk base ring lies in authored Y=0 plane","minY="+num(minY)+", maxY="+num(maxY)+", baseRings="+std::to_string(baseRings),
            "all base-ring |Y| <= "+num(tol),"AGENTS.md:105; native/src/geometry/procedural_plants.cpp:46-66 PlantMeshAccum::addWoodySleeve");
}
uint32_t psPngBe32(const std::vector<u8>& bytes,size_t i) {
    return (uint32_t(bytes[i])<<24)|(uint32_t(bytes[i+1])<<16)|(uint32_t(bytes[i+2])<<8)|uint32_t(bytes[i+3]);
}
void psCheckPng(Suite& s,const std::vector<u8>& png) {
    constexpr std::array<u8,8> signature{0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a};
    bool hasHeader=png.size()>=33;
    s.check(hasHeader,"PNG contains complete signature/IHDR",std::to_string(png.size())+" bytes",">=33 bytes");
    s.check(png.size()>=8&&std::equal(signature.begin(),signature.end(),png.begin()),"exact PNG signature","bytes="+std::to_string(png.size()),"89 50 4E 47 0D 0A 1A 0A");
    if(!hasHeader)return;
    s.check(psPngBe32(png,8)==13&&std::string(png.begin()+12,png.begin()+16)=="IHDR","PNG first chunk is 13-byte IHDR");
    uint32_t width=psPngBe32(png,16),height=psPngBe32(png,20);
    s.check(width>0&&height>0,"PNG nonzero dimensions",std::to_string(width)+"x"+std::to_string(height),"both >0");
    s.check(png[24]==8&&png[25]==6,"PNG RGBA8 declaration",std::to_string(png[24])+","+std::to_string(png[25]),"8,6");
    bool complete=false,hasPixels=false,validChunks=true;
    for(size_t at=8;at<png.size();) {
        if(png.size()-at<12){validChunks=false;break;}
        uint32_t size=psPngBe32(png,at);
        if(uint64_t(size)+12>png.size()-at){validChunks=false;break;}
        std::string type(png.begin()+ptrdiff_t(at+4),png.begin()+ptrdiff_t(at+8));
        if(type=="IDAT"&&size>0)hasPixels=true;
        at+=size_t(size)+12;
        if(type=="IEND"){complete=size==0&&at==png.size();break;}
    }
    s.check(validChunks&&complete&&hasPixels,"complete PNG chunk bounds, pixel data and IEND");
}
void testPlants(Suite& s) {
    const std::string source="native/src/geometry/procedural_plants.cpp:generateProceduralPlant";
    static_assert(static_cast<unsigned>(plants::PlantPreset::Count)==16,"Extend the preset conformance matrix when the catalogue changes");
    for(unsigned type=0;type<16;++type) {
        auto preset=static_cast<plants::PlantPreset>(type);
        for(double growth:{0.0,0.25,0.5,1.0})for(double density:{0.0,0.5,1.0})for(double day:{1.0,100.0,200.0,300.0}) {
            auto p=plants::defaultPlantParams(preset);p.growth=growth*100;p.density=density*100;p.dayOfYear=day;
            std::string id=std::string("Plant ")+plants::plantPresetId(preset)+" preset="+std::to_string(type)+" growth="+num(growth)+" density="+num(density)+" dayOfYear="+num(day)+" seed="+std::to_string(p.seed)+" heightMm="+num(p.heightMm)+" unitScale=0.001";
            if(!s.begin("Plants",id,source))continue;
            CanonicalMesh mesh,again;
            bool ok=plants::generateProceduralPlant(p,mesh,101,202);
            s.check(ok,"generateProceduralPlant succeeds");
            s.check(plants::generateProceduralPlant(p,again,101,202),"repeat plant generation succeeds");
            s.check(sameMesh(mesh,again),"same seed produces byte-identical geometry, normals, UVs and materials");
            const bool ground=type>=8;
            const bool winterDormant=day==1&&(preset==plants::PlantPreset::Shrub||preset==plants::PlantPreset::Daisy||preset==plants::PlantPreset::Poppy||preset==plants::PlantPreset::Lavender||preset==plants::PlantPreset::Iris);
            const bool empty=growth==0||(ground&&(density==0||winterDormant));
            if(empty) {
                s.check(mesh.positions.empty()&&mesh.normals.empty()&&mesh.uvs.empty()&&mesh.indices.empty()&&mesh.triMaterialIds.empty(),
                        growth==0?"zero growth empty-geometry contract":density==0?"zero ground density empty-geometry contract":"winter ground-plant dormancy empty geometry",
                        std::to_string(mesh.positions.size())+" vertices, "+std::to_string(mesh.indices.size()/3)+" triangles","empty geometry");
            }
            const auto m=validateMesh(s,mesh,false,!empty);
            if(!empty&&ok) {
                s.check(mesh.hasAuthoredUv&&mesh.uvs.size()==mesh.positions.size(),"complete authored foliage/bark UVs");
                s.check(mesh.materialPalette==std::vector<u32>{101,202},"explicit material palette retained");
                bool slots=mesh.triMaterialIds.size()==mesh.indices.size()/3;
                size_t bark=0,foliage=0;
                for(auto slot:mesh.triMaterialIds){slots=slots&&(slot==1||slot==2);bark+=slot==1;foliage+=slot==2;}
                s.check(slots,"valid per-triangle bark/foliage material slots");
                if(ground)s.check(bark==0&&foliage>0,"ground plants contain foliage only",std::to_string(bark)+" bark, "+std::to_string(foliage)+" foliage triangles","0 bark and >0 foliage");
                else {
                    s.check(bark>0,"positive-growth woody preset retains trunk",std::to_string(bark),">0 bark triangles");
                    if(density==0)s.check(foliage==0,"zero-density woody preset has no foliage",std::to_string(foliage),"0 foliage triangles");
                    if(m.invalidPositions==0&&m.invalidIndices==0)psCheckWoodyGroundRings(s,mesh,p);
                }
            }
        }
        if(s.begin("PlantTextures",std::string("PlantPNG bark preset=")+plants::plantPresetId(preset),"native/src/geometry/procedural_plants.cpp:generateProceduralBarkPng/encodeRgbaPng")) {
            auto png=plants::generateProceduralBarkPng(preset);psCheckPng(s,png);
            s.check(png==plants::generateProceduralBarkPng(preset),"byte-identical repeated bark PNG");
        }
        for(double day:{1.0,100.0,200.0,300.0}) {
            if(!s.begin("PlantTextures",std::string("PlantPNG foliage preset=")+plants::plantPresetId(preset)+" dayOfYear="+num(day),"native/src/geometry/procedural_plants.cpp:generateProceduralFoliagePng/encodeRgbaPng"))continue;
            auto png=plants::generateProceduralFoliagePng(preset,day);psCheckPng(s,png);
            s.check(png==plants::generateProceduralFoliagePng(preset,day),"byte-identical repeated seasonal foliage PNG");
        }
    }
}
// END PLANTS SPLINES SECTION

// BEGIN MORPH PHYSICS SECTION
constexpr const char* mpMorphSource="native/src/scene/morph_physics.cpp: MorphTag::evaluatePolygon/evaluateSpline";
constexpr const char* mpPhysicsSource="native/src/scene/morph_physics.cpp: SplinePhysicsTag::step/resetFromCage";

CanonicalMesh mpBaseMesh() {
    // A real, planar mesh whose canonical first-use order is stable. This keeps
    // crease alias creation from confounding the independent trajectory oracle.
    CanonicalMesh mesh;
    mesh.name="Morph square";
    mesh.positions={{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    mesh.indices={0,1,2,0,2,3};
    mesh.normals.assign(4,{0,0,1});
    mesh.uvs={{0,0},{1,0},{1,1},{0,1}};
    mesh.hasAuthoredUv=true;
    mesh.recomputeBounds();
    return mesh;
}
SplineCageData mpBaseCage() {
    SplineCageData cage;
    const auto mesh=mpBaseMesh();
    for(size_t i=0;i<mesh.positions.size();++i)
        cage.vertices.push_back({"v"+std::to_string(i),dvec(mesh.positions[i])});
    SplineSequence sequence;
    sequence.id="loop"; sequence.first=0; sequence.closed=true;
    for(u32 i=0;i<4;++i) {
        SplineSegment edge;
        edge.id="e"+std::to_string(i); edge.a=i; edge.b=(i+1)%4;
        edge.sequence=sequence.id;
        const Vec3d tangent=(cage.vertices[edge.b].pos-cage.vertices[edge.a].pos)*(1.0/3.0);
        edge.ha=tangent; edge.hb=tangent*-1.0;
        cage.segments.push_back(edge); sequence.segments.push_back(i);
    }
    cage.sequences.push_back(sequence); cage.nextId=9;
    return cage;
}
Vec3d mpRotateZ(Vec3d v,double angle) {
    return {v.x*std::cos(angle)-v.y*std::sin(angle),
            v.x*std::sin(angle)+v.y*std::cos(angle),v.z};
}
std::vector<Vec3d> mpPoints(const CanonicalMesh& mesh) {
    std::vector<Vec3d> out; out.reserve(mesh.positions.size());
    for(auto p:mesh.positions)out.push_back(dvec(p));
    return out;
}
std::vector<Vec3d> mpPoints(const SplineCageData& cage) {
    std::vector<Vec3d> out; out.reserve(cage.vertices.size());
    for(const auto& v:cage.vertices)out.push_back(v.pos);
    return out;
}
bool mpExactPoints(const std::vector<Vec3d>& a,const std::vector<Vec3d>& b) {
    return sameVector(a,b,[](auto x,auto y){return exact(x,y);});
}
double mpWorstDistance(const std::vector<Vec3d>& a,const std::vector<Vec3d>& b,size_t* at=nullptr) {
    if(a.size()!=b.size())return INFINITY;
    double worst=0;
    for(size_t i=0;i<a.size();++i) {
        const double error=length(a[i]-b[i]);
        if(!finite(a[i])||!finite(b[i])||!std::isfinite(error))return INFINITY;
        if(error>worst){worst=error;if(at)*at=i;}
    }
    return worst;
}
void mpComparePoints(Suite& s,const std::string& label,const std::vector<Vec3d>& actual,
                     const std::vector<Vec3d>& expected,double tolerance) {
    size_t at=0; const double worst=mpWorstDistance(actual,expected,&at);
    const std::string detail="maxError="+num(worst)+", vertex="+std::to_string(at)
        +(at<actual.size()?", actual="+vec(actual[at]):"")
        +(at<expected.size()?", expected="+vec(expected[at]):"");
    s.check(std::isfinite(worst)&&worst<=tolerance,label,detail,
            "same vertex count; max distance <= "+num(tolerance));
}
struct MpMorphFixture {
    bool spline=false;
    CanonicalMesh mesh=mpBaseMesh();
    SplineCageData cage=mpBaseCage();
    MorphTag tag;
    explicit MpMorphFixture(bool splineDomain):spline(splineDomain) {
        if(spline)tag.captureSplineRest(cage);else tag.capturePolygonRest(mesh);
    }
    u32 add(const std::string& name,MorphInterp interpolation,const std::function<Vec3d(Vec3d)>& transform) {
        if(spline) {
            auto posed=cage;
            for(auto& v:posed.vertices)v.pos=transform(v.pos);
            return tag.addPoseFromSpline(posed,name,interpolation);
        }
        auto posed=mesh;
        for(auto& v:posed.positions){const auto p=transform(dvec(v));v={float(p.x),float(p.y),float(p.z)};}
        return tag.addPoseFromPolygon(posed,name,interpolation);
    }
    bool evaluate(CanonicalMesh& resultMesh,SplineCageData& resultCage)const {
        if(spline){resultCage=cage;return tag.evaluateSpline(resultCage);}
        resultMesh=mesh;return tag.evaluatePolygon(resultMesh);
    }
    std::vector<Vec3d> rest()const{return spline?mpPoints(cage):mpPoints(mesh);}
    std::vector<Vec3d> points(const CanonicalMesh& resultMesh,const SplineCageData& resultCage)const {
        return spline?mpPoints(resultCage):mpPoints(resultMesh);
    }
};
bool mpFiniteCage(const SplineCageData& cage,std::string* detail=nullptr) {
    for(size_t i=0;i<cage.vertices.size();++i)if(!finite(cage.vertices[i].pos)) {
        if(detail)*detail="vertex="+std::to_string(i)+" position="+vec(cage.vertices[i].pos);
        return false;
    }
    for(size_t i=0;i<cage.segments.size();++i)if(!finite(cage.segments[i].ha)||!finite(cage.segments[i].hb)) {
        if(detail)*detail="segment="+std::to_string(i)+" ha="+vec(cage.segments[i].ha)+" hb="+vec(cage.segments[i].hb);
        return false;
    }
    return true;
}

void testMorph(Suite& s) {
    const std::array<std::pair<MorphInterp,const char*>,3> interps={{{MorphInterp::Linear,"Linear"},{MorphInterp::Arc,"Arc"},{MorphInterp::Spline,"Spline"}}};
    for(bool spline:{false,true})for(const auto& [interpolation,name]:interps)for(double weight:{0.0,0.25,0.5,0.75,1.0}) {
        const std::string id="Morph domain="+std::string(spline?"spline":"polygon")+", interpolation="+name+", normalizedWeight="+num(weight);
        if(!s.begin("morph",id,mpMorphSource))continue;
        MpMorphFixture f(spline);
        const Vec3d delta{0.25,0.5,1.0};
        const u32 pose=f.add("Trajectory",interpolation,[&](Vec3d p){return interpolation==MorphInterp::Arc?mpRotateZ(p,pi/2):p+delta;});
        s.check(pose==0&&f.tag.poses.size()==1,"pose add",std::to_string(pose),"index 0, one pose");
        s.check(f.tag.setPoseWeight(pose,weight*100),"percentage weight accepted",num(weight*100),"accepted");
        CanonicalMesh a,b; SplineCageData ca,cb;
        const bool ok=f.evaluate(a,ca);const bool again=f.evaluate(b,cb);
        s.check(ok&&again,"both evaluations succeed");
        s.check(spline?sameCage(ca,cb):sameMesh(a,b),"repeated builds byte-identical");
        auto expected=f.rest();
        // Independent Bernstein cubic: unified half-slope Hermite (endpoint slopes d/2) across polygon and spline domains.
        const double one=1-weight;
        const double curve=3*one*one*weight/6+3*one*weight*weight*5/6+weight*weight*weight;
        for(auto& p:expected)p=interpolation==MorphInterp::Arc?mpRotateZ(p,pi*weight/2)
            :p+delta*(interpolation==MorphInterp::Spline?curve:weight);
        mpComparePoints(s,"analytic trajectory",f.points(a,ca),expected,spline?2e-12:8e-7);
        if(spline)s.check(mpFiniteCage(ca),"finite spline points and handles");
        else {
            s.check(a.indices==f.mesh.indices,"polygon connectivity preserved");
            s.check(a.uvs.size()==f.mesh.uvs.size()&&sameVector(a.uvs,f.mesh.uvs,[](auto x,auto y){return exact(x,y);}),"authored UVs preserved");
        }
        // Re-evaluate the already-deformed output to expose accidental accumulation.
        const auto first=f.points(a,ca);
        s.check(spline?f.tag.evaluateSpline(ca):f.tag.evaluatePolygon(a),"in-place reevaluation succeeds");
        s.check(mpExactPoints(first,f.points(a,ca)),"in-place evaluation does not accumulate");
        s.check(f.tag.setPoseWeight(pose,0),"zero weight accepted");
        s.check(spline?f.tag.evaluateSpline(ca):f.tag.evaluatePolygon(a),"zero-weight reevaluation succeeds");
        s.check(mpExactPoints(f.points(a,ca),f.rest()),"zero weights restore exact base vertices");
    }

    for(bool spline:{false,true}) {
        const std::string domain=spline?"spline":"polygon";
        if(s.begin("morph","Morph mixed composition domain="+domain+", Arc90=50%, Linear(1,.5,-.25)=50%, Spline(0,0,1)=50%",mpMorphSource)) {
            MpMorphFixture f(spline);
            f.add("Turn",MorphInterp::Arc,[](Vec3d p){return mpRotateZ(p,pi/2);});
            f.add("Slide",MorphInterp::Linear,[](Vec3d p){return p+Vec3d{1,.5,-.25};});
            f.add("Lift",MorphInterp::Spline,[](Vec3d p){return p+Vec3d{0,0,1};});
            for(u32 i=0;i<3;++i)s.check(f.tag.setPoseWeight(i,50),"mixed pose weight set");
            CanonicalMesh a,b;SplineCageData ca,cb;
            s.check(f.evaluate(a,ca)&&f.evaluate(b,cb),"mixed evaluations succeed");
            auto expected=f.rest();for(auto& p:expected)p=mpRotateZ(p,pi/4)+Vec3d{.5,.25,.375};
            mpComparePoints(s,"sum of independent trajectories",f.points(a,ca),expected,spline?2e-12:1e-6);
            s.check(spline?sameCage(ca,cb):sameMesh(a,b),"mixed composition deterministic");
            for(u32 i=0;i<3;++i)f.tag.setPoseWeight(i,0);
            s.check(f.evaluate(a,ca),"all-zero mixed evaluation succeeds");
            s.check(mpExactPoints(f.points(a,ca),f.rest()),"all-zero multi-pose exact restoration");
        }

        if(s.begin("morph","Morph management domain="+domain+", add A/B/C, weights25/50/75%, renameA, reorder0to2, delete2", "native/src/scene/morph_physics.cpp: MorphTag::renamePose/reorderPose/removePose")) {
            MpMorphFixture f(spline);
            const std::array<Vec3d,3> delta={Vec3d{1,0,0},Vec3d{0,2,0},Vec3d{0,0,3}};
            for(u32 i=0;i<3;++i){f.add(std::string(1,char('A'+i)),MorphInterp::Linear,[&](Vec3d p){return p+delta[i];});f.tag.setPoseWeight(i,25.0*(i+1));}
            const std::array<std::string,3> ids={f.tag.poses[0].id,f.tag.poses[1].id,f.tag.poses[2].id};
            f.tag.activePoseIndex=1;f.tag.activePoseId=ids[1];
            s.check(f.tag.renamePose(0,"Alpha")&&f.tag.poses[0].name=="Alpha"&&f.tag.poses[0].id==ids[0],"rename preserves ID");
            s.check(f.tag.reorderPose(0,2),"reorder succeeds");
            s.check(f.tag.poses[0].id==ids[1]&&f.tag.poses[1].id==ids[2]&&f.tag.poses[2].id==ids[0],"reorder preserves pose identities");
            s.check(f.tag.activePoseIndex==0&&f.tag.poses[f.tag.activePoseIndex].id==ids[1],"reorder preserves active identity");
            CanonicalMesh mesh;SplineCageData cage;s.check(f.evaluate(mesh,cage),"post-reorder evaluate succeeds");
            auto expected=f.rest();for(auto& p:expected)p=p+Vec3d{.25,1,2.25};
            mpComparePoints(s,"rename/reorder preserve weighted result",f.points(mesh,cage),expected,1e-6);
            s.check(f.tag.removePose(2)&&f.tag.poses.size()==2,"delete removes exactly one pose");
            s.check(f.evaluate(mesh,cage),"post-delete evaluate succeeds");
            expected=f.rest();for(auto& p:expected)p=p+Vec3d{0,1,2.25};
            mpComparePoints(s,"delete removes only deleted contribution",f.points(mesh,cage),expected,1e-6);
            const auto before=f.tag.poses;
            s.check(!f.tag.renamePose(0,"")&&!f.tag.renamePose(99,"bad")&&!f.tag.removePose(99)&&!f.tag.reorderPose(0,99),"invalid management operations rejected");
            s.check(f.tag.poses.size()==before.size()&&f.tag.poses[0].id==before[0].id&&f.tag.poses[0].name==before[0].name&&f.tag.poses[0].weight==before[0].weight,"rejected operations preserve pose data");
        }

        if(s.begin("morph","Morph identity domain="+domain+", add A/B/C, activeB(index1), removeA(index0), addD", "native/src/scene/morph_physics.cpp: MorphTag::removePose/addPoseFromPolygon/addPoseFromSpline")) {
            MpMorphFixture f(spline);
            for(int i=0;i<3;++i)f.add(std::string(1,char('A'+i)),MorphInterp::Linear,[i](Vec3d p){return p+Vec3d{0,0,double(i+1)};});
            const auto activeId=f.tag.poses[1].id;
            f.tag.activePoseIndex=1;f.tag.activePoseId=activeId;
            s.check(f.tag.removePose(0),"delete earlier pose succeeds");
            const std::string actualId=f.tag.activePoseIndex<f.tag.poses.size()?f.tag.poses[f.tag.activePoseIndex].id:"out of range";
            s.check(actualId==activeId,"delete preserves surviving active pose",actualId+", index="+std::to_string(f.tag.activePoseIndex),activeId+", index=0");
            f.add("D",MorphInterp::Linear,[](Vec3d p){return p+Vec3d{4,0,0};});
            std::set<std::string> uniqueIds;std::string actual;
            for(const auto& pose:f.tag.poses){uniqueIds.insert(pose.id);actual+=(actual.empty()?"":",")+pose.id;}
            s.check(uniqueIds.size()==f.tag.poses.size(),"add after delete keeps unique pose IDs",actual,"three distinct IDs");
        }

        for(const auto& [interpolation,name]:interps) {
            const std::string params=interpolation==MorphInterp::Linear?"targetDelta=(.25,.75,0), two orthogonal unit poses"
                :interpolation==MorphInterp::Arc?"target=rotationZ22.5deg, endpoint=rotationZ90deg":"target=25% cubic trajectory, endpointDelta=(0,0,1)";
            if(!s.begin("morph","Morph Solve domain="+domain+", interpolation="+name+", "+params+", damping=1e-8", "native/src/scene/morph_physics.cpp: MorphTag::solveWeightsFromTargets/evaluatePolygon/evaluateSpline"))continue;
            MpMorphFixture f(spline); f.tag.mode=MorphMode::Solve;
            std::vector<std::pair<u32,Vec3f>> targets;
            auto expected=f.rest();
            constexpr double lambda=1e-8;
            if(interpolation==MorphInterp::Linear) {
                f.add("X",interpolation,[](Vec3d p){return p+Vec3d{1,0,0};});
                f.add("Y",interpolation,[](Vec3d p){return p+Vec3d{0,1,0};});
                for(auto& p:expected)p=p+Vec3d{.25,.75,0};
            } else if(interpolation==MorphInterp::Arc) {
                f.add("Turn",interpolation,[](Vec3d p){return mpRotateZ(p,pi/2);});
                for(auto& p:expected)p=mpRotateZ(p,pi/8);
            } else {
                f.add("Lift",interpolation,[](Vec3d p){return p+Vec3d{0,0,1};});
                const double quarter=0.203125;
                for(auto& p:expected)p=p+Vec3d{0,0,quarter};
            }
            for(u32 i=0;i<expected.size();++i)targets.push_back({i,{float(expected[i].x),float(expected[i].y),float(expected[i].z)}});
            s.check(f.tag.solveWeightsFromTargets(targets,lambda),"Solve accepts reachable targets");
            if(interpolation==MorphInterp::Linear) {
                // Four unit columns per pose: A = (4 + lambda) I.
                s.near("regularized X weight",f.tag.poses[0].weight,25*4/(4+lambda),1e-8);
                s.near("regularized Y weight",f.tag.poses[1].weight,75*4/(4+lambda),1e-8);
            } else s.near("nonlinear inverse pose weight",f.tag.poses[0].weight,25,2e-5);
            CanonicalMesh result;SplineCageData cage;
            s.check(f.evaluate(result,cage),"evaluate solved pose succeeds");
            mpComparePoints(s,"Solve evaluated target residual",f.points(result,cage),expected,2e-6);
            const auto solvedWeights=f.tag.poses;
            s.check(f.tag.solveWeightsFromTargets(targets,lambda),"repeat Solve succeeds");
            bool identical=f.tag.poses.size()==solvedWeights.size();
            for(size_t i=0;identical&&i<solvedWeights.size();++i)identical=exact(f.tag.poses[i].weight,solvedWeights[i].weight);
            s.check(identical,"Solve weights deterministic");
        }
    }

    for(double weight:{.25,.75})if(s.begin("morph","Morph Spline domain parity, endpointDelta=(0,0,1), normalizedWeight="+num(weight),mpMorphSource)) {
        MpMorphFixture polygon(false),spline(true);
        polygon.add("Lift",MorphInterp::Spline,[](Vec3d p){return p+Vec3d{0,0,1};});
        spline.add("Lift",MorphInterp::Spline,[](Vec3d p){return p+Vec3d{0,0,1};});
        polygon.tag.setPoseWeight(0,weight*100);spline.tag.setPoseWeight(0,weight*100);
        CanonicalMesh pm,unused;SplineCageData sc,unusedCage;
        s.check(polygon.evaluate(pm,unusedCage)&&spline.evaluate(unused,sc),"both domain evaluations succeed");
        mpComparePoints(s,"same Spline trajectory across domains",mpPoints(pm),mpPoints(sc),8e-7);
    }
    if(s.begin("morph","Morph zero-weight full cage restoration: edge(0,0,0)->(1,0,0), ha=(.25,.125,0), hb=(-.25,.125,0)", "native/src/scene/morph_physics.cpp: extractPolarRotation3x3/updateSplineHandlesPolar/MorphTag::evaluateSpline")) {
        SplineCageData rest;
        rest.vertices={{"v0",{0,0,0}},{"v1",{1,0,0}}};
        SplineSegment edge;edge.id="e0";edge.a=0;edge.b=1;edge.ha={.25,.125,0};edge.hb={-.25,.125,0};rest.segments.push_back(edge);
        MorphTag tag;tag.captureSplineRest(rest);
        auto posed=rest;posed.vertices[1].pos.y+=.5;
        tag.addPoseFromSpline(posed,"Bend",MorphInterp::Linear);tag.setPoseWeight(0,100);
        auto actual=rest;s.check(tag.evaluateSpline(actual),"nonzero pose evaluation succeeds");
        tag.setPoseWeight(0,0);s.check(tag.evaluateSpline(actual),"zero-weight restoration evaluates");
        s.check(mpExactPoints(mpPoints(actual),mpPoints(rest)),"base control vertices restored exactly");
        s.check(sameCage(actual,rest),"base handles and cage metadata restored exactly",
                "ha="+vec(actual.segments[0].ha)+", hb="+vec(actual.segments[0].hb),
                "ha="+vec(rest.segments[0].ha)+", hb="+vec(rest.segments[0].hb));
    }
}

SplineCageData mpRope(size_t count=9,double spacing=.2) {
    SplineCageData cage;
    SplineSequence sequence;sequence.id="rope";sequence.closed=false;sequence.first=0;
    for(size_t i=0;i<count;++i) {
        cage.vertices.push_back({"v"+std::to_string(i),{double(i)*spacing,2,.03*std::sin(pi*double(i)/double(count-1))}});
        if(i==0)continue;
        SplineSegment edge;edge.id="e"+std::to_string(i-1);edge.a=static_cast<u32>(i-1);edge.b=static_cast<u32>(i);edge.sequence=sequence.id;
        edge.ha=(cage.vertices[i].pos-cage.vertices[i-1].pos)*(1.0/3.0);edge.hb=edge.ha*-1;
        sequence.segments.push_back(static_cast<u32>(cage.segments.size()));cage.segments.push_back(edge);
    }
    cage.sequences.push_back(sequence);cage.nextId=static_cast<u32>(2*count+1);
    return cage;
}
SplineCageData mpPendulum() {
    auto cage=mpRope(2,1.0);
    cage.vertices[0].pos={0,2,0};cage.vertices[1].pos={1,2,0};
    cage.segments[0].ha={1.0/3,0,0};cage.segments[0].hb={-1.0/3,0,0};
    return cage;
}
bool mpResetMatches(const SplinePhysicsTag& tag,const SplineCageData& rest) {
    const auto points=mpPoints(rest);
    if(!tag.initialized||!mpExactPoints(tag.restPos,points)||!mpExactPoints(tag.prevPos,points)||tag.restHandles.size()!=rest.segments.size())return false;
    for(size_t i=0;i<rest.segments.size();++i)if(!exact(tag.restHandles[i].first,rest.segments[i].ha)||!exact(tag.restHandles[i].second,rest.segments[i].hb))return false;
    return true;
}
struct MpTrajectoryMetrics {
    bool calls=true,finiteValues=true,deterministic=true;
    double pinDrift=0,stretch=0,minRatio=INFINITY,maxRatio=0;
    size_t pinFrame=0,pinVertex=0,stretchFrame=0,stretchEdge=0;
    size_t firstCallFrame=0,firstFiniteFrame=0,firstDifferenceFrame=0;
    std::string badValue;
};
void testPhysics(Suite& s) {
    constexpr double dt=1.0/60.0;
    for(double stiffness:{.5,.95,1.0})for(double damping:{.8,.985,1.0})for(double follow:{0.0,.06}) {
        const std::string id="XPBD rope9, x=i*.2,y=2,z=.03*sin(pi*i/8), pins=0/8, masses=.5/1/2, frames=300, dt=1/60, stretch="+num(stiffness)
            +", velocity retention="+num(damping)+", follow="+num(follow)+", bend=.35, iterations=12, gravity=(0,-9.81,0), ground=off";
        if(!s.begin("physics",id,mpPhysicsSource))continue;
        const auto rest=mpRope();auto a=rest,b=rest;
        SplinePhysicsTag ta;ta.enabled=true;ta.gravity={0,-9.81,0};ta.damping=1.0-damping;ta.iterations=12;
        ta.stretchStiff=stiffness;ta.bendStiff=.35;ta.followStiff=follow;ta.hasGroundY=false;
        ta.vertexMasses.resize(rest.vertices.size());
        for(size_t i=0;i<rest.vertices.size();++i)ta.vertexMasses[i]=(i==0||i+1==rest.vertices.size())?0:std::array<double,3>{.5,1,2}[i%3];
        ta.resetFromCage(rest);auto tb=ta;
        s.check(mpResetMatches(ta,rest),"initial state exactly captures rest positions and handles");
        s.check(ta.stretchConstraints.size()==8&&ta.bendConstraints.size()==7,"rope constraint counts",
                "stretch="+std::to_string(ta.stretchConstraints.size())+", bend="+std::to_string(ta.bendConstraints.size()),"8 stretch, 7 second-neighbor bend");
        MpTrajectoryMetrics m;SplineCageData firstFrame;
        for(size_t frame=1;frame<=300;++frame) {
            const bool okA=ta.step(a,dt),okB=tb.step(b,dt);
            if(!(okA&&okB)&&m.calls){m.calls=false;m.firstCallFrame=frame;}
            std::string detail;
            if((!mpFiniteCage(a,&detail)||!mpFiniteCage(b,&detail))&&m.finiteValues){m.finiteValues=false;m.firstFiniteFrame=frame;m.badValue=detail;}
            if((!sameCage(a,b)||!mpExactPoints(ta.prevPos,tb.prevPos))&&m.deterministic){m.deterministic=false;m.firstDifferenceFrame=frame;}
            if(frame==1)firstFrame=a;
            for(size_t i:{size_t(0),size_t(8)}) {
                const double drift=length(a.vertices[i].pos-rest.vertices[i].pos);
                if(!std::isfinite(drift)||drift>m.pinDrift){m.pinDrift=drift;m.pinFrame=frame;m.pinVertex=i;}
            }
            for(size_t i=0;i<rest.segments.size();++i) {
                const auto& edge=rest.segments[i];
                const double l0=length(rest.vertices[edge.b].pos-rest.vertices[edge.a].pos);
                const double ratio=length(a.vertices[edge.b].pos-a.vertices[edge.a].pos)/l0;
                m.minRatio=std::min(m.minRatio,ratio);m.maxRatio=std::max(m.maxRatio,ratio);
                const double stretch=std::abs(ratio-1);
                if(!std::isfinite(stretch)||stretch>m.stretch){m.stretch=stretch;m.stretchFrame=frame;m.stretchEdge=i;}
            }
        }
        s.check(m.calls,"all 600 integration calls succeed","first failure frame="+std::to_string(m.firstCallFrame),"none");
        s.check(m.finiteValues,"all 300 frames have finite positions and handles","first invalid frame="+std::to_string(m.firstFiniteFrame)+", "+m.badValue,"none");
        s.check(m.deterministic,"every frame and previous-state component byte-identical","first difference frame="+std::to_string(m.firstDifferenceFrame),"none");
        s.check(std::isfinite(m.pinDrift)&&m.pinDrift<1e-9,"pinned vertex drift",
                "max="+num(m.pinDrift)+", frame="+std::to_string(m.pinFrame)+", vertex="+std::to_string(m.pinVertex),"<1e-9");
        // Peak relative stretch measured by FrameSplinePhysics.stepNode over the
        // same 300 frames in mm. Columns are velocity retention .8, .985, 1.
        constexpr double reference[3][3][2] = {
            {{.13786715949,.00027992678},{.32664134254,.00039327530},{.36611891886,.00040393359}},
            {{.03277391695,.00013516177},{.06686000202,.00018670285},{.07271452643,.00019161232}},
            {{.00818944889,.00018208711},{.01341328271,.00024897056},{.01401074946,.00025508360}}
        };
        const double peak=reference[stiffness==.5?0:stiffness==.95?1:2][damping==.8?0:damping==.985?1:2][follow>0];
        // PWA samples Float32 positions in mm. Allow for rounding both ends of
        // a 200 mm edge near 2000 mm against native Float64 positions in metres.
        s.check(std::isfinite(m.stretch)&&std::abs(m.stretch-peak)<1e-6,"peak edge stretch matches PWA",
                "max abs(length/rest-1)="+num(m.stretch)+", frame="+std::to_string(m.stretchFrame)+", edge="+std::to_string(m.stretchEdge),num(peak));
        s.check(a.vertices[4].pos.y<rest.vertices[4].pos.y-1e-6,"free vertices respond to gravity",num(a.vertices[4].pos.y),"<1.999999");
        // resetFromCage is a const-input recapture operation. Verify its actual
        // contract using the saved initial cage; visible reset is tested below.
        ta.resetFromCage(rest);
        s.check(mpResetMatches(ta,rest),"resetFromCage(initial) restores exact solver rest and previous state");
        a=rest;s.check(ta.step(a,dt),"replay first step succeeds after reset");
        s.check(sameCage(a,firstFrame),"reset replay matches original first frame byte-for-byte");
    }

    for(double damping:{.8,.985,1.0}) {
        if(!s.begin("physics","XPBD rigid pendulum, rest=(0,2,0)/(1,2,0), pin0, mass1=1, frames=300, dt=1/60, stiffness=1, bend=follow=0, iterations=1, velocity retention="+num(damping)+", ground=off",mpPhysicsSource))continue;
        const auto rest=mpPendulum();auto a=rest,b=rest;
        SplinePhysicsTag ta;ta.enabled=true;ta.vertexMasses={0,1};ta.stretchStiff=1;ta.bendStiff=0;ta.followStiff=0;ta.iterations=1;ta.damping=1.0-damping;ta.hasGroundY=false;
        ta.resetFromCage(rest);auto tb=ta;
        bool ok=true,deterministic=true,finiteValues=true;double radialError=0,pinDrift=0;size_t worstFrame=0;
        for(size_t frame=1;frame<=300;++frame) {
            const bool aa=ta.step(a,dt),bb=tb.step(b,dt);ok=ok&&aa&&bb;
            finiteValues=finiteValues&&mpFiniteCage(a)&&mpFiniteCage(b);
            deterministic=deterministic&&sameCage(a,b);
            pinDrift=std::max(pinDrift,length(a.vertices[0].pos-rest.vertices[0].pos));
            const double error=std::abs(length(a.vertices[1].pos-a.vertices[0].pos)-1);
            if(error>radialError){radialError=error;worstFrame=frame;}
        }
        s.check(ok,"all pendulum steps succeed");s.check(finiteValues,"pendulum positions and handles finite");
        s.check(deterministic,"pendulum trajectory deterministic");
        s.check(pinDrift<1e-9,"pendulum pin fixed",num(pinDrift),"<1e-9");
        s.check(std::isfinite(radialError)&&radialError<=1e-12,"exact rigid distance constraint",
                "max radius error="+num(radialError)+", frame="+std::to_string(worstFrame),"<=1e-12 for radius 1");
    }

    if(s.begin("physics","XPBD analytic freefall, rest=(0,2,0)/(1,2,0), pin0, masses1vs4, frames=300, dt=1/60, gravity=(0,-9.81,0), stretch=bend=follow=0, damping=0, ground=off",mpPhysicsSource)) {
        const auto rest=mpPendulum();auto a=rest,b=rest;
        SplinePhysicsTag ta;ta.enabled=true;ta.vertexMasses={0,1};ta.stretchStiff=0;ta.bendStiff=0;ta.followStiff=0;ta.damping=0;ta.hasGroundY=false;ta.iterations=1;
        ta.resetFromCage(rest);auto tb=ta;tb.vertexMasses[1]=4;
        bool calls=true,finiteValues=true,massIndependent=true;double error=0,pinDrift=0;size_t worstFrame=0;Vec3d actualWorst{},expectedWorst{};
        for(size_t frame=1;frame<=300;++frame) {
            const bool aa=ta.step(a,dt),bb=tb.step(b,dt);calls=calls&&aa&&bb;
            finiteValues=finiteValues&&mpFiniteCage(a)&&mpFiniteCage(b);
            massIndependent=massIndependent&&exact(a.vertices[1].pos,b.vertices[1].pos);
            const double n=double(frame);
            const Vec3d expected=rest.vertices[1].pos+Vec3d{0,-9.81,0}*(dt*dt*n*(n+1)/2);
            const double distance=length(a.vertices[1].pos-expected);
            if(distance>error){error=distance;worstFrame=frame;actualWorst=a.vertices[1].pos;expectedWorst=expected;}
            pinDrift=std::max(pinDrift,length(a.vertices[0].pos-rest.vertices[0].pos));
        }
        s.check(calls,"all freefall steps succeed");s.check(finiteValues,"freefall values finite");
        s.check(massIndependent,"gravity acceleration independent of dynamic mass");
        s.check(pinDrift<1e-9,"freefall pin fixed",num(pinDrift),"<1e-9");
        s.check(std::isfinite(error)&&error<=1e-9,"discrete Verlet analytic trajectory",
                "maxError="+num(error)+", frame="+std::to_string(worstFrame)+", actual="+vec(actualWorst)+", expected="+vec(expectedWorst),"p_n=p0+g*dt^2*n*(n+1)/2; error<=1e-9");
    }

    if(s.begin("physics","physics.reset after 300 pendulum frames, rest=(0,2,0)/(1,2,0), pin0, stiffness=1,bend=follow=0,damping=.985,dt=1/60,ground=off", "native/src/editor/frame_ai_tools.cpp: physics.reset; native/src/scene/morph_physics.cpp: SplinePhysicsTag::resetFromCage")) {
        SceneStore scene;std::vector<CanonicalMesh> meshes;
        const auto rest=mpPendulum();
        EntityCreateDesc desc;desc.name="Reset pendulum";desc.kind=EntityKind::Spline;desc.splineData.cage=rest;
        const EntityId id=scene.createEntity(desc);
        auto& tag=scene.ensurePhysicsTag(id);tag.enabled=true;tag.vertexMasses={0,1};tag.stretchStiff=1;tag.bendStiff=0;tag.followStiff=0;tag.damping=.015;tag.hasGroundY=false;tag.iterations=1;
        tag.resetFromCage(rest);
        auto* data=scene.splineDataMut(id);
        if(s.check(data!=nullptr,"scene owns editable spline cage")) {
            bool stepped=true;for(int frame=0;frame<300;++frame)stepped=tag.step(data->cage,dt)&&stepped;
            s.check(stepped,"300 scene-cage simulation steps succeed");
            const double before=mpWorstDistance(mpPoints(data->cage),mpPoints(rest));
            s.check(before>.1,"fixture is visibly displaced before reset",num(before),">0.1");
            editor::CommandBus bus;editor::registerCoreSceneCommands(bus,scene,nullptr,&meshes);
            const auto result=bus.dispatch("physics.reset",{{"id",id}});
            s.check(result.ok,"actual physics.reset command succeeds",result.message,"success");
            mpComparePoints(s,"physics.reset restores original visible rest vertices",mpPoints(data->cage),mpPoints(rest),1e-12);
            const double stateError=std::max(mpWorstDistance(tag.restPos,mpPoints(rest)),mpWorstDistance(tag.prevPos,mpPoints(rest)));
            s.check(std::isfinite(stateError)&&stateError<=1e-12,"physics.reset retains original rest state",
                    "rest/previous maxError="+num(stateError),"original initial coordinates, maxError<=1e-12");
        }
    }
}
// END MORPH PHYSICS SECTION

} // namespace w2c

int main(int argc,char** argv) {
    w2c::Suite suite;
    std::filesystem::path root="."; std::string section;
    for(int i=1;i<argc;++i){std::string a=argv[i];if(a.starts_with("--section="))section=a.substr(10);else if(a.starts_with("--case="))suite.filter=a.substr(7);else if(a.starts_with("--")){std::cerr<<"Unknown option "<<a<<'\n';return 2;}else root=a;}
    std::cout << "Frame parametric/physics CPU C++23 conformance; repo=" << root.string() << '\n';
    std::cout << "FAIL columns: section, exact case parameters, assertion, measured, expected, source\n";
    const std::vector<std::pair<std::string,std::function<void()>>> runs={
        {"solids",[&]{w2c::testSolids(suite);}}, {"hardware",[&]{w2c::testHardware(suite,root);}},
        {"splines",[&]{w2c::testSplines(suite);}}, {"plants",[&]{w2c::testPlants(suite);}},
        {"morph",[&]{w2c::testMorph(suite);}}, {"physics",[&]{w2c::testPhysics(suite);}}
    };
    bool ran=false;
    for(const auto& [name,run]:runs){if(!section.empty()&&section!=name)continue;ran=true;try{run();}catch(const std::exception& e){suite.filter.clear();suite.begin(name,"unhandled section exception","standalone matrix");suite.check(false,"section completed",e.what(),"all cases completed");}}
    if(!ran){std::cerr<<"Unknown section "<<section<<'\n';return 2;}
    if(suite.stats.empty()){std::cerr<<"No cases matched\n";return 2;}
    return suite.finish();
}
