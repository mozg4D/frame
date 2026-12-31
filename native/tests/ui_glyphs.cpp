#include "core/ui_edit.hpp"
#include "geometry/ui_lcd.hpp"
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

static void stripeSamples() {
    constexpr auto sample=[](u32 mode) {
        std::array<u8,8*12*4> data{};
        for (u32 y=0;y<12;y++) for (u32 x=0;x<8;x++) {
            const int ink=x==2||x==5?128:x==3||x==4?255:0;
            const int sign=mode==1?1:mode==2?-1:mode==3?(y%2?1:-1):0;
            const int phase=(x==2?64:x==5?-64:0)*sign;
            auto* p=data.data()+4*(8*y+x);
            p[0]=u8(ink-phase);p[1]=u8(ink);p[2]=u8(ink+phase);p[3]=255;
        }
        return data;
    };
    for (u32 mode=0;mode<=3;mode++)
        check(textStripeOrder(sample(mode).data(),8,12)==(mode==3?0:mode),"stripe classifier");
    const auto one=sample(1);
    check(!textStripeOrder(one.data(),8,1),"too little evidence for LCD sampling");
    auto ramp=one;
    for (u32 y=0;y<12;y++) for (u32 x=5;x<8;x++)
        std::fill_n(ramp.data()+4*(8*y+x),4,255);
    check(!textStripeOrder(ramp.data(),8,12),"require both directions of a stroke");
}

static void iconMasks() {
    constexpr u32 stride=1024*12, masks=1024*4;
    // Two rows exercise in-place WASM compaction versus separate WIC input.
    std::vector<u8> web(stride*2),wic(stride*2),native(masks*4);
    for (const u32 at:{0u,12u+4,stride+12*1023+8}) {
        web[at]=wic[at+2]=web[at+3]=wic[at+3]=255;
    }
    packIconRows<false>(web.data(),stride,web.data(),2);
    packIconRows<true>(wic.data(),stride,native.data(),2);
    check(std::equal(native.begin(),native.end(),web.begin()),"WIC and web icon packing disagree");
    check(web[0]==255 && web[2]==0 && web[3]==85,"icon color and grayscale coverage");
    check(web[masks]>web[masks+2],"left icon edge");
    const auto end=native.size()-4;
    check(web[end]<web[end+2],"right icon edge after row compaction");

    // At a tile boundary, neither of the two filter taps to the left
    // may see coverage from an unrelated icon.
    std::fill(web.begin(),web.end(),0);
    web[32*12+3]=255;
    packIconRows<false>(web.data(),stride,native.data(),1);
    web[32*12-1]=255;
    web[32*12-5]=255;
    packIconRows<false>(web.data(),stride,web.data(),1);
    const auto edge=masks+32*4;
    check(std::equal(native.begin()+edge,native.begin()+edge+4,web.begin()+edge),"coverage crossed icon tile");
}

int main(int argc,char** argv) try {
    check(argc==2,"Expected the supplement path");
    stripeSamples();
    iconMasks();
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<u8> pack{std::istreambuf_iterator<char>(input),{}};
    check(spline_font::usesSupplement("\xe4\xb8\xad\xe6\x97\xa5\xed\x95\x9c\xf0\xa0\x80\x8b") && !spline_font::usesSupplement("Frame") &&
          !spline_font::inSupplement(0x323af) && !spline_font::hasSupplement(),
          "Probe exact coverage without loading any supplementary outlines");
    size_t coverage=0;
    for (u32 cp=0; cp<=0x10ffff; ++cp) coverage+=spline_font::inSupplement(cp);
    check(coverage==43506,"Supplement directory and code point coverage");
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
    constexpr u32 side=GlyphAtlas::kAtlasSize;
    check(g.dirty() && g.x0<g.x1 && g.y0<g.y1 && g.x1<side && g.y1<side,"dirty rectangle");
    const u32 center=((g.y0+g.y1)/2)*side+(g.x0+g.x1)/2;
    check(g.pixels.size()==1024*1024 && !g.pixels[center*4+3] &&
          *std::max_element(g.pixels.begin(),g.pixels.end())>180,"visible O with an open counter");
    bool left=false,right=false;
    for (u32 y=g.y0;y<g.y1;++y) for(u32 x=g.x0;x<g.x1;++x) {
        const auto* mask=&g.pixels[(y*side+x)*4];
        left|=mask[0]>mask[2];
        right|=mask[2]>mask[0];
    }
    check(left && right,"LCD coverage must resolve both edge directions");
    ui.atlas.pages().front().clean();
    check(ui.atlas.getGlyph('O',FontKind::Mono,14).advanceX==8 && !g.dirty(),"hot glyph should not re-upload");
    check(ui.atlas.measureUtf8("aЧ中𠀋",FontKind::Mono,14).x==48,"CJK cell widths");
    const auto tip=nameTipRect("123456789𠀋中",{92,100},{100,108},1);
    check(tip.x>=4 && tip.x+tip.width<=96 && tip.y>=4 && tip.y+tip.height<100 && tip.height==40,
          "multiline tooltip avoids the lower right edge");
    const auto columns=browserColumns(256,10,1000,30,-1000,-1000);
    check(columns.indent==135 && columns.nameWidth==56 && columns.tagWidth==17 &&
          columns.namePan==-944 && columns.tagPan==-493,"clamped tree columns");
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
    const std::string lines="AB𠀋\nx\nCDEF";
    FieldState moves;
    moves.multiline=moves.utf16=true;
    moves.anchor=moves.caret=4;
    const auto navigate=[&](FieldMotion motion) {
        moves.motion=motion;
        drawField(ui.atlas,[](GpuUiQuad){},moves,{0,0,84,32},{0,0,84,32},lines,0,14);
        return moves.caret=moves.hit;
    };
    check(navigate(FieldMotion::Down)==6 && navigate(FieldMotion::Down)==11,"retain the visual column across a shorter line");
    check(navigate(FieldMotion::PageUp)==4 && navigate(FieldMotion::Home)==0,"page and start of line with a surrogate pair");
    const std::string label="漢字漢字漢字漢字𠀋";
    Widget menu[2]={{Widget::Menu,0,0,0,308,190,320,200},{Widget::Label,1,0,0,0,0,0,0,0,u32(label.size())}};
    ui.paint(menu,label,320,200,1);
    check(menu[0].x==152 && menu[0].y==176 && menu[0].width==168 && menu[0].height==24,"menu uses glyph advances and fits the window");
    check(ui.quads.size()==11,"menu background, highlight and nine glyphs");
    std::string value=sample;
    size_t anchor=1,caret=5;
    EditHistory history;
    check(history.change(value,anchor,caret,1,5,"я") && value=="Qя語\nБ","selection replacement");
    check(history.replay(value,anchor,caret,false) && value==sample && anchor==1 && caret==5,"local undo");
    check(history.replay(value,anchor,caret,true) && value=="Qя語\nБ" && caret==3,"local redo");
    check(history.replay(value,anchor,caret,false) && history.change(value,anchor,caret,1,5,""),"alternate edit");
    check(!history.replay(value,anchor,caret,true),"redo cleared");
    std::cout<<"PASS Frame LCD glyphs, Unicode hit/selection, scroll, menu and local history\n";
} catch (const std::exception& e) {
    std::cerr << "UI glyph check failed: " << e.what() << '\n';
    return 1;
}
