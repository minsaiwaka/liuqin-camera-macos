// SPDX-License-Identifier: GPL-2.0-only
#include "FrameTrial.h"
namespace liuqin_camera {
namespace {
constexpr unsigned rows=8,cols=16,points=rows*cols;
constexpr unsigned cycles=2,frameCount=LQSlots*cycles;
}
bool FrameTrial::inspect(CameraBuffers& b,const void *owner,const LQHandle& h,
                         const LQFrame& f,uint8_t *previous,bool& changed){
    if(!b.frames||!h.generation||!previous||f.sensor>LQRear||!f.hostTicks||
       f.ref.slot>=LQSlots||f.ref.slot==b.active||f.ref.generation!=h.generation||
       f.ref.reserved||b.borrow(owner,h.generation)!=b.frames||h.bytes!=b.frames->getLength())
        return false;
    const auto& path=f.sensor?Main:Selfie;
    const unsigned stride=(path.rawWidth+127u)&~127u;
    const unsigned ySize=stride*path.rawHeight;
    const unsigned total=ySize+ySize/2;
    const unsigned slotSize=(total+16383u)&~16383u;
    if(f.width!=path.rawWidth||f.height!=path.rawHeight||f.stride!=stride||
       f.offset!=slotSize*f.ref.slot||f.bytes!=total||h.bytes!=uint64_t(slotSize)*LQSlots)
        return false;
    auto *ring=static_cast<const uint8_t *>(b.frames->getBytesNoCopy());
    if(!ring)return false;
    const auto *p=ring+f.offset;
    // Inspect active pixels all the way to the last line. Padding is not
    // evidence of a plane. Compare each slot against its own preceding use.
    unsigned differences=0;
    for(unsigned row=0;row<rows;row++){
        const unsigned y=row*(f.height-1)/(rows-1);
        unsigned signal=0,u=0,v=0;
        for(unsigned col=0;col<cols;col++){
            const unsigned x=col*(f.width-1)/(cols-1);
            const auto value=p[y*stride+x];
            const auto off=ySize+(y/2)*stride+(x&~1u);
            signal|=value;u|=p[off];v|=p[off+1];
            auto& old=previous[points*f.ref.slot+row*cols+col];
            if(old!=value)++differences;
            old=value;
        }
        if(!signal||!u||!v)return false;
    }
    changed=differences>=2;
    return true;
}
TrialReport FrameTrial::run(TrialConsent consent,task_t requester,unsigned sensor){
    using T=TrialResult;
    TrialReport report{T::Denied,0,0};
    if(spent)return report;
    spent=true;
    auto& p=path;
    const auto& io=p.io;
    const auto& a=p.access;
    if(!requester||sensor>LQRear||!a.authorize||!consent.consume||!consent.allowed||
       !consent.ticks||!io.read||!io.write||!io.delay||!io.rail||
       !a.authorize(a.context,requester))return report;
    const auto approved=[&](){return consent.allowed(consent.ctx,requester,sensor);};
    if(!approved()||!consent.consume(consent.ctx,requester,sensor))return report;
    const unsigned mask=1u<<sensor;
    // This private receiver is never registered with IOKit.
    p.trialMask=mask;
    const auto rx=p.isp.receiver();
    if(p.chip.inspect()!=Stage::Ok||!(rx.probed(rx.context)&mask))return {T::Unready,0,0};
    if(!approved())return report;
    if(p.capture.probe()!=mask||!p.chip.safe())return {T::NoIdentity,0,0};
    if(!approved())return report;
    LQHandle h{};
    if(p.capture.start(&p,{LQVersion,sensor},h)!=Result::Ok)
        return {p.capture.shutdown()&&p.chip.safe()&&!p.memory.quarantined()?T::StartFailed:T::StopFailed,0,0};
    uint8_t previous[points*LQSlots]={};
    unsigned updated=0;
    uint64_t last=0;
    report.result=T::Timeout;
    // At most 600 polls at 2 ms total, regardless of clock or stalled sensor.
    for(unsigned retry=0;retry<600&&report.frames<frameCount;retry++){
        if(!approved()){report.result=T::Denied;break;}
        PlaneDone done{};
        auto status=p.csi.poll(h.generation,done);
        if(status==Result::Wait){io.delay(io.ctx,2000);continue;}
        LQLease lease{};uint32_t bytes=0;
        const uint64_t now=consent.ticks(consent.ctx);
        if(status!=Result::Ok||done.error||now<=last||
           p.isp.finish(done.lease,done.y,done.uv,false,lease,bytes)!=Result::Ok||
           p.capture.complete(lease,now,bytes)!=Result::Ok){report.result=T::ReceiveError;break;}
        last=now;
        LQFrame f{};
        if(p.capture.next(&p,h,f)!=Result::Ok||f.sensor!=sensor||
           f.ref.sequence!=report.frames+1||f.ref.slot!=report.frames%LQSlots){
            report.result=T::InvalidFrame;break;
        }
        bool changed=false;
        if(!approved()){report.result=T::Denied;break;}
        if(!inspect(p.memory,&p,h,f,previous,changed)){report.result=T::IncompletePlanes;break;}
        const unsigned bit=1u<<f.ref.slot;
        if((report.slots&bit)&&changed)updated|=bit;
        report.slots|=bit;
        ++report.frames;
        if(report.frames==frameCount){
            report.result=updated==((1u<<LQSlots)-1)?T::Passed:T::NoChange;
            break;
        }
        if(p.capture.release(&p,f.ref)!=Result::Ok){report.result=T::ReceiveError;break;}
    }
    // No image data in the report. CameraBuffers wipes and frees the ring
    // after the receiver drains. A failed drain must leave memory pinned.
    auto *wipe=static_cast<volatile uint8_t*>(previous);
    for(unsigned i=0;i<sizeof previous;i++)wipe[i]=0;
    if(p.capture.stop(&p,h)!=Result::Ok||p.memory.quarantined()||!p.chip.safe())
        report.result=T::StopFailed;
    return report;
}
}
