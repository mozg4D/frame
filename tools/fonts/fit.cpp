// Offline only. Keep authored corners and shared knots. Approximate smooth
// runs with tangent-constrained cubics, then certify the quantized result.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>
#include "../../native/src/geometry/spline_font_pack.hpp"

namespace {
struct P {
    double x, y;
    bool operator==(const P&) const = default;
    P operator+(P b) const { return {x+b.x, y+b.y}; }
    P operator-(P b) const { return {x-b.x, y-b.y}; }
    P operator*(double k) const { return {x*k, y*k}; }
};
double dot(P a, P b) { return a.x*b.x + a.y*b.y; }
double norm(P a) { return std::sqrt(dot(a,a)); }
P unit(P a) { double n=norm(a); return n ? a*(1/n) : P{}; }
P mix(P a,P b,double t) { return a+(b-a)*t; }
P quantize(P p) { return {std::round(p.x),std::round(p.y)}; }

struct Cubic {
    P a,b,c,d;
    bool operator==(const Cubic&) const = default;
    bool line() const { return a==b && c==d; }
    P tangent(double t) const {
        return mix(mix(b-a,c-b,t),mix(c-b,d-c,t),t)*3;
    }
    P value(double t) const {
        return mix(mix(mix(a,b,t),mix(b,c,t),t),mix(mix(b,c,t),mix(c,d,t),t),t);
    }
    std::pair<Cubic,Cubic> split(double t) const {
        P u=mix(a,b,t), v=mix(b,c,t), w=mix(c,d,t);
        P x=mix(u,v,t), y=mix(v,w,t), p=mix(x,y,t);
        return {{a,u,x,p},{p,y,w,d}};
    }
    double nearest(P p,double t) const {
        for (int i=0;i<5;i++) {
            P diff=value(t)-p, v=tangent(t);
            double den=dot(v,v);
            if (!den) break;
            double next=std::clamp(t-dot(diff,v)/den,0.,1.);
            if (std::abs(next-t)<1e-10) return next;
            t=next;
        }
        return t;
    }
};

// The difference under each local linear change of parameter is itself a
// Bezier curve. Its entire image is in the convex hull of these four deltas.
// Subdivide BOTH arcs at corresponding points until proven, else reject.
bool certify(Cubic s,Cubic f,double limit,double& bound,int depth=0) {
    double edge=std::max(norm(s.a-f.a),norm(s.d-f.d));
    if (edge>limit) return false;
    double hull=std::max({edge,norm(s.b-f.b),norm(s.c-f.c)});
    if (hull<=limit) {
        bound=std::max(bound,hull);
        return true;
    }
    if (depth==10) return false;
    auto [l,r]=s.split(0.5);
    double t=f.nearest(l.d,0.5);
    if (t<=0 || t>=1) return false;
    auto [u,v]=f.split(t);
    return certify(l,u,limit,bound,depth+1) && certify(r,v,limit,bound,depth+1);
}

bool verify(const Cubic* src,int n,Cubic fit,double limit,double& bound,bool fixed=true) {
    if (fixed && (fit.a!=src[0].a || fit.d!=src[n-1].d)) return false;
    for (int i=0;i<n-1;i++) {
        double t=fit.nearest(src[i].d,1./(n-i));
        if (t<=0 || t>=1) return false;
        auto [a,b]=fit.split(t);
        if (!certify(src[i],a,limit,bound)) return false;
        fit=b;
    }
    return certify(src[n-1],fit,limit,bound);
}

struct Option {
    Cubic arc;
    int spans;
    double bound;
};
struct Sample { P p; double t; };

bool fit(const Cubic* src,int n,double limit,Option& result) {
    P a=src[0].a, d=src[n-1].d, left=unit(src[0].b-a), right=unit(src[n-1].c-d);
    P chord=d-a;
    if (dot(left,chord)<=0 || dot(right,chord)>=0) return false;

    std::vector<Sample> samples;
    samples.reserve(4*n);
    P prev=a;
    double length=0;
    for (int i=0;i<n;i++) {
        for (int j=1;j<=4;j++) {
            P p=src[i].value(j*0.25);
            length+=norm(p-prev);
            samples.push_back({p,length});
            prev=p;
        }
    }
    samples.pop_back();
    for (auto& s:samples) s.t/=length;
    Cubic trial{};
    for (int pass=0;pass<7;pass++) {
        // Initial chord-length least squares, then refine in the normal
        // direction so parameterization alone cannot force an extra node.
        double uu=0,uv=0,vv=0,ux=0,vx=0;
        for (auto& s:samples) {
            double t=s.t, h=1-t;
            P u=left*(3*h*h*t), v=right*(3*h*t*t);
            P residual=s.p-mix(a,d,t*t*(3-2*t));
            if (pass>=2) {
                P dir=unit(trial.tangent(t));
                u=u-dir*dot(u,dir);
                v=v-dir*dot(v,dir);
            }
            uu+=dot(u,u); uv+=dot(u,v); vv+=dot(v,v);
            ux+=dot(u,residual); vx+=dot(v,residual);
        }
        double det=uu*vv-uv*uv;
        if (det<1e-14) break;
        double l=(ux*vv-vx*uv)/det, r=(vx*uu-ux*uv)/det;
        if (l<=0 || r<=0 || l>length || r>length) return false;
        trial={a,a+left*l,d+right*r,d};
        Cubic snapped{a,quantize(trial.b),quantize(trial.c),d};
        // Strictly monotone chord projection excludes loops on a merged arc.
        double x=dot(snapped.b-a,chord), y=dot(snapped.c-snapped.b,chord);
        double z=dot(d-snapped.c,chord);
        double bound=0;
        if (x>0 && z>0 && (y>=0 || y*y<x*z) && verify(src,n,snapped,limit,bound)) {
            result={snapped,n,bound};
            return true;
        }
        for (auto& s:samples) s.t=trial.nearest(s.p,s.t);
    }
    return false;
}

// A new arc must not intersect another stroke, even if both fit individually.
// At a common endpoint, a separating line through the joint is sufficient.
bool separate(Cubic a,Cubic b,int depth=0) {
    P p[4]{a.a,a.b,a.c,a.d}, q[4]{b.a,b.b,b.c,b.d};
    double maxA=0,maxB=0;
    for (P axis:{P{1,0},P{0,1}}) {
        double lo=dot(p[0],axis),hi=lo, l=dot(q[0],axis), h=l;
        for (int i=1;i<4;i++) {
            lo=std::min(lo,dot(p[i],axis)); hi=std::max(hi,dot(p[i],axis));
            l=std::min(l,dot(q[i],axis)); h=std::max(h,dot(q[i],axis));
        }
        if (lo>h || l>hi) return true;
        maxA=std::max(maxA,hi-lo); maxB=std::max(maxB,h-l);
    }
    if (a.a==b.a || a.a==b.d || a.d==b.a || a.d==b.d) {
        P knot=(a.a==b.a || a.a==b.d) ? a.a : a.d;
        P axis=unit((a.a==knot?a.d:a.a)-knot)-unit((b.a==knot?b.d:b.a)-knot);
        bool ok=true;
        for (P v:p) if (v!=knot && dot(v-knot,axis)<=0) ok=false;
        for (P v:q) if (v!=knot && dot(v-knot,axis)>=0) ok=false;
        if (ok) return true;
    }
    if (depth>=40) return false;
    if (maxA<maxB) std::swap(a,b);
    auto [l,r]=a.split(0.5);
    return separate(l,b,depth+1) && separate(r,b,depth+1);
}

struct Plan {
    std::vector<Option> arcs;
    double cost=std::numeric_limits<double>::infinity();
};

Plan simplify(const Cubic* src,int n,const Cubic* all,int total,double limit) {
    std::vector<bool> stop(n);
    int first=-1;
    for (int i=0;i<n;i++) {
        auto& a=src[(i+n-1)%n];
        auto& b=src[i];
        P in=unit(a.d-a.c),out=unit(b.b-b.a);
        if (a.line() || b.line() || dot(in,out)<0.9902680687415704) stop[i]=true; // 8 degrees
        for (int j=0;!stop[i] && j<total;j++)
            if (&b!=&all[j] && b.a==all[j].a) stop[i]=true;
        if (stop[i]) first=i;
    }
    std::vector<Cubic> doubled(src,src+n);
    doubled.insert(doubled.end(),src,src+n);
    std::vector<std::vector<Option>> choices(n);
    for (int i=0;i<n;i++) {
        choices[i].push_back({src[i],1,0});
        for (int k=2;k<n;k++) {
            if (stop[(i+k-1)%n]) break;
            Option option;
            if (fit(doubled.data()+i,k,limit,option)) choices[i].push_back(option);
        }
    }
    // Cycles with no required corner have no privileged start. Optimize
    // across the seam, minimizing segment count before geometric error.
    Plan best;
    // A pair of distinct arcs can close a loop. No extra split is needed.
    struct State {
        double cost=std::numeric_limits<double>::infinity();
        Option prev{};
        int before=0;
    };
    for (int root=first<0?0:first;root<(first<0?n:first+1);root++) {
        std::vector<std::array<State,3>> dp(n+1);
        dp[0][0].cost=0;
        for (int i=0;i<n;i++) {
            for (const auto& opt:choices[(root+i)%n]) {
                int end=i+opt.spans;
                if (end>n) break;
                double err=opt.bound/limit;
                for (int k=0;k<=2;k++) {
                    double cost=dp[i][k].cost+1+err*err/(n+1);
                    auto& next=dp[end][std::min(k+1,2)];
                    if (cost<next.cost) next={cost,opt,k};
                }
            }
        }
        if (dp[n][2].cost>=best.cost) continue;
        std::vector<Option> path;
        for (int at=n,k=2;at>0;) {
            const auto& state=dp[at][k];
            path.push_back(state.prev);
            at-=state.prev.spans;
            k=state.before;
        }
        std::reverse(path.begin(),path.end());
        best={std::move(path),dp[n][2].cost};
    }
    if (best.arcs.empty()) for (int i=0;i<n;i++) best.arcs.push_back({src[i],1,0});
    return best;
}
} // namespace

#ifdef _WIN32
#define FONT_EXPORT extern "C" __declspec(dllexport)
#else
#define FONT_EXPORT extern "C"
#endif

// All arguments are borrowed from the offline Python packer. One record
// per input span is sufficient for the result, even on a full fallback.
static_assert(sizeof(Cubic)==sizeof(double)*8);
FONT_EXPORT int fitGlyph(const Cubic* src,int* counts,int paths,double tolerance,
                         Cubic* dst,double* maxError) {
    int total=0;
    for (int i=0;i<paths;i++) total+=counts[i];
    std::vector<Option> output;
    std::vector<int> sizes;
    int start=0;
    for (int i=0;i<paths;i++) {
        auto plan=simplify(src+start,counts[i],src,total,tolerance);
        output.insert(output.end(),plan.arcs.begin(),plan.arcs.end());
        sizes.push_back(static_cast<int>(plan.arcs.size()));
        start+=counts[i];
    }
    for (const auto& a:output) {
        if (a.spans==1) continue;
        for (const auto& b:output)
            if (&a!=&b && !separate(a.arc,b.arc)) return 0;
    }
    for (size_t i=0;i<output.size();i++) {
        dst[i]=output[i].arc;
        *maxError=std::max(*maxError,output[i].bound);
    }
    std::copy(sizes.begin(),sizes.end(),counts);
    return 1;
}

// Allow an existing T junction on an unchanged line. The retained endpoint
// must lie on the line and the rest of the curve must stay on one side.
bool oldContact(Cubic curve,Cubic edge,unsigned char flag) {
    if (!edge.line()) return false;
    P d=edge.d-edge.a;
    P normal{-d.y,d.x};
    double b=dot(curve.b-edge.a,normal),c=dot(curve.c-edge.a,normal);
    if (b*c<=0) return false;
    double a=dot(curve.a-edge.a,normal),e=dot(curve.d-edge.a,normal);
    return ((flag&2) && !a && e*b>0) || ((flag&4) && !e && a*b>0);
}

// The packer marks spans changed by a short-edge collapse or a knot move.
// Check every such span against all other contours, including holes.
FONT_EXPORT int checkSpacing(const Cubic* data,int n,const unsigned char* changed) {
    for (int i=0;i<n;i++) if (changed[i]) {
        for (int j=0;j<n;j++) {
            if (i==j || (!changed[j] && oldContact(data[i],data[j],changed[i]))) continue;
            if (!separate(data[i],data[j])) return 0;
        }
    }
    return 1;
}

namespace {
namespace fp = frame::font_pack;
using Buffer = std::vector<unsigned char>;

void put(Buffer& b, unsigned n) {
    while (n>=128) {b.push_back((n&127u)|128u);n>>=7;}
    b.push_back(n);
}
void putDelta(Buffer& b,int n) {
    put(b,n>=0?2*n:-2*n-1);
}

P incoming(const Cubic& c) {
    for (auto d:{c.c,c.b,c.a}) if (d!=c.d) return c.d-d;
    return {};
}
P outgoing(const Cubic& c) {
    for (auto d:{c.b,c.c,c.d}) if (d!=c.a) return d-c.a;
    return {};
}
double cross(P a,P b) {return a.x*b.y-a.y*b.x;}
bool smooth(P a,P b) {
    return dot(a,b)>0 && std::abs(cross(a,b))<=1e-4*norm(a)*norm(b);
}

// A font already rounded on its source grid can have a slight kink
// between otherwise tangent spans. Never soften line/line corners.
// A candidate must still pass the full error and separation tests.
bool canAlign(P a,P b,const Cubic& left,const Cubic& right) {
    if (dot(a,b)<0.9993908270190958*norm(a)*norm(b)) return false; // 2 degrees
    bool in=left.c!=left.d, out=right.b!=right.a;
    return (in || out) && (in || left.line()) && (out || right.line());
}

// Align cyclic source and simplified contours by surviving anchors. A
// repeated contact may occur twice, so check the entire ordered cycle.
struct Run { int first, size; };
P snap(P p,double step) {
    return quantize(p*(1./step))*step;
}
struct Source {
    std::vector<Cubic> spans;
    std::vector<Run> runs;

    bool align(const Cubic* src,int n,const Cubic* result,int m,double step=1) {
        if (m<2 || m>n) return false;
        spans.assign(src,src+n);
        spans.insert(spans.end(),src,src+n);
        for (int first=0;first<n;first++) {
            if (snap(src[first].a,step)!=result[0].a) continue;
            runs.clear();
            int at=first;
            for (int i=0;i<m && at<n+first;i++) {
                if (result[i].a!=snap(spans[at].a,step)) break;
                int begin=at;
                do {at++;} while (at<first+n && snap(spans[at-1].d,step)!=result[i].d);
                if (snap(spans[at-1].d,step)!=result[i].d) break;
                runs.push_back({begin,at-begin});
            }
            if (at==n+first && int(runs.size())==m) return true;
        }
        return false;
    }
    std::pair<P,P> directions(int i) const {
        int j=runs[i].first;
        return {incoming(spans[j?j-1:spans.size()-1]),outgoing(spans[j])};
    }
};

void putAngle(Buffer& bytes,P p,unsigned bits) {
    const unsigned turns=1u<<bits;
    unsigned k=static_cast<unsigned>(std::llround(std::atan2(p.y,p.x)*(turns/6.2831853071795864769)))&(turns-1);
    for (unsigned i=0;i<bits;i+=8) bytes.push_back(k>>i);
}

// The decision to share a direction belongs to the original joint, before
// either adjacent curve was fitted or its controls rounded to a grid.
void encode(Buffer& b,const Source& ref,const Cubic* curves,int n,int quality,int grid,int face,bool align) {
    put(b,(n<<4)|(quality<<2)|grid);
    const auto tags=b.size();
    b.resize(tags+n);
    P p{},origin{};
    for (int i=0;i<n;i++) {
        const auto step=int(fp::stepFor(face,grid));
        const auto knot=snap(curves[i].a,step);
        const auto d=knot-p;
        if (!i) origin=knot;
        if (i && d.x && knot.x==origin.x) b[tags+i]|=32;
        else if (!i||d.x) {b[tags+i]|=8;putDelta(b,int(d.x)/step);}
        if (i && d.y && knot.y==origin.y) b[tags+i]|=64;
        else if (!i||d.y) {b[tags+i]|=16;putDelta(b,int(d.y)/step);}
        p=knot;
    }
    const auto bits=fp::angleBits[quality];
    auto putLength=[&](P v){
        put(b,std::max(1l,std::lround(norm(v)/fp::lengthUnit(quality,grid,face))));
    };
    for (int i=0;i<n;i++) {
        const auto& left=curves[(i+n-1)%n];
        const auto& right=curves[i];
        P a=left.d-left.c, d=right.b-right.a;
        bool in=a!=P{}, out=d!=P{};
        if (!in && !out) continue;
        const auto [u,v]=ref.directions(i);
        bool g1=(align || smooth(u,v)) && canAlign(u,v,left,right);
        b[tags+i]|=(in?1:0)|(out?2:0)|(g1?4:0);
        if (in) putLength(a);
        if (out) putLength(d);
        if (g1) {
            if (in && out) putAngle(b,unit(u)*norm(a)+unit(v)*norm(d),bits);
        } else {
            bool reversed=cross(u,v)*cross(incoming(left),outgoing(right))<=0 && dot(u,v)>0;
            if (in) putAngle(b,reversed?u:a,bits);
            if (out) putAngle(b,reversed?v:d,bits);
        }
    }
}

std::vector<Cubic> absolute(std::span<const fp::Edge> loop) {
    std::vector<Cubic> result;
    result.reserve(loop.size());
    for (size_t i=0;i<loop.size();i++) {
        const auto& e=loop[i];
        auto end=loop[(i+1)%loop.size()].p;
        P a{e.p.x,e.p.y}, d{end.x,end.y};
        result.push_back({a,a+P{e.ha.x,e.ha.y},d+P{e.hb.x,e.hb.y},d});
    }
    return result;
}

bool proof(const Source& ref,const Cubic* output,int m,double limit,double& bound) {
    for (int i=0;i<m;i++) {
        const auto& c=output[i];
        const auto [at,count]=ref.runs[i];
        const auto* src=&ref.spans[at];
        if (count!=1 || *src!=c) {
            if (!verify(src,count,c,limit,bound,false)) return false;
        }
        const auto [a,b]=ref.directions(i);
        P u=incoming(output[(i+m-1)%m]), v=outgoing(c);
        if (smooth(a,b) || (smooth(u,v) && canAlign(a,b,output[(i+m-1)%m],c))) {
            if (dot(u,v)<=0 || std::abs(cross(unit(u),unit(v)))>1e-10) return false;
        } else {
            if (smooth(u,v)) return false;
            // Keep small, deliberate turns on their original side.
            if (dot(a,b)>0 && cross(a,b)*cross(u,v)<=0) return false;
        }
    }
    return true;
}

bool accurate(const Cubic* input,const Cubic* output,int n,double height) {
    for (int i=0;i<n;i++) {
        const auto& a=input[i];
        const auto& b=output[i];
        if (norm(b.d-b.a)*100<height) return false;
        if (dot(a.b-a.a,a.d-a.a)>0 && dot(b.b-b.a,b.d-b.a)<=0) return false;
        if (dot(a.c-a.d,a.a-a.d)>0 && dot(b.c-b.d,b.a-b.d)<=0) return false;
    }
    return true;
}
struct Box {
    double l,r,b,t;
    explicit Box(const Cubic& c):l(c.a.x),r(l),b(c.a.y),t(b) {
        for(auto p:{c.b,c.c,c.d}) {
            l=std::min(l,p.x); r=std::max(r,p.x);
            b=std::min(b,p.y); t=std::max(t,p.y);
        }
    }
    bool touches(const Box& q) const {return l<=q.r && r>=q.l && b<=q.t && t>=q.b;}
};

bool consistent(const Cubic* old,const std::vector<Cubic>& now) {
    std::vector<Box> boxes;
    boxes.reserve(now.size());
    for (const auto& e:now) boxes.emplace_back(e);
    for (size_t i=0;i<now.size();i++) for (size_t j=0;j<i;j++) {
        const auto& a=now[i];
        const auto& b=now[j];
        if ((a.a==b.a)!=(old[i].a==old[j].a)) return false;
        if (!boxes[i].touches(boxes[j]) || (old[i]==a && old[j]==b)) continue;
        if (!separate(a,b) && separate(old[i],old[j])) return false;
    }
    return true;
}

bool attempt(Buffer& out,const Cubic* src,const int* counts,const Cubic* fitted,
             const int* sizes,int paths,double height,double limit,int maxGrid,int minQ,bool align) {
    const auto* original=fitted;
    int face=height==fp::height[0]*32?0:height==fp::height[1]*32?1:2;
    std::vector<Cubic> result;
    out.clear();
    for (int j=0;j<paths;j++) {
        const int n=counts[j], m=sizes[j];
        Source ref;
        if (!ref.align(src,n,fitted,m)) return false;
        int mask=0;
        for (int i=0;i<m;i++) mask|=int(fitted[i].a.x)|int(fitted[i].a.y);
        const auto start=out.size();
        bool ok=false;
        for (int g=maxGrid;g>=0 && !ok;g--) {
            // Preserve all surviving Droid knots, including half steps on
            // the 0.1-unit lattice. Handles still use their own precision.
            if (face==0 && g==2 && (mask&63)) continue;
            const int grid=(!g && (mask&31))?3:g;
            for (int q=minQ;q<(g?1:4);q++) {
                out.resize(start);
                encode(out,ref,fitted,m,q,grid,face,align);
                fp::Reader r{fp::Bytes(out).subspan(start)};
                std::vector<fp::Edge> loop;
                if (!fp::readLoop(r,loop,face)) continue;
                auto decoded=absolute(loop);
                double bound=0;
                if (!accurate(fitted,decoded.data(),m,height) ||
                    !proof(ref,decoded.data(),m,limit,bound)) continue;
                result.insert(result.end(),decoded.begin(),decoded.end());
                ok=true;
                break;
            }
        }
        if (!ok) return false;
        src+=n;
        fitted+=m;
    }
    return consistent(original,result);
}
} // namespace

// Both the builder and verifier pass through the candidate C++ reader.
FONT_EXPORT int encodePolar(const Cubic* src,const int* counts,const Cubic* fitted,
                            const int* sizes,int paths,double height,double limit,
                            unsigned char* dest,int capacity) {
    Buffer out;
    for (bool align:{true,false}) for (int trial=2;trial>=-3;trial--) {
        if (!attempt(out,src,counts,fitted,sizes,paths,height,limit,std::max(0,trial),std::max(0,-trial),align)) continue;
        if (out.size()>size_t(capacity)) return -3;
        if (!out.empty()) std::copy(out.begin(),out.end(),dest);
        return static_cast<int>(out.size());
    }
    return -1;
}

FONT_EXPORT int auditPolar(const unsigned char* data,int length,const Cubic* src,
                           const int* counts,int paths,double limit,double* bound,
                           Cubic* dst,int* sizes,int* stats) {
    fp::Glyph decoded;
    if (!fp::decode({data,size_t(length)},decoded) || int(decoded.ends.size())!=paths) return -1;
    stats[0]=decoded.face;
    stats[1]=decoded.advance;
    size_t start=0;
    for (int j=0;j<paths;j++) {
        const int n=counts[j], m=int(decoded.ends[j]-start);
        auto loop=absolute(std::span(decoded.edges).subspan(start,m));
        Source ref;
        if (!(ref.align(src,n,loop.data(),m) || ref.align(src,n,loop.data(),m,fp::stepFor(decoded.face,1))
              || ref.align(src,n,loop.data(),m,fp::stepFor(decoded.face,2))) ||
              !proof(ref,loop.data(),m,limit,*bound)) return -10-j;
        for (int i=0;i<m;i++) {
            auto [a,b]=ref.directions(i);
            if (smooth(a,b)) stats[2]++;
            else if (smooth(incoming(loop[(i+m-1)%m]),outgoing(loop[i]))) stats[4]++;
            else stats[3]++;
        }
        std::copy(loop.begin(),loop.end(),dst+start);
        sizes[j]=m;
        start+=m;
        src+=n;
    }
    return int(start);
}
