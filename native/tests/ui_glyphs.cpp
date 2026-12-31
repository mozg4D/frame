#include "core/ui_edit.hpp"
#include "geometry/ui_surface.hpp"
#include "geometry/ui_tooltip.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace frame;
using namespace frame::ui;

static void check(bool value,const char* failure) {
    if (!value) throw std::runtime_error(failure);
}

int main(int argc,char** argv) {
    check(argc==2,"Expected the supplement path");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<u8> pack{std::istreambuf_iterator<char>(input),{}};
    check(!spline_font::lookup(0x4e2d) && !spline_font::hasSupplement(),"base glyph lookup loaded the supplement");
    check(!pack.empty() && !spline_font::installSupplement({pack.data(),pack.size()-1}),"truncated pack");
    check(spline_font::installSupplement(pack),"supplement rejected");
    check(spline_font::usesSupplement("中日한𠀋") && !spline_font::usesSupplement("AéЯΔ"),"external glyph selection");
    size_t at=0;
    check(spline_font::nextUtf8("𠀋",at)==0x2000b && at==4,"astral character");
    at=0;
    check(spline_font::nextUtf8("\xed\xa0\x80",at)==0xfffd && at==1,"surrogate input");
    Surface ui;
    const auto glyph=ui.atlas.getGlyph('O',FontKind::Mono,14);
    const auto& g=ui.atlas.pages().at(glyph.page);
    check(g.dirty() && g.x0<g.x1 && g.y0<g.y1 && g.x1<1024 && g.y1<1024,"dirty rectangle");
    const u32 center=((g.y0+g.y1)/2)*1024+(g.x0+g.x1)/2;
    check(!g.pixels[center] && *std::max_element(g.pixels.begin(),g.pixels.end())>180,"visible O with an open counter");
    ui.atlas.pages().front().clean();
    check(ui.atlas.getGlyph('O',FontKind::Mono,14).advanceX==8 && !g.dirty(),"hot glyph should not re-upload");
    check(ui.atlas.measureUtf8("aЧ中𠀋",FontKind::Mono,14).x==48,"CJK cell widths");
    const auto tip=nameTipRect("123456789𠀋中",{92,100},{100,108},1);
    check(tip.x>=4 && tip.x+tip.width<=96 && tip.y>=4 && tip.y+tip.height<100 && tip.height==40,
          "multiline tooltip avoids the lower right edge");
    const auto columns=browserColumns(256,10,1000,30,-1000,-1000);
    check(columns.nameWidth+columns.tagWidth==96 && columns.tagPan==columns.tagWidth-510,"clamped tree columns");
    const std::string sample="Q𠀋語\nБ";
    Widget w{Widget::Field,3,0xffffffff,0,0,0,84,32,0,u32(sample.size()),1,3,0,0,24,8};
    ui.paint({&w,1},sample,84,32,1);
    check(w.arg0==3 && w.extra==26 && w.size==0,"UTF-16 field hit and cursor");
    check(ui.quads.size()==5 && ui.quads.front().kindAndTex==0,"one selection and four visible glyphs");
    check(ui.quads.front().rectPx.x==10 && ui.quads.front().rectPx.z==26,"selection does not split surrogate pair");
    FieldState f;
    f.focused=true; f.multiline=true; f.anchor=f.caret=sample.size();f.pointer={4,4};
    drawField(ui.atlas,[](const auto&){},f,{0,0,84,16},{0,0,84,16},sample,0xffffffff,14);
    check(f.scrollY==16 && f.hit==sample.size()-2 && f.cursor.x==10,"UTF-8 vertical caret reveal");
    std::string value=sample;
    size_t anchor=1,caret=5;
    EditHistory history;
    check(history.change(value,anchor,caret,1,5,"я") && value=="Qя語\nБ","selection replacement");
    check(history.replay(value,anchor,caret,false) && value==sample && anchor==1 && caret==5,"local undo");
    check(history.replay(value,anchor,caret,true) && value=="Qя語\nБ" && caret==3,"local redo");
    check(history.replay(value,anchor,caret,false) && history.change(value,anchor,caret,1,5,""),"alternate edit");
    check(!history.replay(value,anchor,caret,true),"redo cleared");
    std::cout<<"PASS Frame glyphs, R8 coverage, Unicode hit/selection, scroll and local history\n";
}
