// Offline only. Keep authored corners and shared knots. Approximate smooth
// runs with tangent-constrained cubics, then certify the quantized result.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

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

bool verify(const Cubic* src,int n,Cubic fit,double limit,double& bound) {
    if (fit.a!=src[0].a || fit.d!=src[n-1].d) return false;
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

// Check decoded bytes against the exact input. Reconstruct runs from their
// endpoints, without using the optimizer's plan or a stored error estimate.
FONT_EXPORT int checkContour(const Cubic* src,int n,const Cubic* packed,int m,
                             double limit,double* maxError) {
    if (m<2 || m>n) return 0;
    for (int i=0;i<n;i++) {
        if (src[i].a!=packed[0].a) continue;
        int visited=0;
        double bound=0;
        bool valid=true;
        for (int j=0;j<m && valid;j++) {
            const auto& arc=packed[j];
            if (visited>=n || src[(visited+i)%n].a!=arc.a) {valid=false;break;}
            if (src[(visited+i)%n]==arc) {visited++;continue;}
            std::vector<Cubic> run;
            do {
                run.push_back(src[(visited+i)%n]);
                visited++;
            } while (visited<n && run.back().d!=arc.d);
            if (run.size()<2 || !verify(run.data(),static_cast<int>(run.size()),arc,limit,bound))
                valid=false;
        }
        if (valid && visited==n) {
            *maxError=std::max(*maxError,bound);
            return 1;
        }
    }
    return 0;
}
