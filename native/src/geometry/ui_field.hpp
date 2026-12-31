#pragma once
#include "geometry/ui_paint.hpp"

namespace frame::ui {

enum class FieldMotion : u32 { Pointer, Up, Down, Home, End, PageUp, PageDown };

// The platform editor retains composition, clipboard and undo. Coordinates,
// wrapping, clipping, selection, scrolling and the caret all use glyph metrics.
// Offsets are UTF-8 bytes on desktop, UTF-16 code units on the web.
struct FieldState {
    size_t anchor = 0, caret = 0;
    bool utf16 = false, focused = false, composing = false, multiline = false;
    bool reveal = true, blink = true;
    f32 scrollX = 0, scrollY = 0;
    Vec2f pointer{-1,-1};
    size_t hit = 0;
    Vec2f cursor{};
    f32 extentY = 0;
    FieldMotion motion = FieldMotion::Pointer;
    f32 goalX = -1;
    bool alignEnd = false;
};

template<class Sink>
void drawField(GlyphAtlas& atlas, Sink&& emit, FieldState& f, Vec4f r, Vec4f clip,
               std::string_view s, u32 color, f32 size) {
    struct Line {size_t start,end,offset,limit;f32 width;};
    std::vector<Line> lines;
    const auto px=GlyphAtlas::pixelSize(size);
    const f32 line=GlyphAtlas::lineHeightPx(f32(px));
    const f32 pad=std::round(f32(px)/7);
    r.x+=pad; r.z-=pad;
    if (r.z<=r.x || r.w<=r.y) return;
    clip={std::max(clip.x,r.x),std::max(clip.y,r.y),std::min(clip.z,r.z),std::min(clip.w,r.w)};
    const f32 width=r.z-r.x, height=r.w-r.y;
    const f32 scale=f32(px)/14;
    const auto step=[&](u32 cp,size_t bytes)->size_t{return f.utf16?(cp>0xffff?2:1):bytes;};
    const auto advance=[&](u32 cp){return GlyphAtlas::monoAdvance(cp,px);};
    size_t off=0,base=0,begin=0;
    f32 x=0;
    f.cursor={};
    for (size_t i=0;i<s.size();) {
        const auto a=i;
        const u32 cp=GlyphAtlas::nextUtf8(s,i);
        const auto dx=advance(cp);
        const bool br=cp=='\n' && f.multiline;
        if (br || (f.multiline && x>0 && x+dx>width)) {
            lines.push_back({begin,a,base,off,x});
            begin=br?i:a;
            base=off+(br?1:0); x=0;
        }
        if (off==f.caret && !br) f.cursor={x,line*f32(lines.size())};
        if (br && off==f.caret) f.cursor={lines.back().width,line*f32(lines.size()-1)};
        off+=step(cp,i-a);
        if (!br) x+=dx;
    }
    lines.push_back({begin,s.size(),base,off,x});
    if (f.caret>=off) f.cursor={x,line*f32(lines.size()-1)};
    f.extentY=f32(lines.size())*line;
    if (f.focused && f.reveal) {
        f.scrollX=std::clamp(f.scrollX,std::max(0.f,f.cursor.x-width+1),f.cursor.x);
        f.scrollY=std::clamp(f.scrollY,std::max(0.f,f.cursor.y-height+std::min(line,height)),f.cursor.y);
    }
    f.scrollX=f.multiline?0.f:std::clamp(f.scrollX,0.f,std::max(0.f,x-width+1));
    f.scrollY=std::round(std::clamp(f.scrollY,0.f,std::max(0.f,f.extentY-height)));
    const auto inset=f.alignEnd&&!f.multiline?std::max(0.f,width-x-1):0.f;
    const auto ox=r.x+inset-f.scrollX, oy=r.y-f.scrollY+std::floor(f.multiline?0.f:(height-line)/2);
    auto bar=[&](Vec4f rect,u32 fill){
        GpuUiQuad q{};q.rectPx=rect;q.clipRectPx=clip;q.colorRgba8=fill;emit(q);
    };
    const auto [start,end]=std::minmax(f.anchor,f.caret);
    f32 pickRow=std::floor((f.pointer.y-oy)/line),pickX=f.pointer.x;
    if (f.motion!=FieldMotion::Pointer) {
        pickRow=f.cursor.y/line;
        const f32 page=std::max(1.f,std::floor(height/line));
        if (f.goalX<0) f.goalX=f.cursor.x;
        pickX=ox+f.goalX;
        switch (f.motion) {
            case FieldMotion::Up: --pickRow; break;
            case FieldMotion::Down: ++pickRow; break;
            case FieldMotion::PageUp: pickRow-=page; break;
            case FieldMotion::PageDown: pickRow+=page; break;
            case FieldMotion::Home: pickX=ox-1; f.goalX=-1; break;
            case FieldMotion::End: pickX=ox+lines[size_t(pickRow)].width; f.goalX=-1; break;
            default: break;
        }
        if (pickRow<0) pickX=ox-1;
        if (pickRow>=f32(lines.size())) pickX=ox+lines.back().width;
    }
    const size_t pick=size_t(std::clamp(pickRow,0.f,f32(lines.size()-1)));
    for (size_t k=0;k<lines.size();k++) {
        const auto& l=lines[k];
        const f32 y=oy+line*f32(k);
        if (k!=pick && (y>=clip.w || y+line<=clip.y)) continue;
        size_t at=l.offset;
        f32 pen=ox,left=ox,right=ox;
        if (k==pick) f.hit=at;
        for (size_t i=l.start;i<l.end;) {
            const auto a=i;
            const auto cp=GlyphAtlas::nextUtf8(s,i);
            const f32 dx=advance(cp);
            if (at<start) left+=dx;
            if (at<end) right+=dx;
            at+=step(cp,i-a);
            if (k==pick && pen+dx*.5f<=pickX) f.hit=at;
            pen+=dx;
        }
        if (end>l.limit && start<=l.limit && k+1<lines.size() && lines[k+1].offset>l.limit) right+=pad;
        if (f.focused && right>left) bar({left,y,right,y+line},0xff925532);
        atlas.text(emit,s.substr(l.start,l.end-l.start),ox,y,clip,FontKind::Mono,f32(px),color);
        if (f.composing && right>left) bar({left,y+line-1,right,y+line},0xffffffff);
    }
    f.cursor=f.cursor+Vec2f{ox,oy};
    if (f.focused && f.blink && start==end) bar({f.cursor.x,f.cursor.y,f.cursor.x+std::max(1.f,std::round(scale)),f.cursor.y+line},color);
}

} // namespace frame::ui
