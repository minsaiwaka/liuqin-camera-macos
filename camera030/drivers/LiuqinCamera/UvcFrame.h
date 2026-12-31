// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "LiuqinCamera.h"
#include "LiuqinCameraStream.h"
#include "ShengUvcProto.h"
namespace liuqin_camera {
static_assert(unsigned(LQRear)==sheng_uvc::kCamRear && unsigned(LQFront)==sheng_uvc::kCamFront);
static_assert(Width==sheng_uvc::kFrameWidth && Height==sheng_uvc::kFrameHeight &&
              FrameBytes==sheng_uvc::kFrameBytes && sheng_uvc::kCamCount==2);
constexpr bool uvcFrameSize(size_t n){
    return n==FrameBytes||n==sheng_uvc::kFullBytes;
}
inline bool uvcPixels(unsigned lens,const LQHandle& handle,const LQFrame& frame,
    unsigned dmaSlot,uint64_t last,const uint8_t *base,size_t extent,uint8_t *dest,size_t size){
    const auto& t=frame.ref;
    if(lens>LQRear||!base||!dest||!uvcFrameSize(size)||frame.sensor!=lens||!frame.hostTicks||
       !handle.generation||t.generation!=handle.generation||t.sequence<=last||t.reserved||
       t.slot>=LQSlots||dmaSlot>LQSlots||t.slot==dmaSlot||extent!=handle.bytes)return false;
    const auto& r=lens==LQFront?Selfie:Main;
    const unsigned pitch=(r.rawWidth+127)&~127u;
    const unsigned ySize=pitch*r.rawHeight,bytes=ySize+ySize/2,slot=(bytes+16383)&~16383u;
    if(frame.width!=r.rawWidth||frame.height!=r.rawHeight||frame.stride!=pitch||
       frame.offset!=t.slot*slot||frame.bytes!=bytes||extent!=size_t(slot)*LQSlots)return false;
    const auto *p=base+frame.offset;
    // Reject untouched DMA buffers, including a missing second plane.
    for(unsigned n=0;n<8;n++){
        const unsigned row=n*(frame.height-1)/7;
        unsigned luma=0,u=0,v=0;
        for(unsigned m=0;m<16;m++){
            const unsigned x=m*(frame.width-1)/15;
            const unsigned c=ySize+(row/2)*pitch+(x&~1u);
            luma|=p[row*pitch+x];u|=p[c];v|=p[c+1];
        }
        if(!luma||!u||!v)return false;
    }
    return fromNV12(lens==LQFront?Lens::Front:Lens::Rear,size==FrameBytes?Video::HD:Video::FullHD,
        {p,pitch,ySize},{p+ySize,pitch,ySize/2},dest,size,true);
}
}
