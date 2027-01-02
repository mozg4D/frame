#pragma once

#include "core/types.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

namespace frame::ui {

// Infer the system rasterizer's horizontal sampling order from neutral text
// on an opaque surface. On a rising RGB edge blue samples more ink than red.
// Falling edges have the opposite sign. Require both polarities and reject
// weak or incoherent chroma rather than coloring a grayscale display.
inline u32 textStripeOrder(const u8* rgba, u32 width, u32 height) {
    u32 votes[2][2]{};
    for (u32 y=0;y<height;y++) {
        for (u32 x=1;x+1<width;x++) {
            const auto* p=rgba+4*(y*width+x);
            const int slope=int(p[5])-int(p[-3]);
            const int phase=int(p[2])-int(p[0]);
            if (std::abs(slope)<48 || std::abs(phase)<12) continue;
            ++votes[phase*slope<0][slope>0];
        }
    }
    for (u32 i=0;i<2;i++) {
        const auto& ok=votes[i];
        const auto& other=votes[1-i];
        if (std::min(ok[0],ok[1])>=4 && ok[0]+ok[1]>=4*(other[0]+other[1])) return i+1;
    }
    return 0;
}

// One third of a logical output pixel per sample. The weights in each
// phase sum to 85, avoiding a preferred primary on monochrome stems.
template<class T>
inline auto lcdFilter(T a,T b,T c,T d,T e) {
    return 8*(a+e)+77*(b+d)+85*c;
}

// Decode vector assets at three samples per output pixel. Store straight
// color/gray in the left half and filtered component coverage on the right.
// The portable SVG rasterizer supplies premultiplied BGRA (PremulBgra8) and
// browsers supply straight RGBA. A row fits in small local storage, allowing
// in-place compaction in WASM.
template<bool premultipliedBgra>
inline void packIconRows(const u8* src,u32 stride,u8* dst,u32 rows) {
    constexpr u32 width=1024;
    std::array<u8,width*8> line;
    for(u32 y=0;y<rows;y++,src+=stride,dst+=width*8){
        for(u32 x=0;x<width;x++){
            const u8* s=src+12*x;
            u8* color=line.data()+4*x;
            u8* alpha=color+width*4;
            const u32 l=s[3],m=s[7],r=s[11],sum=l+m+r;
            if(!sum){
                std::memset(color,0,4);
                std::memset(alpha,0,4);
                continue;
            }
            const u32 gray=(sum+1)/3;
            for(u32 c=0;c<3;c++){
                const u32 channel=premultipliedBgra?2-c:c;
                const u32 a=s[channel],b=s[channel+4],d=s[channel+8];
                const u32 value=premultipliedBgra?(a+b+d)*255:(a*l+b*m+d*r);
                color[c]=u8(std::min(255u,(value+sum/2)/sum));
            }
            color[3]=alpha[3]=u8(gray);
            if(sum==765){alpha[0]=alpha[1]=alpha[2]=255;continue;}
            // The browser packs adjacent 32px cells. Never sample another
            // icon, including at the edge of the texture.
            const bool prev=premultipliedBgra?x!=0:(x%32)!=0;
            const bool next=premultipliedBgra?x+1<width:(x%32)!=31;
            const u32 a=prev?s[-5]:0,b=prev?s[-1]:0,d=next?s[15]:0,e=next?s[19]:0;
            const auto mix=[gray](u32 v){return u8((4*v+gray*255+637)/1275);};
            alpha[0]=mix(lcdFilter(a,b,l,m,r));
            alpha[1]=mix(lcdFilter(b,l,m,r,d));
            alpha[2]=mix(lcdFilter(l,m,r,d,e));
        }
        std::memcpy(dst,line.data(),line.size());
    }
}
} // namespace frame::ui
