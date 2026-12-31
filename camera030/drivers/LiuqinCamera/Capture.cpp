// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Capture.h"

namespace liuqin_camera {
uint32_t Capture::candidates()const{
    const bool ready=!quarantined&&rx.probed&&rx.prepare&&rx.queue&&rx.retire;
    return ready?rx.probed(rx.context)&3u:0u;
}
uint32_t Capture::probe(uint32_t requested){
    if(owner)return 0;
    detected=0;
    const uint32_t mask=candidates()&requested;
    for(unsigned i=0;i<2;++i){
        if(!(mask&(1u<<i)))continue;
        const bool matched=sensor.open(i==LQFront?Lens::Front:Lens::Rear);
        if(!sensor.close()){
            quarantined=true;
            detected=0;
            break;
        }
        if(matched)detected|=1u<<i;
    }
    return detected;
}
LQHardware Capture::info()const{
    // Holding the shared receiver can make it unavailable for a second open.
    // Keep the validated inventory visible until this stream is drained.
    return {LQVersion,owner?activeInventory:(candidates()&detected)};
}
bool Capture::owns(const void *client,const LQHandle& h)const{
    return owner&&owner==client&&shape.handle.generation==h.generation&&shape.handle.bytes==h.bytes;
}
bool Capture::queueFrameSlot(unsigned i){
    if(serial==UINT64_MAX)return false;
    auto &s=slots[i];
    s.frame={{shape.handle.generation,++serial,i,0},0,shape.sensor,shape.width,shape.height,
             shape.stride,i*shape.slotBytes,shape.frameBytes};
    s.state=State::Writing;
    return rx.queue(rx.context,s.frame.ref);
}
bool Capture::drain(){
    if(!owner)return !quarantined;
    owner=nullptr;
    activeInventory=0;
    // Keep the shared bus clock votes until both DMA planes are fenced.
    // On CCI failure, still retire the receiver and assert sensor reset.
    const bool standby=sensor.standby();
    const bool retired=rx.retire(rx.context,shape);
    const bool released=sensor.close();
    if(!standby||!retired||!released)quarantined=true;
    for(auto &s:slots)s={};
    shape={};
    return !quarantined;
}
Result Capture::start(const void *client,const LQRequest& request,LQHandle& out){
    out={};
    if(!client||request.version!=LQVersion||request.sensor>LQRear)return Result::Invalid;
    if(owner)return Result::Busy;
    if(quarantined||generation==UINT64_MAX)return Result::Fault;
    const auto inventory=info().available;
    if(!(inventory&(1u<<request.sensor)))return Result::Absent;
    const Lens lens=request.sensor==LQFront?Lens::Front:Lens::Rear;
    const auto &r=*route(lens);
    const unsigned pitch=(r.rawWidth+127u)&~127u;
    const unsigned bytes=pitch*r.rawHeight*3/2;
    const unsigned segment=(bytes+16383u)&~16383u;
    if(segment>LQMaxBytes/LQSlots)return Result::Fault;
    if(!sensor.open(lens))return Result::Absent;
    shape={{++generation,uint64_t(segment)*LQSlots},request.sensor,r.rawWidth,r.rawHeight,pitch,bytes,segment};
    owner=client;
    activeInventory=inventory;
    serial=delivered=0;
    bool ok=rx.prepare(rx.context,owner,r,shape);
    for(unsigned i=0;ok&&i<LQSlots;i++)ok=queueFrameSlot(i);
    if(!ok||!sensor.startArmed()){drain();return Result::Fault;}
    out=shape.handle;
    return Result::Ok;
}
Result Capture::complete(const LQLease& ticket,uint64_t ticks,uint32_t produced){
    if(!owner||ticket.reserved||ticket.slot>=LQSlots||ticket.generation!=generation)return Result::Invalid;
    auto &s=slots[ticket.slot];
    if(s.state!=State::Writing||s.frame.ref.sequence!=ticket.sequence)return Result::Invalid;
    if(!ticks||produced!=shape.frameBytes){drain();return Result::Fault;}
    if(ticket.sequence<=delivered){
        if(!queueFrameSlot(ticket.slot)){drain();return Result::Fault;}
    }else{
        s.frame.hostTicks=ticks;
        s.state=State::Ready;
    }
    return Result::Ok;
}
Result Capture::next(const void *client,const LQHandle& handle,LQFrame& frame){
    frame={};
    if(!owns(client,handle))return Result::Invalid;
    Slot *best=nullptr;
    for(auto &s:slots){
        if(s.state==State::Held)return Result::Busy;
        if(s.state==State::Ready&&(!best||s.frame.ref.sequence>best->frame.ref.sequence))best=&s;
    }
    // IOUserClient waits outside the gate on Wait, with a bounded deadline.
    if(!best)return Result::Wait;
    for(unsigned i=0;i<LQSlots;i++){
        if(slots[i].state==State::Ready && &slots[i]!=best && !queueFrameSlot(i)){drain();return Result::Fault;}
    }
    best->state=State::Held;frame=best->frame;
    delivered=frame.ref.sequence;
    return Result::Ok;
}
Result Capture::release(const void *client,const LQLease& ticket){
    if(!owner||owner!=client||ticket.reserved||ticket.slot>=LQSlots||ticket.generation!=generation)
        return Result::Invalid;
    const Slot &s=slots[ticket.slot];
    if(s.state!=State::Held||s.frame.ref.sequence!=ticket.sequence)return Result::Invalid;
    if(!queueFrameSlot(ticket.slot)){drain();return Result::Fault;}
    return Result::Ok;
}
Result Capture::stop(const void *client,const LQHandle& h){
    if(!owns(client,h))return Result::Invalid;
    return drain()?Result::Ok:Result::Fault;
}
void Capture::disconnect(const void *client){
    if(owner&&owner==client)drain();
}
} // namespace liuqin_camera
