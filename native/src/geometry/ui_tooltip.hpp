#pragma once
#include "geometry/ui_paint.hpp"

namespace frame::ui {

inline constexpr f64 kNameTipDelay = .55;
struct NameTipRect { f32 x, y, width, height; };

// All dimensions, including the viewport, are physical pixels. A name is
// shown verbatim. Breaks between complete characters prevent a long path or
// unspaced identifier from leaving the window.
inline NameTipRect nameTipRect(std::string_view name,Vec2f pointer,Vec2f viewport,f32 scale) {
    const auto px=GlyphAtlas::pixelSize(14.f*scale);
    const f32 edge=std::round(4*scale), inset=edge+std::round(f32(px)/7);
    const f32 limit=std::max(1.f,viewport.x-2*(edge+inset));
    f32 textWidth=0,x=0,lines=1;
    for(size_t i=0;i<name.size();) {
        const u32 cp=GlyphAtlas::nextUtf8(name,i);
        const f32 step=GlyphAtlas::monoAdvance(cp,px);
        if(cp=='\n' || (x>0 && x+step>limit)) {
            ++lines;
            x=0;
        }
        if(cp!='\n') x+=step;
        textWidth=std::max(textWidth,x);
    }
    const f32 w=std::min(std::max(1.f,viewport.x-edge*2),textWidth+inset*2);
    const f32 h=std::min(std::max(1.f,viewport.y-edge*2),lines*GlyphAtlas::lineHeightPx(f32(px))+edge*2);
    const f32 left=std::min(pointer.x+12*scale,viewport.x-edge-w);
    const f32 below=pointer.y+18*scale;
    const f32 y=below+h+edge<=viewport.y ? below : std::min(pointer.y-5*scale-h,viewport.y-edge-h);
    return {std::round(std::max(edge,left)),std::round(std::max(edge,y)),w,h};
}

} // namespace frame::ui
