#include "geometry/ui_paint.hpp"
#include "geometry/ui_lcd.hpp"
#include "geometry/spline_primitives.hpp"

namespace frame::ui {
namespace {
// Scanline coverage with analytic horizontal integration. The subdivision
// tolerance is measured in physical pixels, independently of modeling units.
struct Edge { f32 top, bottom, x, slope; };
struct Coverage {
    std::vector<Edge> edges;
    f32 left=0, right=0, top=0, bottom=0;
    void line(Vec2f a, Vec2f b) {
        if (a.y==b.y) return;
        if (b.y<a.y) std::swap(a,b);
        if (edges.empty()) {
            top=a.y; bottom=b.y; left=right=a.x;
        }
        left=std::min({left,a.x,b.x}); right=std::max({right,a.x,b.x});
        top=std::min(top,a.y); bottom=std::max(bottom,b.y);
        edges.push_back({a.y,b.y,a.x,(b.x-a.x)/(b.y-a.y)});
    }
    void cubic(Vec2f a, Vec2f b, Vec2f c, Vec2f d, unsigned depth=0) {
        // Second differences bound the deviation, including inflections.
        const auto p=a-b*2+c, q=b-c*2+d;
        if (depth>=9 || std::max({std::abs(p.x),std::abs(p.y),std::abs(q.x),std::abs(q.y)})<=.055f) {
            line(a,d);
            return;
        }
        const auto ab=(a+b)*.5f, bc=(b+c)*.5f, cd=(c+d)*.5f;
        const auto u=(ab+bc)*.5f, v=(bc+cd)*.5f, mid=(u+v)*.5f;
        cubic(a,ab,u,mid,depth+1);
        cubic(mid,v,cd,d,depth+1);
    }
    void paint(u8* output, u32 stride, u32 w, u32 h) {
        constexpr int steps=8;
        const f32 x0=std::floor(left)-1, y0=std::floor(top);
        std::sort(edges.begin(),edges.end(),[](auto a, auto b){return a.top<b.top;});
        std::vector<const Edge*> active;
        std::vector<f32> xs, sums(w*3+4);
        size_t first=0;
        for (u32 row=0;row<h;row++,output+=stride) {
            std::fill(sums.begin(),sums.end(),0.f);
            for (int k=0;k<steps;k++) {
                const f32 y=y0+f32(row)+(f32(k)+.5f)/steps;
                while (first<edges.size() && edges[first].top<=y) active.push_back(&edges[first++]);
                xs.clear();
                size_t n=0;
                for (const auto* e:active) if (y<e->bottom) {
                    // Integrate each third of a physical pixel separately.
                    xs.push_back(3*std::clamp(e->x+(y-e->top)*e->slope-x0,0.f,f32(w)));
                    active[n++]=e;
                }
                active.resize(n);
                std::sort(xs.begin(),xs.end());
                for (size_t j=1;j<n;j+=2) {
                    const auto a=xs[j-1], b=xs[j];
                    for (u32 i=u32(a);f32(i)<b;i++)
                        sums[i+2]+=std::min(f32(i+1),b)-std::max(f32(i),a);
                }
            }
            // Each of the three phases has weight 85. A single isolated
            // subpixel therefore gives equal integrated R, G and B energy.
            auto filter=[&](u32 j){
                return lcdFilter(sums[j],sums[j+1],sums[j+2],sums[j+3],sums[j+4])/(255*steps);
            };
            auto coverage=[](f32 v) {
                const f32 a=std::clamp(v,0.f,1.f);
                return u8(255*(a+.38f*a*(1-a))+.5f);
            };
            for (u32 i=0;i<w;i++) {
                const u32 j=3*i;
                const f32 gray=(sums[j+2]+sums[j+3]+sums[j+4])/(3*steps);
                // Preserve hard pixel-aligned edges and temper chromatic
                // fringes on high-contrast strokes.
                for (u32 phase=0;phase<3;phase++)
                    output[4*i+phase]=coverage(.80f*filter(j+phase)+.20f*gray);
                output[4*i+3]=coverage(gray);
            }
        }
    }
};

bool symbol(Coverage& path, u32 cp, f32 width, f32 scale) {
    // Small UI marks outside the authored Text repertoire.
    auto polygon=[&](std::initializer_list<Vec2f> points) {
        auto point=[&](Vec2f p){return Vec2f{std::round(width*.5f)+p.x*scale,p.y*scale};};
        Vec2f a=point(points.end()[-1]);
        for (const auto p:points) {auto b=point(p);path.line(a,b);a=b;}
    };
    switch (cp) {
        case 0x2713: polygon({{-4,-5},{-3,-6},{-1,-3},{3,-9},{4,-8},{-1,-1}});break;
        case 0x2195: polygon({{-3,-8},{0,-11},{3,-8},{.6f,-8},{.6f,-2},{3,-2},{0,1},{-3,-2},{-.6f,-2},{-.6f,-8}});break;
        case 0x2194: polygon({{-4,-5},{-1,-8},{-1,-5.6f},{1,-5.6f},{1,-8},{4,-5},{1,-2},{1,-4.4f},{-1,-4.4f},{-1,-2}});break;
        case 0x2191: polygon({{-3,-7},{0,-10},{3,-7},{.6f,-7},{.6f,0},{-.6f,0},{-.6f,-7}});break;
        case 0x2193: polygon({{-3,-3},{0,0},{3,-3},{.6f,-3},{.6f,-10},{-.6f,-10},{-.6f,-3}});break;
        case 0x2192: polygon({{-4,-5.6f},{1,-5.6f},{1,-8},{4,-5},{1,-2},{1,-4.4f},{-4,-4.4f}});break;
        case 0x2197: polygon({{-4,-2},{1,-7},{-2,-7},{-2,-8},{3,-8},{3,-3},{2,-3},{2,-6},{-3,-1}});break;
        case 0x1d40: polygon({{-3,-11},{3,-11},{3,-10},{.6f,-10},{.6f,-5},{-.6f,-5},{-.6f,-10},{-3,-10}});break;
        case 0x21bb: polygon({{4,-9},{4,-5},{0,-5},{1.6f,-6.6f},{0,-8},{-2,-7},{-3,-5},{-2,-3},{0,-2},{2,-3},{3,-4},{4,-4},{3,-2},{0,-1},{-3,-2},{-4,-5},{-3,-8},{0,-9},{2.5f,-7.5f}});break;
        default:return false;
    }
    return true;
}

} // namespace

void GlyphAtlas::clear() {
    missingSupplement_=false;
    cache_.clear(); pages_.clear(); x_=y_=1; h_=0;
}

GlyphInfo GlyphAtlas::rasterize(u32 cp, FontKind font, u32 px) {
    GlyphInfo g;
    g.advanceX=monoAdvance(cp,px);
    if (cp=='\t' || cp=='\n' || cp=='\r') return g;
    if (!g.advanceX) return {};
    Coverage path;
    const f32 scale=std::round(f32(px)*10/14)*.01f;
    const auto* glyph=spline_font::lookup(cp);
    if (!glyph && spline_font::inSupplement(cp)) missingSupplement_=true;
    if (!glyph && !symbol(path,cp,g.advanceX,f32(px)/14)) glyph=spline_font::lookup('?');
    if (glyph) {
        const auto advance=f32(glyph->advance);
        if (font==FontKind::Sans) g.advanceX=std::round(scale*advance);
        if (glyph->contours.empty()) return g;
        const f32 sx=std::min(scale,g.advanceX/std::max(1.f,advance));
        const f32 baseline=f32(spline_primitives::embeddedFontInfo().baseline);
        const bool hint=!spline_font::wideCell(cp) && px<24;
        auto map=[&](Vec3d p) {
            Vec2f v{g.advanceX*.5f+sx*f32(p.x),scale*(baseline-f32(p.y))};
            if (hint) {
                // Snap near pixel edges without changing the modeling outlines.
                auto snap=[](f32 x){f32 d=std::round(x)-x;return x+d*std::max(0.f,1.f-4.f*d*d);};
                v.x=snap(v.x*3)/3; v.y=snap(v.y);
            }
            return v;
        };
        for (const auto& loop:glyph->contours) {
            for (size_t i=0;i<loop.size();i++) {
                const auto& p=loop[i];
                const auto& end=loop[(i+1)%loop.size()].point;
                auto a=map(p.point), b=map(end);
                if (p.ha.x==0 && p.ha.y==0 && p.hb.x==0 && p.hb.y==0) path.line(a,b);
                else path.cubic(a,map(p.point+p.ha),map(end+p.hb),b);
            }
        }
    }
    if (path.edges.empty()) return g;
    const u32 w=u32(std::ceil(path.right)-std::floor(path.left))+2;
    const u32 h=u32(std::ceil(path.bottom)-std::floor(path.top));
    if (!w || !h || w+2>kAtlasSize || h+2>kAtlasSize) return g;
    if (x_+w+1>kAtlasSize) { x_=1; y_+=h_+2; h_=0; }
    if (pages_.empty() || y_+h+1>kAtlasSize) {
        pages_.emplace_back().pixels.resize(kAtlasSize*kAtlasSize*kChannels);
        x_=y_=1; h_=0;
    }
    auto& page=pages_.back();
    path.paint(&page.pixels[(y_*kAtlasSize+x_)*kChannels],kAtlasSize*kChannels,w,h);
    page.x0=std::min(page.x0,x_);page.x1=std::max(page.x1,x_+w);
    page.y0=std::min(page.y0,y_);page.y1=std::max(page.y1,y_+h);
    constexpr f32 inv=1.f/kAtlasSize;
    g.page=u32(pages_.size()-1);
    g.u0=f32(x_)*inv; g.u1=f32(x_+w)*inv;
    g.v0=f32(y_)*inv; g.v1=f32(y_+h)*inv;
    g.bearingX=std::floor(path.left)-1; g.bearingY=std::floor(path.top);
    g.widthPx=f32(w);g.heightPx=f32(h);
    x_+=w+2; h_=std::max(h_,h);
    return g;
}

const GlyphInfo& GlyphAtlas::getGlyph(u32 cp, FontKind font, u32 px) {
    px=std::clamp(px,8u,72u);
    if(cp>0x10ffff) cp=0xfffd;
    const u32 key=cp | (px<<21) | (u32(font)<<28);
    auto [it,inserted]=cache_.try_emplace(key);
    if (inserted) it->second=rasterize(cp,font,px);
    return it->second;
}

Vec2f GlyphAtlas::measureUtf8(std::string_view s, FontKind font, f32 size) {
    const auto px=pixelSize(size);
    f32 width=0;
    for (size_t i=0;i<s.size();) {
        const auto cp=nextUtf8(s,i);
        if (!cp) break;
        width+=font==FontKind::Mono ? monoAdvance(cp,px) : getGlyph(cp,font,px).advanceX;
    }
    return {width,lineHeightPx(f32(px))};
}
} // namespace frame::ui
