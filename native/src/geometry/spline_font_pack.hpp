// Portable C++23 reader for one inflated Frame spline font page.
// A glyph contains relative Bezier handles. At G1 knots both come from
// one axis, even when the two handles differ in length.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace frame::font_pack {
using Byte = std::uint8_t;
using U32 = std::uint32_t;
using std::size_t;
using Bytes = std::span<const Byte>;

struct Point {
    double x = 0, y = 0;
    Point operator-(Point b) const { return {x-b.x, y-b.y}; }
    Point operator*(double n) const { return {x*n, y*n}; }
};
struct Edge {
    Point p, ha, hb;  // start, outgoing at start, incoming at next
};
struct Glyph {
    std::vector<Edge> edges;
    std::vector<U32> ends;
    U32 advance = 0;
    U32 face = 0;
};

constexpr U32 height[] = {2000, 4284, 733};
constexpr U32 angleBits[] = {8, 10, 14, 24};
constexpr U32 lengthScale[] = {1, 2, 16, 8192};
constexpr U32 stepFor(U32 face,U32 grid) {
    // Original Droid anchors lie on 0.1 or 0.05 units. The Noto Sans
    // cap height is an exact multiple of both of its coarse steps.
    constexpr U32 coarse[] = {64,714,128};
    return grid==0?32:grid==3?1:coarse[face]*grid/2;
}
constexpr double lengthUnit(U32 precision,U32 grid,U32 face) {
    if (!precision && (grid==1 || grid==2)) return face==0?160.:stepFor(face,2)/2.;
    return 32./lengthScale[precision];
}

struct Reader {
    // Exact axes and deterministic binary angles on both hosts. Most
    // headings use the 8-bit table. The residual is below 2*pi/256.
    static constexpr auto sine=[] {
        std::array<double,65> s{};
        constexpr double a=0.99969881869620422012, b=0.02454122852291228803;
        double x=1, y=0;
        s[64]=1;
        for (int i=1;i<=32;i++) {
            const double next=x*a-y*b;
            y=y*a+x*b;
            x=next;
            s[64-i]=x;
            s[i]=y;
        }
        return s;
    }();
    Bytes bytes;
    bool ok = true;
    U32 byte() {
        if (bytes.empty()) {ok=false; return 0;}
        U32 b=bytes.front();
        bytes=bytes.subspan(1);
        return b;
    }
    U32 var() {
        U32 n=0;
        for (int i=0;i<=28;i+=7) {
            U32 v=byte();
            if (i==28 && v>15) {ok=false;return 0;}
            n|=(v&127u)<<i;
            if (v<128) break;
        }
        return n;
    }
    double delta() {
        U32 n=var();
        return (n&1) ? -double(n>>1)-1 : double(n>>1);
    }
    Point direction(U32 bits) {
        U32 k=byte();
        if (bits>8) k|=byte()<<8;
        if (bits>16) k|=byte()<<16;
        if (k>=(1u<<bits)) {ok=false;return {};}
        const U32 quarter=1u<<(bits-2);
        const U32 a=k&(quarter-1);
        const U32 shift=bits-8, i=a>>shift, rem=a-(i<<shift);
        double x=sine[64-i], y=sine[i];
        if (rem) {
            const double t=1.57079632679489661923*double(rem)/quarter, t2=t*t;
            const double s=t*(1-t2*(1./6-t2*(1./120-t2/5040)));
            const double c=1-t2*(.5-t2*(1./24-t2*(1./720-t2/40320)));
            const double dx=x*c-y*s;
            y=x*s+y*c;
            x=dx;
        }
        switch (k/quarter) {
            case 0: return { x, y};
            case 1: return {-y, x};
            case 2: return {-x,-y};
            default:return { y,-x};
        }
    }
};

inline bool readLoop(Reader& r, std::vector<Edge>& edges,U32 face) {
    const U32 info=r.var(), n=info>>4, precision=(info>>2)&3;
    if (!r.ok || n<2 || n>r.bytes.size()) return false;
    const U32 bits=angleBits[precision], step=stepFor(face,info&3);
    const double unit=lengthUnit(precision,info&3,face);
    const auto tags=r.bytes.first(n);
    r.bytes=r.bytes.subspan(n);
    const auto start=edges.size();
    edges.resize(start+n);
    const auto loop=std::span(edges).subspan(start);
    Point pos{};
    for (U32 i=0;i<n;i++) {
        const U32 tag=tags[i];
        if (tag>=128 || !(tag&120) || (!i && (tag&120)!=24) ||
            ((tag&8) && (tag&32)) || ((tag&16) && (tag&64))) return false;
        if (tag&32) pos.x=loop[0].p.x;
        else if (tag&8) pos.x+=step*r.delta();
        if (tag&64) pos.y=loop[0].p.y;
        else if (tag&16) pos.y+=step*r.delta();
        loop[i].p=pos;
    }
    for (U32 i=0;i<n;i++) {
        const U32 tag=tags[i], prev=i?i-1:n-1, next=i+1==n?0:i+1;
        const Point chord=loop[next].p-loop[i].p;
        if (chord.x==0 && chord.y==0) return false;
        const U32 in=(tag&1)?r.var():0, out=(tag&2)?r.var():0;
        if (((tag&1) && !in) || ((tag&2) && !out)) return false;
        if (tag&4) {
            Point axis;
            if (in && out) {
                axis=r.direction(bits);
            } else {
                if ((!in && !out) || (in && (tags[next]&1)) || (out && (tags[prev]&2))) return false;
                axis=in?chord:loop[i].p-loop[prev].p;
                const double length=std::sqrt(axis.x*axis.x+axis.y*axis.y);
                if (!length) return false;
                axis=axis*(1./length);
            }
            if (in) loop[prev].hb=axis*(-unit*in);
            if (out) loop[i].ha=axis*(unit*out);
        } else {
            if (in) loop[prev].hb=r.direction(bits)*(-unit*in);
            if (out) loop[i].ha=r.direction(bits)*(unit*out);
        }
    }
    return r.ok;
}

inline bool decode(Bytes record, Glyph& result) {
    result.edges.clear();
    result.ends.clear();
    Reader r{record};
    U32 info=r.var(), n=r.var();
    result.face=info&3;
    result.advance=info>>2;
    if (!r.ok || result.face>=3 || n>r.bytes.size()/5) return false;
    for (U32 i=0;i<n;i++) {
        if (!readLoop(r,result.edges,result.face)) return false;
        result.ends.push_back(static_cast<U32>(result.edges.size()));
    }
    return r.bytes.empty();
}

// Borrow one inflated page. Build the small offset table once per page.
struct Page {
    std::array<U32,257> offsets{};
    Bytes records;
    bool open(Bytes bytes) {
        records={};
        Reader reader{bytes};
        for (U32 i=0;i<256;i++) {
            U32 size=reader.var();
            if (!reader.ok || size>bytes.size()-offsets[i]) return false;
            offsets[i+1]=offsets[i]+size;
        }
        if (offsets[256]!=reader.bytes.size()) return false;
        records=reader.bytes;
        return true;
    }
    Bytes lookup(Byte slot) const {
        if (records.empty()) return {};
        return records.subspan(offsets[slot],offsets[slot+1]-offsets[slot]);
    }
};

// Locate a Unicode page without opening any other page. The caller owns
// the compressed bytes and the inflate scratch buffer.
struct Entry {
    U32 key, size, crc;
    Bytes compressed;
};
struct Pack {
    Bytes data;
    U32 word(size_t i) const {
        return U32(data[i]) | U32(data[i+1])<<8 | U32(data[i+2])<<16 | U32(data[i+3])<<24;
    }
    U32 pages() const {return word(12);}
    U32 glyphs() const {return word(8);}
    Entry entry(U32 i) const {
        size_t p=16+size_t(i)*20;
        return {word(p),word(p+12),word(p+16),data.subspan(word(p+4),word(p+8))};
    }
    bool valid() const {
        if (data.size()<16 || word(0)!=0x32504746 || word(4)!=0 || !glyphs()) return false;
        if (pages()>0x1100 || pages()>(data.size()-16)/20 || glyphs()>pages()*256) return false;
        size_t offset=16+pages()*20;
        for (size_t p=16;p<16+pages()*20;p+=20) {
            U32 key=word(p),length=word(p+8),raw=word(p+12);
            if (key>=0x1100 || (key>=0xd8 && key<=0xdf) || (p>16 && word(p-20)>=key)) return false;
            if (word(p+4)!=offset || !length || length>data.size()-offset ||
                raw<256 || raw>128*1024) return false;
            offset+=length;
        }
        return offset==data.size();
    }
    // Use only after successful directory validation.
    U32 find(U32 codepoint) const {
        U32 key=codepoint>>8, lo=0, hi=pages();
        while (lo<hi) {
            U32 mid=lo+(hi-lo)/2;
            if (word(16+mid*20)<key) lo=mid+1;
            else hi=mid;
        }
        return lo<pages() && word(16+lo*20)==key?lo:pages();
    }
};
} // namespace frame::font_pack
