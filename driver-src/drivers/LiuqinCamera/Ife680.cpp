// SPDX-License-Identifier: GPL-2.0-only
// SM8475 full IFE680. Configuration values from the liuqin media-stack
// camss-vfe-680-pix and camss-csid-680 register descriptions.
#include "Ife680.h"
namespace liuqin_camera {
namespace {
#include "Gamma.inc"
constexpr uint32_t raw10=(0x2bu<<16)|(2u<<12);
}
void Ife680::setup(const Route& r){
    auto v=[this](uint32_t a,uint32_t x){hw.write(hw.context,Block::Ife,a,x);};
    auto c=[this](uint32_t a,uint32_t x){hw.write(hw.context,Block::Csid,a,x);};
    auto words=[&](uint32_t off,const auto& data){for(auto value:data){v(off,value);off+=4;}};
    const unsigned w=shape.width,h=shape.height;
    c(0x304,0);c(0x30c,0);c(0x300,raw10);
    c(0x310,0x7200);c(0x35c,(w-1)<<16);c(0x360,(h-1)<<16);
    c(0x318,9);
    // No sensor flips. IMX596 produces RGGB and S5KJN1 produces GRBG.
    c(0x330,r.sensor.master==0?0:1u<<24);
    c(0x334,(h/2)<<16);
    for(unsigned off=0x364;off<=0x380;off+=4)c(off,off==0x37c?1:0);
    c(0xb0,1u<<23);
    v(0x24,0x1e000);v(0x28,0);v(0x2c,0);v(0x8c,0);v(0x90,1);v(0x9c,h/2);
    v(0x2300,1);v(0x2600,1);
    // Fixed gain baseline. No OTP, NVM, actuator or flash writes.
    for(unsigned i=0;i<3;i++)v(0x4568+4*i,1024u<<17);
    for(unsigned i=0;i<8;i++)v(0x4574+4*i,i<6?1u<<28:0);
    v(0x4594,3u<<8);v(0x4560,1);
    constexpr uint32_t demosaic[]={128,0,0x200000,102};
    words(0x5668,demosaic);v(0x5660,1);
    v(0x5f58,0);v(0x5f5c,0);
    for(unsigned bank=1;bank<=3;bank++){
        v(0x5f08,0);v(0x5f0c,bank);
        for(unsigned i=0;i<256;i++)
            v(0x5f10,curve[i]|(uint32_t(curve[i+1]-curve[i])<<12));
    }
    v(0x5f0c,0);v(0x5f60,1);
    // Full range BT.601 YCbCr. CMIO must advertise 420f, not video range.
    constexpr uint32_t cst[]={
        0x00750259,0x132,0,0,0,0xfff00000,
        0x01fe1ea6,0x1f54,0x40000000,0,0,0xfff00000,
        0x1fad1e55,0x1fe,0x40000000,0,0,0xfff00000
    };
    words(0x6168,cst);v(0x6160,1);
    uint32_t scale[]={1,0x600,((w-1)<<16)|(h-1),0xc0200000,0,0xc0200000,0,0,0,0};
    words(0x9860,scale);
    scale[3]=scale[5]=0xc0400000;
    words(0x9a60,scale);
    constexpr uint32_t y[]={0,0x16,0,0,0,0,255,0,0,0};
    constexpr uint32_t uv[]={0,0x17,0,0x17,0,0,255,255,0,0};
    words(0x9c70,y);words(0x9e70,uv);v(0x9c60,0xc01);v(0x9e60,0x3c01);
    for(unsigned p=0;p<2;p++){
        const uint32_t wm=0xe00+p*0x100,rows=h>>p,span=rows*shape.stride;
        v(wm,0);v(wm+12,(rows<<16)|w);v(wm+16,0);v(wm+20,shape.stride);
        v(wm+24,3);v(wm+28,0);v(wm+0x80,11u<<8);
        v(wm+8,span);v(wm+0x60,1);v(wm+0x64,span-1);
        v(wm+0x3c,1);v(wm+0x38,0);v(wm+0x34,1);v(wm+0x30,0);
    }
    configured=true;
}
bool Ife680::prepare(const void *owner,const Route& r,const Layout& layout){
    if(!owner||acquired||bad||!layout.handle.generation||layout.sensor>1||
       layout.sensor!=r.sensor.master||!hw.acquire||!hw.write||!hw.admit||!hw.sync||!hw.drain)return false;
    const Route& expected=layout.sensor==0?Selfie:Main;
    if(r.csi!=expected.csi||r.linkHz!=expected.linkHz||r.lanes!=4||
       layout.width!=expected.rawWidth||layout.height!=expected.rawHeight||
       layout.stride!=((expected.rawWidth+127u)&~127u)||
       layout.frameBytes!=layout.stride*layout.height*3/2||
       layout.slotBytes!=((layout.frameBytes+16383u)&~16383u)||
       layout.handle.bytes!=uint64_t(layout.slotBytes)*LQSlots||layout.handle.bytes>LQMaxBytes)return false;
    uint64_t iova=0;
    // Contract: acquire failures must be unwound by drain, even partial mappings.
    acquired=true;
    if(!hw.acquire(hw.context,owner,r,layout,&iova)||!iova||(iova&0x3fffu)||
       iova>(1ull<<32)-layout.handle.bytes)return false;
    shape=layout;base=uint32_t(iova);
    setup(r);
    return true;
}
bool Ife680::submit(){
    if(!configured||bad||!count||active)return false;
    const LQLease& ticket=pending[head];
    if(!hw.sync(hw.context,ticket.slot,true))return false;
    const uint32_t y=base+shape.slotBytes*ticket.slot;
    hw.write(hw.context,Block::Ife,0xe04,y);
    hw.write(hw.context,Block::Ife,0xf04,y+shape.stride*shape.height);
    hw.write(hw.context,Block::Ife,0xe00,1);
    hw.write(hw.context,Block::Ife,0xf00,1);
    hw.write(hw.context,Block::Csid,0x300,(1u<<31)|raw10);
    hw.write(hw.context,Block::Csid,0x304,1);
    active=hw.admit(hw.context,ticket);
    return active;
}
bool Ife680::queue(const LQLease& ticket){
    if(!configured||bad||ticket.slot>=LQSlots||!ticket.sequence||ticket.reserved||
       ticket.generation!=shape.handle.generation||count>=LQSlots)return false;
    for(unsigned n=0;n<count;n++)if(pending[(head+n)%LQSlots].slot==ticket.slot)return false;
    pending[(head+count)%LQSlots]=ticket;
    ++count;
    return active||submit();
}
Result Ife680::finish(LQLease armed,uint32_t y,uint32_t uv,bool error,LQLease& ticket,uint32_t& bytes){
    ticket={};bytes=0;
    if(!active||bad||!count||armed.reserved||armed.generation!=shape.handle.generation)return Result::Invalid;
    auto current=pending[head];
    if(armed.sequence!=current.sequence||armed.slot!=current.slot)return Result::Invalid;
    const uint32_t expected=base+shape.slotBytes*current.slot;
    if(error||expected!=y||uv!=expected+shape.stride*shape.height||
       !hw.sync(hw.context,current.slot,false)){
        bad=true;return Result::Fault;
    }
    active=false;head=(head+1)%LQSlots;--count;
    if(count&&!submit()){bad=true;return Result::Fault;}
    ticket=current;bytes=shape.frameBytes;
    return Result::Ok;
}
bool Ife680::retire(){
    if(configured){
        hw.write(hw.context,Block::Csid,0xb0,0);
        hw.write(hw.context,Block::Csid,0x304,0);
        hw.write(hw.context,Block::Csid,0x300,0);
        hw.write(hw.context,Block::Ife,0xe00,0);
        hw.write(hw.context,Block::Ife,0xf00,0);
    }
    configured=active=false;
    if(acquired&&!hw.drain(hw.context))bad=true;
    acquired=false;
    head=count=base=0;shape={};
    return !bad;
}
bool Ife680::armed(const Route& r)const{
    return configured&&!bad&&count==LQSlots&&active&&r.sensor.master==shape.sensor;
}
Receiver Ife680::receiver(){
    return {this,[](void *p){
        auto& t=*static_cast<Ife680*>(p);
        return !t.bad&&t.hw.usable&&t.hw.acquire&&t.hw.drain&&t.hw.sync&&t.hw.admit&&t.hw.write?
            t.hw.usable(t.hw.context)&3u:0u;
    },[](void *p,const void *owner,const Route& r,const Layout& s){return static_cast<Ife680*>(p)->prepare(owner,r,s);},
    [](void *p,const LQLease& l){return static_cast<Ife680*>(p)->queue(l);},
    [](void *p,const Layout&){return static_cast<Ife680*>(p)->retire();}};
}
} // namespace liuqin_camera
