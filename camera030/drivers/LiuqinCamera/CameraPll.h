// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475.h"

namespace liuqin_camera {
// SM8475 LUCID_OLE (camcc-sm8450.c, clk-alpha-pll.c). Only transition
// configured, deasserted, software-controlled PLLs between standby and RUN.
// An explicit board grant also permits PLL3's exact 432 -> 594 MHz
// transition in standby. Never change calibration, dividers or voltage.
class CameraPll final {
    Registers io;
    static constexpr unsigned lock=1u<<31,active=1u<<30,resetN=4,outputs=7;
    struct Root {unsigned l,alpha,user;bool borrowed;};
    Root saved[2]={};
    bool used=false,blocked=false,rateGrant=false,changed=false;
    unsigned originalL=0,originalAlpha=0;
    static constexpr unsigned base(unsigned i){return i?0x3000:0;}
    unsigned get(unsigned a)const{return io.read(io.ctx,Window::Cam,a);}
    void put(unsigned a,unsigned v){io.write(io.ctx,Window::Cam,a,v);}
    bool quiet()const{
        constexpr unsigned controls[]={4,0x20},buses[]={0x10,0x18},domains[]={0x131dc,0x11004};
        for(unsigned a:controls)if((io.read(io.ctx,Window::Gcc,a)&(lock|1u))!=1)return false;
        for(unsigned a:buses)if((io.read(io.ctx,Window::Gcc,a)&(lock|1u))!=lock)return false;
        for(unsigned a:domains)if((get(a)&(lock|7u))!=lock)return false;
        constexpr unsigned branches[]={0x13144,0x13164,0x131ac,0x15050,0x150a4,
            0x1316c,0x11048,0x11038,0x11030,0x1318c,0x15100,0x1513c,0x15140,0x15164,0x15168};
        for(unsigned a:branches)if(get(a)&1)return false;
        return true;
    }
    bool same(unsigned i)const{
        const auto b=base(i);
        return get(b+0x10)==saved[i].l&&get(b+0x14)==saved[i].alpha&&
               get(b+0x1c)==5&&get(b+0x20)==0x20485699&&
               get(b+0x24)==0x00182261&&get(b+0x28)==0x82aa299c;
    }
    bool wait(unsigned b,bool ready)const{
        for(unsigned n=0;n<500;n++){
            const unsigned v=get(b);
            if((v&~(lock|active))!=resetN)return false;
            if(ready?(v&lock):!(v&(lock|active)))return true;
            io.delay(io.ctx,2);
        }
        return false;
    }
    bool standby3()const{
        return quiet()&&get(0x3000)==resetN&&get(0x3004)==0&&get(0x3018)==0x400&&
               get(0x302c)==0&&get(0x3030)==3&&get(0x3034)==0x9000&&get(0x3038)==0x34;
    }
    // Qualcomm LUCID_OLE, Linux clk-alpha-pll.c:
    // __alpha_pll_trion_set_rate with LUCID_5LPE latch and ACK bits.
    // Preserve both calibrated L fields. Do not touch a running, voted,
    // unknown or uncalibrated root. A lost write holds the domain for reset.
    bool latch3(unsigned l,unsigned alpha){
        constexpr unsigned latch=1u<<14,ack=1u<<13;
        Root& s=saved[1];
        if(!rateGrant||!standby3()||!same(1)||((s.l^l)&0xffff0000u))return false;
        blocked=true;
        put(0x3010,l);
        if(get(0x3010)!=l||!standby3()||get(0x3014)!=s.alpha)return false;
        put(0x3014,alpha);
        if(get(0x3014)!=alpha||!standby3()||get(0x3010)!=l)return false;
        put(0x3000,resetN|latch);
        io.delay(io.ctx,1);
        const auto status=get(0x3000);
        if(status!=(resetN|latch|ack)){
            if(status==(resetN|latch))put(0x3000,resetN);
            return false;
        }
        put(0x3000,resetN);
        io.delay(io.ctx,100);
        s.l=l;s.alpha=alpha;
        if(!standby3()||!same(1))return false;
        blocked=false;
        return true;
    }
    bool start(unsigned i,unsigned hz){
        const unsigned b=base(i);
        Root& s=saved[i];
        s.l=get(b+0x10);s.alpha=get(b+0x14);s.user=get(b+0x18);
        if(i&&rateGrant&&hz==594000000&&s.l==0x4444002d&&s.alpha==0){
            originalL=s.l;originalAlpha=s.alpha;
            if(!latch3((s.l&0xffff0000u)|61u,0xe000))return false;
            changed=true;
        }
        if(!same(i)||s.l==~0u||s.alpha==~0u||
           (i?!matchesIfePll(hz,s.l,s.alpha):((s.l&65535u)!=62||(s.alpha&65535u)!=0x8000))||
           s.user!=(i?0x400u:0x8400u)||get(b+4)!=0||get(b)!=resetN||
           !quiet()||!same(i)||get(b+0x18)!=s.user||get(b)!=resetN)return false;
        s.borrowed=true;
        put(b+4,1);
        if(!wait(b,true)||get(b+4)!=1||!same(i)||get(b+0x18)!=s.user)return false;
        put(b+0x18,s.user|outputs);
        const auto mode=get(b);
        if((mode&~active)!=(lock|resetN)||get(b+0x18)!=(s.user|outputs)||!quiet())return false;
        put(b,mode|1);
        return (get(b)&~active)==(lock|resetN|1)&&get(b+4)==1&&same(i);
    }
    bool stop(unsigned i){
        auto& s=saved[i];
        if(!s.borrowed)return true;
        const auto b=base(i),mode=get(b),op=get(b+4),user=get(b+0x18);
        if(!quiet()||!same(i)||(mode&~(active|lock|1u))!=resetN||op>1||
           (user!=s.user&&user!=(s.user|outputs))||get(b)!=mode)return false;
        if(mode&1){
            if(op!=1||user!=(s.user|outputs))return false;
            put(b,mode&~1u);
            if(get(b)&1)return false;
        }
        if(get(b+0x18)!=user)return false;
        if(user!=s.user)put(b+0x18,s.user);
        if(get(b+0x18)!=s.user||get(b+4)!=op)return false;
        if(op)put(b+4,0);
        if(!wait(b,false)||get(b+4)!=0||get(b+0x18)!=s.user||!same(i))return false;
        s.borrowed=false;
        return true;
    }
public:
    explicit CameraPll(Registers r):io(r){}
    CameraPll(const CameraPll&)=delete;
    CameraPll& operator=(const CameraPll&)=delete;
    bool begin(unsigned mask,unsigned hz,bool allowRate=false){
        if(allowRate&&(!(mask&8)||hz!=594000000))return false;
        if(used||blocked)return false;
        used=true;
        rateGrant=allowRate;
        if(!mask)return true;
        if((mask&~9u)||!supportedIfeRate(hz)||!io.read||!io.write||!io.delay)return false;
        return (!(mask&1)||start(0,hz))&&(!(mask&8)||start(1,hz));
    }
    bool finish(bool drained){
        if(blocked)return false;
        if(!drained||!stop(1)||(changed&&!latch3(originalL,originalAlpha))||!stop(0)){blocked=true;return false;}
        changed=false;
        return true;
    }
};
}
