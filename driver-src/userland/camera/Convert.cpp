// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "LiuqinCameraStream.h"
#include "LiuqinCamera.h"
using namespace liuqin_camera;
namespace {
inline bool fits(size_t stride,size_t cap,unsigned width,unsigned rows) {
    return stride>=width && cap>=width && rows && (rows-1)<=(cap-width)/stride;
}
inline unsigned reduce(const uint8_t *p,size_t step,unsigned index,unsigned scale) {
    unsigned total=0;
    for(unsigned i=0;i<scale;i++) total+=p[step*(index*scale+i)];
    return total;
}
// 2592x1472 -> 2560x1440 crop, 4080x3060 -> 3840x2160 crop.
// Process chroma in pairs. Rotate 180 degrees once for sensor-native frames.
template <unsigned step,unsigned factor>
void resize(const uint8_t *src,size_t pitch,uint8_t *dst,size_t stride,
            unsigned width,unsigned height) {
    for(unsigned y=0;y<height;y++) {
        uint8_t *row=dst+(height-1-y)*stride;
        unsigned pos=factor?y*factor:y+y/3;
        for(unsigned x=0;x<width;x++)for(unsigned k=0;k<step;k++){
            const uint8_t *p=src+pos*pitch+k;
            unsigned sample=0;
            if constexpr(factor!=0){
                for(unsigned i=0;i<factor;i++) sample+=reduce(p+i*pitch,step,x,factor);
                sample=(sample+factor*factor/2)/(factor*factor);
            } else {
                unsigned phase=y%3;
                sample=(reduce4(p,x,step)*(3-phase)+reduce4(p+pitch,x,step)*(phase+1)+8)/16;
            }
            row[(width-1-x)*step+k]=uint8_t(sample);
        }
    }
}
template <unsigned factor>
void image(const uint8_t *src,size_t pitch,unsigned rows,uint8_t *y,size_t ys,
           uint8_t *uv,size_t us,unsigned width,unsigned height,unsigned dy){
    resize<1,factor>(src+dy*pitch,pitch,y,ys,width,height);
    resize<2,factor>(src+(rows+dy/2)*pitch,pitch,uv,us,width/2,height/2);
}
}
extern "C" int LQConvert(const LQHandle *h,const LQFrame *f,uint32_t sensor,const uint8_t *mapping,size_t length,
                        uint8_t *y,size_t ys,size_t ycap,uint8_t *uv,size_t us,size_t ucap,unsigned w,unsigned ht){
    if(!h||!f||!mapping||!y||!uv||sensor>LQRear||f->sensor!=sensor||!h->generation||
       f->ref.generation!=h->generation||!f->ref.sequence||f->ref.reserved||f->ref.slot>=LQSlots||
       h->bytes>LQMaxBytes||h->bytes>length||f->offset>h->bytes||f->bytes>h->bytes-f->offset)return 0;
    if(!((w==1280&&ht==720)||(w==1920&&ht==1080))||!fits(ys,ycap,w,ht)||!fits(us,ucap,w,ht/2))return 0;
    const Route &r=sensor==LQFront?Selfie:Main;
    const unsigned pitch=(r.rawWidth+127u)&~127u,bytes=pitch*r.rawHeight*3/2;
    const unsigned slot=(bytes+16383u)&~16383u;
    // The lease cannot refer to another camera slot, including an in-flight one.
    if(f->width!=r.rawWidth||f->height!=r.rawHeight||f->stride!=pitch||
       f->bytes!=bytes||h->bytes!=uint64_t(slot)*LQSlots||f->offset!=f->ref.slot*slot)return 0;
    if(overlaps({mapping,0,length},y,ycap)||overlaps({mapping,0,length},uv,ucap)||
       overlaps({y,0,ycap},uv,ucap))return 0;
    const unsigned dx=sensor==LQFront?16:120,dy=sensor==LQFront?16:450;
    const uint8_t *base=mapping+f->offset+dx;
    if(w==1280&&sensor==LQRear)image<3>(base,pitch,f->height,y,ys,uv,us,w,ht,dy);
    else if(w==1920&&sensor==LQFront)image<0>(base,pitch,f->height,y,ys,uv,us,w,ht,dy);
    else image<2>(base,pitch,f->height,y,ys,uv,us,w,ht,dy);
    return 1;
}
