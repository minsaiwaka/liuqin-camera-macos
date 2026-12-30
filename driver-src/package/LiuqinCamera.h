// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 Pro. The caller owns power, clocks, resets, CCI and ISP buffers.
// Board wiring: liuqin-fedora SM8475 media-stack, front IMX596 + rear S5KJN1.
// Register references: Linux drivers/media/i2c/{imx596,s5kjn1}.c
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace liuqin_camera {
struct Sensor {
    uint8_t controller, master, address;
    uint16_t idRegister, expectedId;
};
constexpr Sensor FrontIMX596 = {0, 0, 0x10, 0x0016, 0x0596};
constexpr Sensor RearS5KJN1 = {0, 1, 0x10, 0x0000, 0x38e1};
constexpr uint8_t RearGT9764 = 0x0c;
constexpr unsigned FrontMclk = 5, FrontMclkHz = 19200000, FrontLinkHz = 678400000;
constexpr unsigned FrontResetGpio = 127, FrontCsiPort = 2;
using ReadCci = bool (*)(void *, unsigned, unsigned, unsigned, uint16_t, uint8_t *, size_t);

inline bool identify(const Sensor& s, ReadCci read, void *instance) {
    uint8_t id[2] = {};
    return read && read(instance,s.controller,s.master,s.address,s.idRegister,id,sizeof id) &&
           (static_cast<unsigned>(id[0]) << 8 | id[1]) == s.expectedId;
}

struct Plane {
    const uint8_t *data;
    size_t stride, size;
    bool contains(size_t w, size_t h) const {
        return data && h && stride >= w && size >= w && (h - 1) <= (size - w) / stride;
    }
};
constexpr size_t Width=1280, Height=720, FrameBytes=Width*Height*2;
inline uint8_t luma(const uint8_t *a,const uint8_t *b) {
    return static_cast<uint8_t>((a[0]+a[1]+b[0]+b[1]+2)>>2);
}

// Only for the ISP's NV12 output. Reject smaller buffers, padding is never copied.
// Center crop 2592x1472 to 2560x1440. Downsample to YUY2 without discarding odd lines.
// Take the mounting rotation only for an unrotated ISP image. Output must not alias input.
inline bool front720(const Plane& y, const Plane& uv, uint8_t *out, size_t capacity, bool rotate180) {
    if (!out || capacity < FrameBytes || !y.contains(2592,1472) || !uv.contains(2592,736)) return false;
    for (size_t row=0;row<Height;row++) {
        const uint8_t *a=y.data+(16+row*2)*y.stride+16;
        const uint8_t *b=a+y.stride;
        const uint8_t *c=uv.data+(8+row)*uv.stride+16;
        for (size_t col=0;col<Width;col+=2) {
            const size_t at=2*col, pair=2*(row*Width+col);
            uint8_t *q=out+(rotate180?FrameBytes-4-pair:pair);
            q[rotate180?2:0]=luma(a+at,b+at);
            q[rotate180?0:2]=luma(a+at+2,b+at+2);
            q[1]=static_cast<uint8_t>((c[at]+c[at+2]+1)>>1);
            q[3]=static_cast<uint8_t>((c[at+1]+c[at+3]+1)>>1);
        }
    }
    return true;
}

enum class FrontMode : uint8_t { HD720, FullHD1080, QHD1440 };
struct Dimensions {
    unsigned width,height;
    size_t bytes() const { return size_t(width)*height*2; }
};
inline Dimensions dimensions(FrontMode mode) {
    switch(mode) {
    case FrontMode::HD720: return {1280,720};
    case FrontMode::FullHD1080: return {1920,1080};
    case FrontMode::QHD1440: return {2560,1440};
    }
    return {0,0};
}

// A 4:3 area filter. Each output pixel covers four thirds of a source pixel.
// Phase 0,1,2 use weights 3:1, 2:2 and 1:3. This stays in integer arithmetic.
inline unsigned reduce4(const uint8_t *line,unsigned x,unsigned step) {
    const unsigned phase=x%3;
    const unsigned i=(x+x/3)*step;
    return line[i]*(3-phase)+line[i+step]*(1+phase);
}
inline uint8_t y1080(const uint8_t *a,const uint8_t *b,unsigned x,unsigned phase) {
    return static_cast<uint8_t>((reduce4(a,x,1)*(3-phase)+reduce4(b,x,1)*(1+phase)+8)>>4);
}
// For a local consumer of post-ISP NV12 frames, no USB bandwidth or fps assumptions.
inline bool frontFrame(FrontMode mode,const Plane& y,const Plane& uv,uint8_t *out,size_t capacity,bool rotate180) {
    if (mode==FrontMode::HD720) return front720(y,uv,out,capacity,rotate180);
    const Dimensions d=dimensions(mode);
    if (!d.width || !out || capacity<d.bytes() || !y.contains(2592,1472) || !uv.contains(2592,736)) return false;
    const bool native=mode==FrontMode::QHD1440;
    for (unsigned row=0;row<d.height;row++) {
        const unsigned sy=native?row:row+row/3;
        const unsigned suv=native?row/2:(2*row+1)/3;
        const uint8_t *a=y.data+(16+sy)*y.stride+16;
        const uint8_t *c=uv.data+(8+suv)*uv.stride+16;
        uint8_t *line=out+2*d.width*(rotate180?d.height-1-row:row);
        for (unsigned x=0;x<d.width;x+=2) {
            uint8_t *q=line+2*(rotate180?d.width-x-2:x);
            if (native) {
                q[rotate180?2:0]=a[x];
                q[rotate180?0:2]=a[x+1];
                q[1]=c[x];
                q[3]=c[x+1];
            } else {
                q[rotate180?2:0]=y1080(a,a+y.stride,x,row%3);
                q[rotate180?0:2]=y1080(a,a+y.stride,x+1,row%3);
                q[1]=static_cast<uint8_t>((reduce4(c,x/2,2)+2)>>2);
                q[3]=static_cast<uint8_t>((reduce4(c+1,x/2,2)+2)>>2);
            }
        }
    }
    return true;
}

// SM8475 CCI0. The two sensors share address 0x10 but use different masters.
// Keep the 4080x3060 RAW10 input distinct from NV12 output after ISP processing.
constexpr unsigned RearMclk = 2, RearMclkHz = 19200000, RearLinkHz = 700000000;
constexpr unsigned RearResetGpio = 126, RearCsiPort = 3;
enum class Lens : uint8_t {Front,Rear};
enum class Video : uint8_t {HD,FullHD,QHD,UHD};
struct Route {
    Sensor sensor;
    unsigned mclk, mclkHz, csi, linkHz, reset, lanes, rawWidth, rawHeight;
};
constexpr Route Selfie={FrontIMX596,FrontMclk,FrontMclkHz,FrontCsiPort,FrontLinkHz,FrontResetGpio,4,2592,1472};
constexpr Route Main={RearS5KJN1,RearMclk,RearMclkHz,RearCsiPort,RearLinkHz,RearResetGpio,4,4080,3060};
inline const Route *route(Lens l) {
    return l==Lens::Front?&Selfie:l==Lens::Rear?&Main:nullptr;
}
inline Dimensions output(Lens lens, Video mode) {
    if (!route(lens)) return {0,0};
    if (mode==Video::HD) return {1280,720};
    if (mode==Video::FullHD) return {1920,1080};
    if (lens==Lens::Front && mode==Video::QHD) return {2560,1440};
    if (lens==Lens::Rear && mode==Video::UHD) return {3840,2160};
    return {0,0};
}
inline bool overlaps(const Plane& plane,const uint8_t *other,size_t len) {
    const uintptr_t a=reinterpret_cast<uintptr_t>(plane.data),b=reinterpret_cast<uintptr_t>(other);
    if (plane.size>UINTPTR_MAX-a || len>UINTPTR_MAX-b) return true;
    return a<b+len && b<a+plane.size;
}
// YUY2: 2 luma samples, one U and one V. Center crop the rear 4:3 frame,
// then reduce each plane by 1, 2 or 3. Each chroma sample covers 2x2 pixels.
template<unsigned Scale>
inline void rearPixels(const Plane& y,const Plane& uv,uint8_t *out,const Dimensions& d,bool rotate) {
    static_assert(Scale>=1 && Scale<=3,"scale");
    constexpr unsigned area=Scale*Scale;
    for (unsigned j=0;j<d.height;++j) {
        const unsigned sy=j*Scale;
        uint8_t *dst=out+2*d.width*(rotate?d.height-1-j:j);
        for (unsigned i=0;i<d.width;i+=2) {
            const unsigned sx=i*Scale;
            unsigned left=0,right=0,u=0,v=0;
            for (unsigned r=0;r<Scale;++r) {
                const uint8_t *l=y.data+(450+sy+r)*y.stride+120+sx;
                const uint8_t *c=uv.data+(225+(sy+r)/2)*uv.stride+120+sx;
                for (unsigned k=0;k<Scale;++k) {
                    left+=l[k]; right+=l[Scale+k]; u+=c[k*2]; v+=c[k*2+1];
                }
            }
            uint8_t *q=dst+2*(rotate?d.width-2-i:i);
            q[rotate?2:0]=static_cast<uint8_t>((left+area/2)/area);
            q[rotate?0:2]=static_cast<uint8_t>((right+area/2)/area);
            q[1]=static_cast<uint8_t>((u+area/2)/area);
            q[3]=static_cast<uint8_t>((v+area/2)/area);
        }
    }
}
inline bool fromNV12(Lens lens,Video mode,const Plane& y,const Plane& uv,uint8_t *buf,size_t len,bool rotate180=true) {
    const auto *r=route(lens);
    const Dimensions d=output(lens,mode);
    if (!r || !d.width || !buf || len<d.bytes() || !y.contains(r->rawWidth,r->rawHeight) ||
        !uv.contains(r->rawWidth,r->rawHeight/2) || overlaps(y,buf,d.bytes()) || overlaps(uv,buf,d.bytes())) return false;
    if (lens==Lens::Front) {
        const FrontMode m=mode==Video::HD?FrontMode::HD720:mode==Video::FullHD?FrontMode::FullHD1080:FrontMode::QHD1440;
        return frontFrame(m,y,uv,buf,len,rotate180);
    }
    switch (mode) {
        case Video::HD: rearPixels<3>(y,uv,buf,d,rotate180); break;
        case Video::FullHD: rearPixels<2>(y,uv,buf,d,rotate180); break;
        case Video::UHD: rearPixels<1>(y,uv,buf,d,rotate180); break;
        default: return false;
    }
    return true;
}
// One instance per physical camera block. Callers serialize with the same
// workloop for the entire block, including acquisition and frame delivery.
// release must unwind even partially enabled regulators and clocks.
struct Hardware {
    void *ctx;
    bool (*power)(void *,const Route&);
    ReadCci read;
    bool (*start)(void *,const Route&);
    void (*release)(void *,const Route&);
};
class CameraBlock {
    Hardware hw;
    const Route *active = nullptr;
    uint64_t generation = 0;
    Lens lens=Lens::Front;
    Video mode=Video::HD;
public:
    explicit CameraBlock(Hardware h) : hw(h) {}
    CameraBlock(const CameraBlock&)=delete;
    CameraBlock& operator=(const CameraBlock&)=delete;
    ~CameraBlock(){stop();}
    uint64_t begin(Lens l,Video m) {
        const auto *r=route(l);
        if (active || !r || !output(l,m).width || !hw.power || !hw.read || !hw.start || !hw.release) return 0;
        if (!hw.power(hw.ctx,*r) || !identify(r->sensor,hw.read,hw.ctx) || !hw.start(hw.ctx,*r)) {
            hw.release(hw.ctx,*r); return 0;
        }
        active=r; lens=l; mode=m;
        if (!++generation) ++generation;
        return generation;
    }
    bool frame(uint64_t session,const Plane& y,const Plane& uv,uint8_t *out,size_t bytes) const {
        return active && session==generation && fromNV12(lens,mode,y,uv,out,bytes);
    }
    void stop(){
        const Route *r=active;
        active=nullptr;
        if (r) hw.release(hw.ctx,*r);
    }
};
} // namespace liuqin_camera
