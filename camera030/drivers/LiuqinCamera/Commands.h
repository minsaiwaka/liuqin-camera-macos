// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Capture.h"

namespace liuqin_camera {
inline void copyBytes(void *out,const void *in,size_t n) {
    auto *dst=static_cast<unsigned char*>(out);
    const auto *src=static_cast<const unsigned char*>(in);
    for(size_t i=0;i<n;i++)dst[i]=src[i];
}
// Inline structures only. Neither callers nor dispatch expose address spaces,
// arbitrary CCI writes, pin numbers or reader-selected DMA destinations.
inline Result command(Capture& camera,const void *client,unsigned selector,
                      const void *input,size_t inLength,void *output,size_t outLength){
    if(!client || (inLength&&!input) || (outLength&&!output))return Result::Invalid;
    // Copy rather than cast: the backing bytes need not be naturally aligned.
    if(selector==LQInfo&&inLength==0&&outLength==sizeof(LQHardware)){
        auto info=camera.info();
        copyBytes(output,&info,sizeof info);return Result::Ok;
    }
    if(selector==LQStart&&inLength==sizeof(LQRequest)&&outLength==sizeof(LQHandle)){
        LQRequest request{};LQHandle handle{};
        copyBytes(&request,input,sizeof request);
        auto result=camera.start(client,request,handle);
        copyBytes(output,&handle,sizeof handle);
        return result;
    }
    if(selector==LQNext&&inLength==sizeof(LQHandle)&&outLength==sizeof(LQFrame)){
        LQHandle handle{};LQFrame frame{};
        copyBytes(&handle,input,sizeof handle);
        auto result=camera.next(client,handle,frame);
        copyBytes(output,&frame,sizeof frame);
        return result;
    }
    if(selector==LQRelease&&inLength==sizeof(LQLease)&&outLength==0){
        LQLease lease{};
        copyBytes(&lease,input,sizeof lease);return camera.release(client,lease);
    }
    if(selector==LQStop&&inLength==sizeof(LQHandle)&&outLength==0){
        LQHandle handle{};
        copyBytes(&handle,input,sizeof handle);return camera.stop(client,handle);
    }
    return Result::Invalid;
}
} // namespace liuqin_camera
