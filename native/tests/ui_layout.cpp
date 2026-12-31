#include "core/ui_layout.hpp"

#include <cstdlib>
#include <iostream>

using namespace frame;
using namespace frame::ui;

static void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAIL " << what << '\n';
        std::exit(1);
    }
}

int main() {
    Layout tree;
    LayoutStyle root;
    root.dir=FlexDir::Row;
    auto start=[&] {tree.clear();tree.append(kInvalidU32,root);};
    start();
    LayoutStyle view;
    view.flexGrow=1;
    const auto v=tree.append(0,view);
    LayoutStyle panel;
    panel.widthDip=256;panel.flexShrink=0;
    const auto p=tree.append(0,panel);
    LayoutStyle row;
    row.dir=FlexDir::Row;row.gap=2;row.heightDip=20;row.flexShrink=0;
    auto h=tree.append(p,row);
    LayoutStyle button;
    button.flexGrow=1;button.flexBasisDip=0;
    for (int i=0;i<3;++i) tree.append(h,button);
    LayoutStyle library;
    library.dir=FlexDir::Row;library.wrap=true;
    const auto grid=tree.append(p,library);
    LayoutStyle icon;
    icon.widthDip=icon.heightDip=32;icon.flexShrink=0;
    for(int i=0;i<17;++i) tree.append(grid,icon);
    LayoutStyle scroll;
    scroll.flexGrow=1;scroll.flexBasisDip=0;scroll.clipChildren=true;scroll.scrollOffsetYDip=14;
    const auto list=tree.append(p,scroll);
    const auto first=tree.append(list,row);
    LayoutStyle corner;
    corner.widthDip=32;corner.heightDip=14;corner.posTopDip=0;corner.posRightDip=0;
    auto overlay=tree.append(first,corner);
    tree.solve(1024,600);
    check(tree.rect(v).z==768 && tree.rect(p).x==768 && tree.rect(p).w==600,"panel");
    check(tree.rect(h+1).z==852 && tree.rect(h+2).x==854 && tree.rect(h+3).z==1024,"three equal cells");
    check(tree.rect(grid).w==116 && tree.rect(grid+17).y==84 && tree.rect(grid+17).x==768,"eight columns");
    check(tree.rect(first).y==102 && tree.rect(overlay).x==992 && tree.rect(overlay).y==102,"scroll and absolute");
    check(!tree.target(overlay).contains(1010,115) && tree.target(first).contains(1010,116),"clipped hits");
    tree.solve(256,130);
    check(tree.rect(v).z==0 && tree.rect(p).x==0 && tree.rect(grid).w==116,"narrow resize");
    start();
    LayoutStyle cell;
    cell.widthDip=200;cell.minWidthDip=175;
    const auto left=tree.append(0,cell);
    cell.minWidthDip=0;
    const auto right=tree.append(0,cell);
    tree.solve(300,408);
    check(tree.rect(left).z==175 && tree.rect(right).x==175 && tree.rect(right).z==300,"minimum freeze");
    check(!tree.target(left).contains(175,20) && tree.target(right).contains(175,20),"unique hit boundary");
    start();
    for(int i=0;i<3;i++)tree.append(0,button);
    tree.solve(100,24);
    check(tree.rect(1).z==33 && tree.rect(2).z==67 && tree.rect(3).z==100,"pixel rounding");
    start();
    LayoutStyle popup;
    popup.posRightDip=0;popup.posBottomDip=5;popup.padX=2;popup.padY=4;popup.gap=1;
    auto menu=tree.append(0,popup);
    tree.append(menu,icon);tree.append(menu,icon);
    tree.solve(600,400);
    check(tree.rect(menu).x==564 && tree.rect(menu).y==322 && tree.rect(menu).w==395,"intrinsic menu");
    std::cout << "PASS layout, wrapping, clip, hit testing, shrink and resize\n";
}
