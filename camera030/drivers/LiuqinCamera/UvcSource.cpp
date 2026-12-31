// SPDX-License-Identifier: GPL-2.0-only
#include "UvcSource.h"
#include <kern/clock.h>
namespace liuqin_camera {
UvcSource::UvcSource(CameraReservation r,ArmSmmu4KIo mmio):
    res(r),io(dev.io()),control(io),power(io),pll(io),bus(r,mmio),iommu(bus.allocator(),io),
    memory(iommu.domain()),csi(io,memory.resources()),isp(csi.access()),chip(sensorOps()),
    board(chip.hardware()),capture(board.platform(),isp.receiver()){}
Registers UvcSource::sensorOps(){
    return {this,
        [](void *x,Window w,unsigned a){auto &r=ref(x).io;return r.read(r.ctx,w,a);},
        [](void *x,Window w,unsigned a,uint32_t v){auto &r=ref(x).io;r.write(r.ctx,w,a,v);},
        [](void *x,unsigned us){auto &r=ref(x).io;r.delay(r.ctx,us);},
        [](void *x,Vote v,bool on){auto &r=ref(x).io;return r.rail(r.ctx,v,on);},
        [](void *x,const Route& r){auto &p=ref(x);return p.online()&&p.isp.armed(r);}};
}
bool UvcSource::online()const{
    return !finished&&!dirty&&!dev.failed&&!iommu.quarantined()&&!memory.quarantined()&&
        chip.safe()&&res.online(res.owner);
}
unsigned UvcSource::identify(unsigned lens,const char *&stage){
    stage="domain";
    if(lens>LQRear)return 0;
    auto d=iommu.domain();
    if(!online()||d.available(d.ctx)!=3||!res.drained(res.owner))return 0;
    stage="receiver-map";
    for(unsigned i=0;i<unsigned(Window::Count);i++)if(!dev.mm[i].bind(ranges[i]))return 0;
    if(!dev.resources())return 0;
    stage="control-clock";
    auto status=control.begin(res.ownsColdPower?ControlAccess::Exclusive:ControlAccess::Observe);
    if(status!=ControlResult::Ok){dirty=status==ControlResult::Unsafe;return 0;}
    stage="ife-power";
    if(!online()||power.begin(res.ownsColdPower?PowerTarget::Capture:PowerTarget::Observe)!=PowerStatus::Ok)return 0;
    stage="ife-pll";
    if(!online()||!pll.begin(res.standbyPlls,res.votes.ifeHz,res.rateControl))return 0;
    stage="sensor-roots";
    if(chip.inspect()!=Stage::Ok||!online())return 0;
    stage="sensor-id";
    const auto mask=capture.probe(1u<<lens);
    return online()?mask:0u;
}
bool UvcSource::start(unsigned lens){
    if(selected!=2||lens>LQRear||!online()||!res.drained(res.owner)||
       capture.start(this,{LQVersion,lens},handle)!=Result::Ok)return false;
    selected=lens;
    return online();
}
bool UvcSource::frame(unsigned lens,uint8_t *out,size_t size,uint64_t *seq,unsigned ms){
    if(!out||!uvcFrameSize(size)||!seq||*seq!=last||lens!=selected||lens>LQRear||!ms||ms>500)return false;
    uint64_t end=0;
    clock_interval_to_deadline(ms,kMillisecondScale,&end);
    for(unsigned n=0;n<=ms&&online()&&mach_absolute_time()<end;n++){
        PlaneDone done{};
        auto status=csi.poll(handle.generation,done);
        if(status==Result::Wait){IOSleep(1);continue;}
        uint32_t bytes=0;
        LQLease lease{};
        LQFrame f{};
        if(status!=Result::Ok||done.error||
           isp.finish(done.lease,done.y,done.uv,false,lease,bytes)!=Result::Ok||
           capture.complete(lease,mach_absolute_time(),bytes)!=Result::Ok||
           capture.next(this,handle,f)!=Result::Ok)return false;
        auto *ring=memory.frames;
        const bool ok=online()&&ring&&memory.borrow(this,handle.generation)==ring&&
            uvcPixels(lens,handle,f,memory.active,last,
                      static_cast<const uint8_t*>(ring->getBytesNoCopy()),ring->getLength(),out,size);
        if(!ok||capture.release(this,f.ref)!=Result::Ok||!online())return false;
        last=*seq=f.ref.sequence;
        return true;
    }
    return false;
}
bool UvcSource::finish(){
    if(finished)return !dirty;
    // The producer normally pre-arms the following slot. Wait for its
    // actual write-done event before standby, without queuing another frame.
    for(unsigned tick=0;tick<120&&online()&&csi.pending();tick++){
        PlaneDone done{};
        const auto status=csi.poll(handle.generation,done);
        if(status==Result::Wait){IOSleep(1);continue;}
        if(status!=Result::Ok||done.error)dirty=true;
        break;
    }
    const bool stopped=capture.shutdown();
    bool safe=stopped&&online()&&bus.reusable()&&res.drained(res.owner);
    if(!pll.finish(safe))safe=false;
    if(!power.finish(safe))safe=false;
    if(!control.finish(safe))safe=false;
    finished=true;
    dirty=!safe;
    if(!safe&&bus.reusable())res.quarantine(res.owner);
    return safe;
}
}
