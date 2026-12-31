#pragma once
#include "geometry/ui_paint.hpp"
#include "core/ui_controls.hpp"

namespace frame::ui {

struct MenuGeometry {
    f32 x, y, width, height, pad, row, extent;

    // All positions are in logical pixels. Measure full Unicode characters
    // with the same snapped glyph advances the text painter will use.
    template<class Items,class Label>
    static MenuGeometry fit(Vec2f anchor,Vec2f viewport,f32 scale,bool icons,
                            const Items& items,Label&& label,f32 extra=0) {
        const auto px=GlyphAtlas::pixelSize(14*scale);
        f32 width=0;
        if (!icons) {
            for (const auto& item:items) {
                const std::string_view text=label(item);
                f32 line=0;
                for (size_t at=0;at<text.size();)
                    line+=GlyphAtlas::monoAdvance(GlyphAtlas::nextUtf8(text,at),px);
                width=std::max(width,line);
            }
        }
        width=std::min(viewport.x,icons?kToolSize:std::max(140.f,std::ceil(width/scale)+24.f+extra));
        const f32 row=icons?kToolSize:20.f,pad=icons?0.f:2.f;
        const f32 extent=f32(items.size())*row+pad*2;
        const f32 height=std::min(std::max(std::floor(viewport.y*.9f),std::min(row,viewport.y)),extent);
        return {std::clamp(anchor.x,0.f,viewport.x-width),std::clamp(anchor.y,0.f,viewport.y-height),
                width,height,pad,row,extent};
    }
    f32 scroll(f32 top,i32 reveal=-1) const {
        if (reveal>=0) {
            const f32 rowTop=f32(reveal)*row;
            top=std::clamp(top,std::min(rowTop,rowTop+row+pad*2-height),rowTop);
        }
        return std::clamp(top,0.f,extent-height);
    }
};

} // namespace frame::ui
