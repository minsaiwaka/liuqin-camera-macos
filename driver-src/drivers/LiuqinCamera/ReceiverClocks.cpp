// SPDX-License-Identifier: GPL-2.0-only
// SM8475 (liuqin), full IFE0. Clock data: camcc-sm8450.c, liuqin
// media-stack 0009/0010. Only the receiver gates and RCGs are borrowed.
// GCC, power domains, bus votes, PLLs and CCI belong to upstream owners.
#include "Sm8475.h"
namespace liuqin_camera {
namespace {
using W=Window;
constexpr unsigned on=1u<<31, mask=on|1, fields=0x10371f;
constexpr unsigned vote=2097152;
constexpr unsigned gccBranches[]={4,0x20,0x10},domains[]={0x131dc,0x11004};
constexpr unsigned plls[]={0,0x3000},sensorBranches[]={0x131ac,0x13164,0x13144};
constexpr unsigned phys[]={0x150fc,0x15120,0x15140,0x15168,0x15188,0x151a8};
struct Branch { unsigned enable,source,config; };
// All clocks start with a validated 1200 MHz PLL0 and an already-voted
// PLL3. The hardware selects one receiver lane block for each camera.
constexpr Branch common[]={
    {0x1316c,0x10018,0x105},  // CPAS fast AHB 400 MHz
    {0x11048,0x10018,0x105},  // IFE fast AHB, same source
    {0x11038,0x11018,0x601},  // CPAS IFE0
    {0x11030,0x11018,0x601},  // IFE0
    {0x1318c,0x13174,0x104},  // CSID 480 MHz
    {0x15100,0x1104c,0x104},  // CSID CPHY_RX 480 MHz
};
constexpr Branch port[2][2]={
    {{0x1513c,0x15124,0x301},{0x15140,0x1104c,0x104}},
    {{0x15164,0x1514c,0x301},{0x15168,0x1104c,0x104}}
};
constexpr bool validPll(unsigned hz,unsigned l,unsigned alpha){
    // PLL3 out_even has a /2 divider. Accept one fractional step.
    if(hz!=594000000&&hz!=675000000&&hz!=727000000)return false;
    const uint64_t actual=19200000ULL*(((l&65535u)<<16)|(alpha&65535u));
    const uint64_t target=uint64_t(hz)*131072;
    return actual+19200000>=target&&actual<=target+19200000;
}
static_assert(validPll(594000000,61,0xe000)&&validPll(675000000,70,0x5000));
}
bool Sm8475::roots(unsigned hz)const{
    if(!io.read)return false;
    for(unsigned off:gccBranches)
        if((get(W::Gcc,off)&mask)!=1)return false;
    for(unsigned off:domains)
        if((get(W::Cam,off)&mask)!=on)return false;
    for(unsigned off:plls){
        const auto mode=get(W::Cam,off);
        if(mode==~0u||!(mode&on))return false;
    }
    if((get(W::Cam,0x10)&65535)!=62||(get(W::Cam,0x14)&65535)!=0x8000||
       ((get(W::Cam,0x18)>>10)&255)!=0x21||((get(W::Cam,0x3018)>>10)&15)!=1||
       !validPll(hz,get(W::Cam,0x3010),get(W::Cam,0x3014)))return false;
    // SensorControl already holds CAMNOC, slow AHB and CCI0.
    for(unsigned off:sensorBranches)
        if((get(W::Cam,off)&mask)!=1)return false;
    return (get(W::Cam,0x13198)&fields)==0x100203&&
           (get(W::Cam,0x10038)&fields)==0x20e&&
           (get(W::Cam,0x13130)&fields)==0x10021f;
}
bool Sm8475::receiverReady()const{
    if(!receiver||unsafe||!roots(receiverHz))return false;
    auto ready=[&](const Branch& b){
        return (get(W::Cam,b.enable)&mask)==1&&!(get(W::Cam,b.source)&3)&&
            (get(W::Cam,b.source+4)&fields)==(b.config|0x100000);
    };
    for(const auto& b:common)if(!ready(b))return false;
    for(const auto& b:port[receiverPort])if(!ready(b))return false;
    return true;
}
bool Sm8475::claimReceiver(const Route& r,const ReceiverGrant& g){
    if(unsafe||receiver||active||size||!io.delay||!io.write||!g.exclusive||!g.drained||
       g.ahbAvg<vote||g.ahbPeak<g.ahbAvg||g.hfAvg<vote||g.hfPeak<g.hfAvg||
       r.sensor.master>1||r.sensor.controller||r.csi!=2u+r.sensor.master||r.lanes!=4||
       r.linkHz!=(r.sensor.master?Main:Selfie).linkHz||!roots(g.ifeHz))return false;
    // Avoid reparenting a shared root while another PHY is active.
    for(unsigned off:phys){
        if(get(W::Cam,off)&1)return false;
    }
    auto idle=[&](const Branch& b){
        return !(get(W::Cam,b.enable)&1)&&!(get(W::Cam,b.source)&3)&&
               get(W::Cam,b.source+4)!=~0u;
    };
    for(const auto& b:common)if(!idle(b))return false;
    for(const auto& b:port[r.sensor.master])if(!idle(b))return false;
    receiver=true;receiverPort=r.sensor.master;receiverHz=g.ifeHz;
    auto enable=[&](const Branch& b){return gate(b.enable,b.source,b.config);};
    bool ok=true;
    for(const auto& b:common)if(ok)ok=enable(b);
    for(const auto& b:port[receiverPort])if(ok)ok=enable(b);
    if(ok&&receiverReady())return true;
    releaseReceiver(true);
    return false;
}
bool Sm8475::releaseReceiver(bool fenced){
    if(!receiver)return !unsafe;
    if(unsafe||!fenced||!roots(receiverHz)){unsafe=true;return false;}
    drop();
    receiver=false;receiverPort=receiverHz=0;
    return !unsafe;
}
} // namespace liuqin_camera
