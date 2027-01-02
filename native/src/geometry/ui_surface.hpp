#pragma once

#include "core/ui_layout.hpp"
#include "core/ui_controls.hpp"
#include "geometry/ui_field.hpp"
#include "geometry/ui_menu.hpp"

namespace frame::ui {

// Records borrow one UTF-8 pool per submission. Coordinates are logical pixels
// on input. All rounded clip and raster edges are in physical pixels on output.
struct Widget {
    enum Kind : u32 {
        Box, Label, Icon, BrowserRow, Tag, Field, Button, Menu, Clip, Property, TagRange,
        HslGrad, MatSphere, Checker
    };
    u32 kind, flags, color, accent;
    f32 x, y, width, height;
    u32 offset, length, arg0, arg1;
    f32 shift, pan, extra, size;
};
static_assert(sizeof(Widget)==64);
static_assert(Widget::HslGrad==11 && Widget::MatSphere==12 && Widget::Checker==13);

struct Surface {
    GlyphAtlas atlas;
    std::vector<GpuUiQuad> quads;
    f32 scale=1;
    Vec4f bounds{};
    Vec4f tagClip{};
    f32 tagX=0;
    f32 rowY=0;
    f32 px(f32 v) const {return std::round(v*scale);}
    Vec4f rect(f32 x,f32 y,f32 w,f32 h) const {
        return {px(x),px(y),px(x+w),px(y+h)};
    }
    static Vec4f crop(Vec4f a,Vec4f b) {
        return {std::max(a.x,b.x),std::max(a.y,b.y),std::min(a.z,b.z),std::min(a.w,b.w)};
    }
    void box(Vec4f r, Vec4f clip, u32 color, f32 radius=0, u32 border=0, f32 line=0) {
        GpuUiQuad q{};
        q.rectPx=r; q.clipRectPx=clip; q.colorRgba8=color;
        q.radiusPx=px(radius); q.borderRgba8=border; q.borderWidthPx=px(line);
        quads.push_back(q);
    }
    void icon(Vec4f r,Vec4f clip,u32 slot, f32 radius=0) {
        if (!slot) return;
        GpuUiQuad q{};
        q.rectPx=r; q.clipRectPx=clip; q.kindAndTex=5u|(slot<<8u);
        q.radiusPx=px(radius);
        quads.push_back(q);
    }
    void label(std::string_view s, Vec4f r, Vec4f clip, u32 color, f32 pxSize, bool center=false, f32 offset=0) {
        const f32 w=center?atlas.measureUtf8(s,FontKind::Mono,pxSize).x:0;
        const f32 x=center?(r.x+r.z-w)*.5f:r.x+offset;
        const f32 y=(r.y+r.w-GlyphAtlas::lineHeightPx(pxSize))*.5f;
        atlas.text([this](const GpuUiQuad& q){quads.push_back(q);},s,x,y,crop(r,clip),FontKind::Mono,pxSize,color);
    }
    BrowserColumns columns(const Widget& item, std::string_view name) {
        const f32 need=atlas.measureUtf8(name,FontKind::Mono,px(14)).x/scale+4;
        return browserColumns(item.width,item.arg0,need,item.arg1,item.shift,item.pan);
    }
    // One command per tagged row in display order, including unmounted rows.
    // The first command carries the endpoint chip indices in color and accent.
    static void selectTags(std::span<Widget> rows) {
        const auto& first=rows.front();
        const auto a=double(first.x)+17.*first.color,b=double(rows.back().x)+17.*first.accent;
        const auto left=std::min(a,b)-1./64,right=std::max(a,b)+1./64;
        for (auto& w:rows) {
            const double count=w.arg1;
            w.arg0=u32(std::clamp(std::ceil((left-w.x)/17.),0.,count));
            w.arg1=u32(std::clamp(std::floor((right-w.x)/17.)+1,0.,count));
        }
    }
    void row(Widget& item, std::string_view name) {
        const auto flags=item.flags;
        const auto y=rowY=item.y;
        const auto width=item.width;
        const auto last=columns(item,name);
        if (flags&0x303) box(rect(0,y,width,17),bounds,(flags&256)?palette::kBgDropChild:(flags&513)?palette::kBgRowSel:palette::kBgRowHover,0,
                              flags&512?0xff9d7e65:0,flags&512?1.f:0.f);
        const auto button=[&](f32 x,u32 id,u32 bit) {
            const auto r=rect(x,y,16,16);
            if (flags&bit) box(r,bounds,0xff444444);
            icon(r,bounds,id);
        };
        if (flags&4) button(last.indent,flags&8?1:2,1024);
        button(width-32,flags&32?3:4,2048);
        if (flags&64) button(width-16,flags&128?5:6,4096);
        if (!(flags&8192)) label(name,rect(last.indent+16,y,last.nameWidth,17),bounds,item.color,px(14),false,px(2+last.namePan));
        tagClip=crop(bounds,rect(width-32-last.tagWidth,y,last.tagWidth,17));
        tagX=last.firstTag(width);
        // Return the actual hit extents, including the clamped offsets.
        item.x=last.indent+16; item.width=last.nameWidth; item.height=last.tagWidth;
        item.shift=last.namePan; item.pan=last.tagPan; item.extra=last.nameNeed;
    }
    void button(const Widget& w,Vec4f r,std::string_view text,f32 size) {
        const bool on=w.flags&1,hover=w.flags&2,tab=w.flags&4;
        auto look=buttonAppearance(on,hover);
        if (w.accent) look.background=w.accent;
        const Vec4f clip=w.arg1?crop(bounds,{0,px(w.pan),bounds.z,px(w.size)}):bounds;
        if (tab) {
            if (on) {
                box(r,clip,palette::kBgDark,5);
                box({r.x,r.y,r.z,r.y+px(1)},clip,palette::kTabTopLine);
            } else if (hover) box(r,clip,palette::kBgHover,5);
        } else if (look.background || look.border)
            box(r,clip,look.background,w.shift,look.border,look.width);
        if (w.arg0) {
            const f32 side=w.extra>0?w.extra:kToolSize;
            icon(rect(w.x+(w.width-side)*.5f,w.y+(w.height-side)*.5f,side,side),clip,w.arg0);
            quads.back().pad1=(w.flags&8)?102u:255u;
        } else label(text,r,clip,w.color,size,true);
        if (w.flags&16) {
            auto& q=quads.emplace_back();
            q.rectPx={r.z-px(7),r.w-px(7),r.z-px(2),r.w-px(2)};
            q.clipRectPx=clip; q.kindAndTex=3;
            q.colorRgba8=palette::kTextDim;
        }
    }
    void menu(std::span<Widget> items,std::string_view pool) {
        auto& panel=items.front();
        const auto rows=items.subspan(1);
        const auto name=[pool](const Widget& w) {
            return w.offset>pool.size() || w.length>pool.size()-w.offset ? std::string_view{} : pool.substr(w.offset,w.length);
        };
        const bool icons=panel.flags&1;
        const auto fit=MenuGeometry::fit({panel.x,panel.y},{panel.width,panel.height},scale,icons,rows,name);
        bounds=rect(0,0,fit.width,fit.height);
        panel.x=fit.x;panel.y=fit.y;panel.width=fit.width;panel.height=fit.height;
        panel.shift=fit.pad;panel.extra=fit.row;panel.size=fit.extent;
        box(bounds,bounds,palette::kMenuBg,icons?0.f:4.f,palette::kBgBlack,icons?0.f:1.f);
        const auto clip=rect(0,fit.pad,fit.width,std::max(0.f,fit.height-fit.pad*2));
        f32 y=fit.pad-fit.scroll(panel.pan);
        for (const auto& w:rows) {
            const auto r=rect(0,y,fit.width,fit.row);
            y+=fit.row;
            if (r.w<=clip.y || r.y>=clip.w) continue;
            if (w.flags&1) box(r,clip,palette::kMenuHover);
            if (icons) icon(r,clip,w.arg0);
            else label(name(w),r,clip,w.flags&2?palette::kTabTopLine:palette::kTextEdit,px(14),false,px(12));
        }
    }

    void property(Widget& w, Vec4f r, std::string_view value) {
        const bool hover=w.flags&8,pressed=w.flags&16,focus=w.flags&32;
        const auto color=animatedInk(w.color,w.flags&64,w.flags&128);
        const f32 size=px(14);
        // A transparent OS surface has only one compositing alpha. Supply
        // the panel under each control before blending its LCD coverage.
        box(r,bounds,palette::kBgDark);
        switch(w.flags&7) {
            case 0:
                if (w.flags&512) {
                    const bool disabled=(w.flags&256)!=0;
                    const u32 bg=disabled?0u:(pressed?palette::kBgActiveBtn:(w.accent?w.accent:(hover?0xff353535u:0xff242424u)));
                    const u32 border=disabled?0xff292929u:(pressed?palette::kBorderActive:0xff454545u);
                    box(r,bounds,bg,4,border,1);
                    label(value,r,bounds,color,size,true);
                } else {
                    label(value,r,bounds,color,size,(w.flags&1024)!=0);
                }
                break;
            case 1: {
                const auto look=choiceAppearance(pressed,hover||focus);
                box(r,bounds,look.background,5,look.border,look.width);
                label(value,r,bounds,pressed?0xffffffff:color,size,true);
                break;
            }
            case 2:
                box(r,bounds,hover?palette::kMenuHover:0xff111111,4);
                if (w.flags&256) {
                    label(value,r,bounds,color,size,false,px(4));
                } else {
                    label(value,{r.x,r.y,r.z-px(14),r.w},bounds,color,size,false,px(4));
                    label("↕",{r.z-px(14),r.y,r.z,r.w},bounds,palette::kTextDim,size,true);
                }
                break;
            case 3:
                if (focus) {
                    box(r,bounds,0xff111111,4,palette::kMatCardSel,1);
                    w.flags=2|256;
                    w.color=0xffffffffu;
                    field(w,r,value,size);
                } else {
                    const auto width=atlas.measureUtf8(value,FontKind::Mono,size).x;
                    label(value,r,bounds,color,size,false,r.z-r.x-width-px(3));
                }
                break;
            case 4: {
                const u32 sub=(w.flags>>8)&3u;
                if (sub==0) {
                    if (w.flags&1024) {
                        label(value,r,bounds,color,size,false,px(w.shift));
                    } else {
                        const auto width=atlas.measureUtf8(value,FontKind::Mono,size).x;
                        label(value,r,bounds,color,size,false,r.z-r.x-width-px(3));
                    }
                } else if (sub==1) {
                    box(r,bounds,hover?palette::kMenuHover:0xff141414u,4,pressed?palette::kMatCardSel:0xff383838u,1);
                    if (w.flags&1024) label(value,r,bounds,color,size,true);
                    else label(value,{r.x,r.y,std::max(r.x,r.z-px(4)),r.w},bounds,color,size,false,px(4));
                } else if (sub==2) {
                    box(r,bounds,0xff151515u,3,0xff333333u,1);
                    const f32 frac=std::isfinite(w.shift)?std::clamp(w.shift,0.f,1.f):0.f;
                    const f32 inset=(r.z-r.x>px(3) && r.w-r.y>px(3))?px(1):0.f;
                    const f32 fillW=std::round(frac*std::max(0.f,(r.z-r.x)-inset*2.f));
                    if (fillW>0.f) {
                        box({r.x+inset,r.y+inset,r.x+inset+fillW,r.w-inset},crop(r,bounds),
                            w.accent?w.accent:palette::kMatCardSel,2);
                    }
                    if (!value.empty()) label(value,r,bounds,color,size,true);
                } else {
                    if (focus) {
                        box(r,bounds,0xff111111u,4,palette::kMatCardSel,1);
                        w.flags=2;
                        w.color=0xffffffffu;
                        w.accent=0;
                        field(w,r,value,size);
                    } else {
                        box(r,bounds,0xff111111u,4,hover?0xff454545u:0xff282828u,1);
                        label(value,{r.x,r.y,std::max(r.x,r.z-px(3)),r.w},bounds,color,size,false,px(3));
                    }
                }
                break;
            }
        }
    }
    void paint(std::span<Widget> widgets,std::string_view pool,f32 width,f32 height,f32 dpr) {
        atlas.beginFrame();
        quads.clear();
        scale=dpr;
        bounds=rect(0,0,width,height);
        const auto viewport=bounds;
        if (!widgets.empty() && widgets.front().kind==Widget::Menu) return menu(widgets,pool);
        tagClip={};
        for (auto& w:widgets) {
            if (w.offset>pool.size() || w.length>pool.size()-w.offset) continue;
            const auto text=pool.substr(w.offset,w.length);
            const auto r=rect(w.x,w.y,w.width,w.height);
            const f32 sz=px(w.size>0?w.size:14);
            switch(w.kind) {
                case Widget::Box: box(r,bounds,w.color,w.shift,w.accent,w.pan);break;
                case Widget::Clip: bounds=w.flags?crop(viewport,r):viewport;break;
                case Widget::Property: property(w,r,text);break;
                case Widget::Button: button(w,r,text,px(14));break;
                case Widget::Label: {
                    const f32 shift=w.flags&2 ? r.z-r.x-atlas.measureUtf8(text,FontKind::Mono,sz).x-px(w.shift) : px(w.shift);
                    label(text,r,bounds,w.color,sz,(w.flags&1)!=0,shift);
                    break;
                }
                case Widget::Icon: icon(r,bounds,w.arg0,w.shift);break;
                case Widget::BrowserRow: row(w,text);break;
                case Widget::TagRange: w.x=columns(w,text).firstTag(w.width);break;
                case Widget::Tag: {
                    const auto chip=rect(tagX+17*f32(w.arg0),rowY,16,16);
                    if (chip.z<=tagClip.x || chip.x>=tagClip.z) break;
                    if (w.arg1) icon(chip,tagClip,w.arg1,8);
                    else {
                        if (w.accent) box(chip,tagClip,w.accent,3);
                        label(text,chip,tagClip,w.color,sz,true);
                    }
                    if (w.flags&3) box(chip,tagClip,0,w.arg1?8.f:3.f,w.flags&1?0xffffffff:0xffaaaaaa,1);
                    break;
                }
                case Widget::Field: field(w,r,text,px(14));break;
                case Widget::HslGrad: {
                    GpuUiQuad q{};
                    q.rectPx=r;
                    q.clipRectPx=bounds;
                    q.uvRect={w.shift,w.pan,w.extra,w.size};
                    q.colorRgba8=w.color?w.color:0xffffffffu;
                    q.borderRgba8=w.accent;
                    q.radiusPx=px(f32(w.arg0));
                    q.borderWidthPx=px(f32(w.arg1));
                    q.kindAndTex=6u;
                    quads.push_back(q);
                    break;
                }
                case Widget::MatSphere: {
                    GpuUiQuad q{};
                    q.rectPx=r;
                    q.clipRectPx=bounds;
                    q.uvRect={w.shift,w.pan,w.extra,w.size};
                    q.colorRgba8=w.color?w.color:0xffffffffu;
                    q.kindAndTex=7u|((w.flags&1u)?0x100u:0u);
                    q.pad0=w.arg0;
                    q.pad1=w.arg1;
                    q.pad2=w.accent;
                    quads.push_back(q);
                    break;
                }
                case Widget::Checker: {
                    GpuUiQuad q{};
                    q.rectPx=r;
                    q.clipRectPx=bounds;
                    q.colorRgba8=w.color;
                    q.borderRgba8=w.accent;
                    q.radiusPx=px(w.shift);
                    q.borderWidthPx=px(w.size>0?w.size:6.f);
                    q.kindAndTex=8u;
                    quads.push_back(q);
                    break;
                }
                default: break;
            }
        }
        if (!widgets.empty() && widgets.front().kind==Widget::TagRange) selectTags(widgets);
    }
    void field(Widget& w,Vec4f r,std::string_view text,f32 size) {
        FieldState f;
        f.utf16=true;
        f.multiline=w.flags&1; f.focused=w.flags&2; f.composing=w.flags&4;
        f.reveal=(w.flags&8)==0; f.blink=(w.flags&16)==0;
        f.anchor=w.arg0; f.caret=w.arg1;
        f.scrollX=px(w.shift); f.scrollY=px(w.pan);
        f.pointer={px(w.extra),px(w.size)};
        f.motion=FieldMotion((w.flags>>5)&7);
        f.alignEnd=w.flags&256;
        if (f.motion!=FieldMotion::Pointer) f.goalX=px(w.extra);
        if (w.accent) box(r,bounds,w.accent);
        drawField(atlas,[this](const GpuUiQuad& q){quads.push_back(q);},f,r,bounds,text,w.color,size);
        w.arg0=u32(f.hit);w.shift=f.scrollX/scale;w.pan=f.scrollY/scale;
        w.extra=f.cursor.x/scale;w.size=f.cursor.y/scale;w.height=f.extentY/scale;
        w.x=f.goalX/scale;
    }
};

} // namespace frame::ui
