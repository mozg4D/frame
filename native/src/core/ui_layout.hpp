#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frame::ui {

enum class FlexDir : u8 { Row, Column };
enum class Align   : u8 { Stretch, Start, Center, End };
enum class Justify : u8 { Start, Center, End, SpaceBetween };

struct LayoutStyle {
    FlexDir dir     = FlexDir::Column;
    Align   align   = Align::Stretch;
    Justify justify = Justify::Start;
    bool    wrap    = false;

    f32     widthDip     = -1.0f; // <0 = auto
    f32     heightDip    = -1.0f;
    f32     minWidthDip  = -1.0f;
    f32     minHeightDip = -1.0f;
    f32     widthPct     = -1.0f;
    f32     heightPct    = -1.0f;
    f32     flexBasisDip = -1.0f; // >=0 sets the initial main size, zero for equal columns
    f32     flexGrow     = 0.0f;
    f32     flexShrink   = 1.0f;
    f32     padX         = 0.0f;
    f32     padY         = 0.0f;
    f32     padLeft      = -1.0f;
    f32     padRight     = -1.0f;
    f32     padTop       = -1.0f;
    f32     padBottom    = -1.0f;
    f32     gap          = 0.0f;
    f32     posLeftDip   = -1.0f; // >=0 enables absolute positioning
    f32     posTopDip    = -1.0f;
    f32     posRightDip  = -1.0f;
    f32     posBottomDip = -1.0f;
    f32     marginLeft   = 0.0f;
    f32     marginRight  = 0.0f;
    f32     marginTop    = 0.0f;
    f32     marginBottom = 0.0f;

    bool clipChildren = false;
    f32 scrollOffsetYDip = 0;
};

struct PixelRect {
    f32 x = 0, y = 0, z = 0, w = 0;
    bool contains(f32 px, f32 py) const {
        return px >= x && px < z && py >= y && py < w;
    }
    PixelRect intersect(PixelRect r) const {
        return {std::max(x,r.x), std::max(y,r.y), std::min(z,r.z), std::min(w,r.w)};
    }
};

// Leave room for the three controls, a name and a complete tag.
inline f32 browserIndent(f32 width, u32 depth) {
    return std::min(f32(depth)*14,std::max(0.f,width-48-56-17));
}
struct BrowserColumns {
    f32 nameWidth, tagWidth, namePan, tagPan, nameNeed, indent;
    f32 firstTag(f32 width) const { return width-32-tagWidth+tagPan+1; }
};

// Values are in logical pixels. Tags remain right-aligned until explicitly
// panned. The first and last visible chip may be clipped independently.
inline BrowserColumns browserColumns(f32 width, u32 depth, f32 nameNeed, u32 tags,
                                     f32 namePan=0, f32 tagPan=-1.e30f) {
    const f32 indent=browserIndent(width,depth);
    const f32 space=std::max(0.f,width-indent-48);
    const f32 tagNeed=f32(tags)*17;
    const f32 tagWidth=std::max(0.f,std::min(tagNeed,space-std::min(nameNeed,std::max(56.f,space*.4f))));
    const f32 nameWidth=std::max(0.f,space-tagWidth);
    return {nameWidth,tagWidth,std::clamp(namePan,std::min(0.f,nameWidth-nameNeed),0.f),
            std::clamp(tagPan,std::min(0.f,tagWidth-tagNeed),0.f),nameNeed,indent};
}

struct SidebarLimits {
    f32 manager, minimum, maximum;
    f32 tree(f32 wanted) const { return std::clamp(wanted,minimum,maximum); }
};

// The preferred split survives a temporarily smaller window. Hosts supply
// the actual height reserved for tools, including any platform controls.
inline SidebarLimits sidebarLimits(f32 height, f32 tools, f32 managerMin=100) {
    const f32 available=std::max(48.f,height-tools);
    const f32 manager=std::clamp(available-40.f,24.f,std::max(24.f,managerMin));
    const f32 minimum=std::clamp(available-manager,24.f,40.f);
    return {manager,minimum,std::max(minimum,available-manager)};
}

// Both renderers consume the same pixel edges and the same scissored targets.
// Nodes are appended in paint order. Sibling links and scratch sizes live
// in one retained buffer. No individual widget owns a layout allocation.
class Layout {
    struct Axis {
        f32 size, minimum, pct, pad0, pad1, offset0, offset1, before, after;
        f32 natural = 0;
        f32 padding() const { return pad0 + pad1; }
        f32 margin() const { return before + after; }
        f32 extent() const { return natural + margin(); }
        bool automatic() const { return size < 0 && pct < 0; }
    };
    struct Item {
        Axis a[2]{};
        f32 gap, basis, grow, shrink, scroll;
        Align align;
        Justify justify;
        unsigned main;
        bool wrap, absolute, clip;
        u32 first=kInvalidU32, last=kInvalidU32, next=kInvalidU32;
        f32 resolved = 0;
        bool frozen = false;
        PixelRect rect{}, scissor{};
    };
    struct Line {
        u32 end;
        f32 length=0, breadth=0;
        u32 count=0;
    };
    std::vector<Item> items_;
    f32 scale_=1;
    static constexpr u32 none=kInvalidU32;

    u32 nextFlow(u32 i) const {
        while (i!=none && items_[i].absolute) i=items_[i].next;
        return i;
    }

    // The same line partition is used for intrinsic height and placement.
    Line line(const Item& parent, u32 first, f32 available) const {
        Line r{first};
        const unsigned m=parent.main;
        while (r.end!=none) {
            const auto& c=items_[r.end];
            const f32 end=r.length+(r.count?parent.gap:0)+c.a[m].extent();
            if (r.count && parent.wrap && available>=0 && end>available) break;
            r.length=end;
            r.breadth=std::max(r.breadth,c.a[1-m].extent());
            ++r.count;
            r.end=nextFlow(c.next);
        }
        return r;
    }

    void measure(u32 i, f32 width, f32 height, unsigned stretch, unsigned main) {
        auto& n=items_[i];
        f32 available[]={width,height};
        f32 fixed[2];
        for (unsigned k=0;k!=2;k++) {
            const auto& a=n.a[k];
            f32 v=a.size;
            if (a.pct>=0 && available[k]>=0) v=available[k]*a.pct*0.01f;
            if (!n.absolute && k==main && n.basis>=0) v=n.basis;
            if (v<0 && available[k]>=0) {
                if (n.absolute && a.offset0>=0 && a.offset1>=0)
                    v=std::max(0.f,available[k]-a.offset0-a.offset1-a.margin());
                else if (!n.absolute && k==stretch)
                    v=std::max(0.f,available[k]-a.margin());
            }
            if (v>=0) v=std::max(v,a.minimum);
            fixed[k]=v;
            if (v>=0) available[k]=std::max(0.f,v-a.padding());
            else if (available[k]>=0) available[k]=std::max(0.f,available[k]-a.margin()-a.padding());
        }
        const unsigned m=n.main, c=1-m;
        const unsigned growCross=n.align==Align::Stretch && fixed[c]>=0 && !n.wrap ? c : 2;
        for (u32 j=n.first;j!=none;j=items_[j].next) {
            const bool abs=items_[j].absolute;
            measure(j,abs?fixed[0]:available[0],abs?fixed[1]:available[1],growCross,m);
        }
        f32 need[2]{};
        for (u32 j=nextFlow(n.first);j!=none;) {
            const auto group=line(n,j,available[m]);
            need[m]=std::max(need[m],group.length);
            need[c]+=group.breadth+(group.end==none?0:n.gap);
            j=group.end;
        }
        for (unsigned k=0;k!=2;k++) {
            auto& a=n.a[k];
            a.natural=fixed[k]>=0?fixed[k]:std::max(a.minimum,need[k]+a.padding());
        }
    }

    f32 distribute(u32 first,const Line& row,unsigned m,f32 extra) {
        const bool shrinking=extra<0;
        auto weight=[&](const Item& c){return shrinking?c.shrink*c.a[m].natural:c.grow;};
        f32 total=0;
        for(u32 j=first;j!=row.end;j=nextFlow(items_[j].next)){
            auto& c=items_[j];
            c.resolved=c.a[m].natural;
            c.frozen=false;
            total+=weight(c);
        }
        // A minimum can pin a child during shrink. Redistribute only its
        // unconsumed share, keeping the proportions of the remaining items.
        while(total>0 && extra!=0){
            const f32 unit=extra/total;
            bool pinned=false;
            for(u32 j=first;j!=row.end;j=nextFlow(items_[j].next)){
                auto& c=items_[j];
                if(c.frozen || !weight(c))continue;
                const auto& a=c.a[m];
                c.resolved=a.natural+unit*weight(c);
                if(c.resolved<a.minimum){
                    c.resolved=a.minimum;
                    extra+=a.natural-a.minimum;
                    total=std::max(0.f,total-weight(c));
                    pinned=c.frozen=true;
                }
            }
            if (!pinned) return 0;
        }
        return extra;
    }

    void place(u32 i, f32 x, f32 y, f32 w, f32 h, PixelRect clip) {
        auto& n=items_[i];
        // Snap edges after distributing fractions so adjacent cells share
        // exactly one edge, including the last pixel of a flexible row.
        n.rect={std::round(x),std::round(y),std::round(x+w),std::round(y+h)};
        n.scissor=clip;
        if(n.first==none)return;
        if(n.clip)clip=clip.intersect(n.rect);
        const unsigned m=n.main,c=1-m;
        const f32 origin[]={x,y-n.scroll};
        const f32 size[]={w,h};
        const f32 space[]={std::max(0.f,w-n.a[0].padding()),std::max(0.f,h-n.a[1].padding())};
        f32 cross=origin[c]+n.a[c].pad0;
        for(u32 first=nextFlow(n.first);first!=none;){
            const auto row=line(n,first,space[m]);
            const f32 extent=n.wrap?row.breadth:space[c];
            const f32 extra=distribute(first,row,m,space[m]-row.length);
            f32 cursor=origin[m]+n.a[m].pad0, gap=n.gap;
            if(n.justify==Justify::Center) cursor+=extra*.5f;
            if(n.justify==Justify::End) cursor+=extra;
            if(n.justify==Justify::SpaceBetween && extra>0 && row.count>1)gap+=extra/(row.count-1);
            for(u32 j=first;j!=row.end;j=nextFlow(items_[j].next)){
                const auto& child=items_[j];
                const auto& a=child.a[c];
                f32 dims[2],pos[2];
                dims[m]=child.resolved;
                dims[c]=n.align==Align::Stretch && a.automatic()
                    ?std::max(a.minimum,extent-a.margin()):a.natural;
                const f32 unused=extent-a.margin()-dims[c];
                pos[c]=cross+a.before+(n.align==Align::Center?unused*.5f:n.align==Align::End?unused:0);
                pos[m]=cursor+child.a[m].before;
                cursor=pos[m]+dims[m]+child.a[m].after+gap;
                place(j,pos[0],pos[1],dims[0],dims[1],clip);
            }
            cross+=extent+n.gap;
            first=row.end;
        }
        for(u32 j=n.first;j!=none;j=items_[j].next){
            const auto& child=items_[j];
            if(!child.absolute)continue;
            f32 dims[2],pos[2];
            for (unsigned k=0;k!=2;k++){
                const auto& a=child.a[k];
                dims[k]=a.pct>=0?std::max(a.minimum,size[k]*a.pct*.01f):a.natural;
                if(a.offset0>=0 && a.offset1>=0 && a.automatic())
                    dims[k]=std::max(a.minimum,size[k]-a.offset0-a.offset1-a.margin());
                f32 p=n.a[k].pad0;
                if(a.offset0>=0)p=a.offset0;
                else if(a.offset1>=0)p=size[k]-a.offset1-dims[k]-a.margin();
                else {
                    const f32 available=space[k]-dims[k]-a.margin();
                    if(k==m) p+=n.justify==Justify::Center?available*.5f:n.justify==Justify::End?available:0;
                    else p+=n.align==Align::Center?available*.5f:n.align==Align::End?available:0;
                }
                pos[k]=origin[k]+p+a.before;
            }
            place(j,pos[0],pos[1],dims[0],dims[1],clip);
        }
    }

public:
    void clear(f32 scale=1){items_.clear();scale_=scale;}
    u32 append(u32 parent, const LayoutStyle& s) {
        const u32 id=static_cast<u32>(items_.size());
        auto px=[&](f32 v){return std::round(v*scale_);};
        auto optional=[&](f32 v){return v<0?-1.f:px(v);};
        auto& t=items_.emplace_back();
        auto axis=[&](f32 value,f32 min,f32 pct,f32 pad,f32 p0,f32 p1,f32 o0,f32 o1,f32 b,f32 e){
            const f32 left=px(p0>=0?p0:pad),right=px(p1>=0?p1:pad);
            return Axis{optional(value),std::max(px(min),left+right),pct,left,right,
                        optional(o0),optional(o1),px(b),px(e)};
        };
        t.a[0]=axis(s.widthDip,s.minWidthDip,s.widthPct,s.padX,s.padLeft,s.padRight,
                    s.posLeftDip,s.posRightDip,s.marginLeft,s.marginRight);
        t.a[1]=axis(s.heightDip,s.minHeightDip,s.heightPct,s.padY,s.padTop,s.padBottom,
                    s.posTopDip,s.posBottomDip,s.marginTop,s.marginBottom);
        t.absolute=s.posLeftDip>=0 || s.posRightDip>=0 || s.posTopDip>=0 || s.posBottomDip>=0;
        t.main=s.dir==FlexDir::Column?1:0;
        t.align=s.align;t.justify=s.justify;t.wrap=s.wrap;t.clip=s.clipChildren;
        t.gap=px(s.gap);t.basis=optional(s.flexBasisDip);t.grow=s.flexGrow;t.shrink=s.flexShrink;
        t.scroll=px(s.scrollOffsetYDip);
        if(parent<id){
            auto& p=items_[parent];
            if(p.first==none)p.first=id;
            else items_[p.last].next=id;
            p.last=id;
        }
        return id;
    }
    void solve(f32 width, f32 height) {
        if(items_.empty())return;
        items_[0].a[0].size=width;
        items_[0].a[1].size=height;
        measure(0,width,height,2,2);
        place(0,0,0,width,height,{0,0,width,height});
    }
    const PixelRect& rect(u32 id) const {return items_[id].rect;}
    const PixelRect& clip(u32 id) const {return items_[id].scissor;}
    PixelRect target(u32 id) const {return rect(id).intersect(clip(id));}
};
} // namespace frame::ui
