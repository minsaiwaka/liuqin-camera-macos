// SPDX-License-Identifier: GPL-2.0-only
// SM8475 register layout: clk/qcom/{camcc-sm8450,clk-alpha-pll,gdsc}.c,
// pinctrl/qcom/pinctrl-sm8450.c. No changes to shared PLLs or GDSCs.
#include "Sm8475.h"
#include "CameraGcc.h"
namespace liuqin_camera {
#if !defined(_MSC_VER) || defined(__clang__)
unsigned CameraGcc::occupied=0;
#endif
namespace {
using W=Window;
constexpr unsigned hwControl=1u<<20, muxMask=0x371f|hwControl, out=1u<<9, halted=1u<<31;
constexpr unsigned cci=0x13144, axi=0x131ac, ahb=0x13164;
constexpr unsigned mclk2=0x15050,mclk5=0x150a4;
constexpr bool live(uint32_t v){return (v&(halted|1u))==1;}
}
Stage Sm8475::inspect()const{
    if(!io.read||!live(get(W::Gcc,4))||!live(get(W::Gcc,0x20)))return Stage::Gcc;
    // The liuqin SM8475 power domains use GDSCR.PWR_ON. The adjacent
    // CFG_GDSCR transition indicators can retain an earlier state.
    const auto titan=get(W::Cam,0x131dc);
    if((titan&0x80000001u)!=0x80000000u)return Stage::Titan;
    // 19.2 MHz * (62 + 0.5), PLL0 even postdivider /2. No cold PLL
    // programming without a verified power-domain and bandwidth handoff.
    if(!controlOnly){
        const auto pll=get(W::Cam,0);
        if(pll==~0u||!(pll&(1u<<31))||(get(W::Cam,0x10)&0xffff)!=62||
           (get(W::Cam,0x14)&0xffff)!=0x8000||((get(W::Cam,0x18)>>10)&15)!=1)
            return Stage::Source;
    }else{
        // CCI reads use the TCXO entries of the three SM8450 RCG tables.
        // Do not borrow a running receiver's AXI or AHB clocks.
        if((get(W::Cam,axi)|get(W::Cam,ahb))&1)return Stage::Occupied;
    }
    if((get(W::Cam,cci)|get(W::Cam,mclk2)|get(W::Cam,mclk5))&1)return Stage::Occupied;
    return Stage::Ok;
}
bool Sm8475::wait(W w,unsigned reg,uint32_t mask,uint32_t expected){
    for(unsigned n=0;n<500;n++){
        if((get(w,reg)&mask)==expected)return true;
        io.delay(io.ctx,2);
    }
    return false;
}
bool Sm8475::keep(W w,unsigned reg,uint32_t mask,bool update){
    if(size==sizeof undo/sizeof undo[0])return fail(Stage::Restore);
    const unsigned v=get(w,reg);
    if(v==~0u)return fail(Stage::Gate);
    undo[size++]={w,reg,mask,v&mask,update};
    return true;
}
bool Sm8475::gate(unsigned branch,unsigned source,unsigned cfg){
    if(source!=0x10034)cfg|=hwControl;  // SM8475 only. Slow AHB uses software control.
    const auto cur=get(W::Cam,branch),cmd=get(W::Cam,source),old=get(W::Cam,source+4);
    if(cur==~0u||old==~0u||(cmd&3u))return fail(Stage::Gate);
    if(cur&1)return (live(cur)&&(old&muxMask)==cfg)||fail(Stage::Occupied);
    if((old&muxMask)!=cfg){
        if(!keep(W::Cam,source+4,muxMask,true))return false;
        put(W::Cam,source+4,(old&~muxMask)|cfg);
        put(W::Cam,source,cmd|1);
        if(!wait(W::Cam,source,1,0)||(get(W::Cam,source+4)&muxMask)!=cfg)return fail(Stage::Timeout);
    }
    if(!keep(W::Cam,branch,1))return false;
    put(W::Cam,branch,cur|1);
    return wait(W::Cam,branch,halted|1,1)||fail(Stage::Timeout);
}
bool Sm8475::pin(unsigned gpio,unsigned mode,bool low){
    unsigned reg=gpio*4096;
    const auto ctl=get(W::Tlmm,reg);
    if((ctl&out)||((ctl&0x3c)&&(ctl&0x3c)!=(mode&0x3c))||(get(W::Tlmm,reg+8)&1))return fail(Stage::Pin);
    if(low){
        if(!keep(W::Tlmm,reg+4,2))return false;
        put(W::Tlmm,reg+4,0);
    }
    if(!keep(W::Tlmm,reg,0x3ff))return false;
    put(W::Tlmm,reg,(ctl&~0x3ffu)|mode);
    return (get(W::Tlmm,reg)&0x3ff)==mode||fail(Stage::Pin);
}
bool Sm8475::claim(const Pins& p,unsigned *rate){
    if(active||receiver||unsafe||!rate||!io.delay||!io.rail||!io.write||!io.ready||
       (&p!=&frontPins && &p!=&rearPins))return false;
    fault=inspect();
    if(fault!=Stage::Ok)return false;
    active=&p;
    // Check the clock roots against the board rates. HID field is 2*div-1.
    if(!gate(axi,0x13194,controlOnly?1:0x203)||!gate(ahb,0x10034,controlOnly?1:0x20e)||
       !gate(cci,0x1312c,controlOnly?1:0x21f)||
       !keep(W::Cci,0xc04,~0u)||!pin(p.reset,out,true)||!pin(p.dvdd,out,true)||
       !pin(p.avdd,out,true)||!pin(p.cciPinA,7,false)||!pin(p.cciPinB,7,false)||
       !pin(p.mclk,0x44,false)){
        drop();return false;
    }
    *rate=controlOnly?SensorClock:CCIClock;
    return true;
}
bool Sm8475::output(unsigned gpio,bool high){
    if(!active||(gpio!=active->reset&&gpio!=active->dvdd&&gpio!=active->avdd))return false;
    const unsigned v=high?2:0,reg=4096*gpio+4;
    put(W::Tlmm,reg,v);
    return (get(W::Tlmm,reg)&2)==v||fail(Stage::Pin);
}
bool Sm8475::mclk(unsigned n,unsigned hz,bool enable){
    if(!active||hz!=SensorClock||n!=(active==&frontPins?5u:2u))return false;
    const unsigned reg=n==5?mclk5:mclk2;
    if(enable)return gate(reg,reg-0x18,1);
    put(W::Cam,reg,get(W::Cam,reg)&~1u);
    return wait(W::Cam,reg,1,0)||fail(Stage::Timeout);
}
void Sm8475::drop(){
    // Restore only the fields borrowed, in reverse dependency order.
    while(size){
        const auto s=undo[--size];
        auto v=get(s.reg,s.off);
        if(v==~0u){unsafe=true;continue;}
        put(s.reg,s.off,(v&~s.mask)|s.old);
        if(s.update){
            put(s.reg,s.off-4,get(s.reg,s.off-4)|1);
            if(!wait(s.reg,s.off-4,1,0))unsafe=true;
        }
        if((get(s.reg,s.off)&s.mask)!=s.old)unsafe=true;
    }
    active=nullptr;
    if(unsafe)fault=Stage::Restore;
}
BoardOps Sm8475::hardware(){
    return {this,
        [](void *x,const Route&,const Pins& p,unsigned *hz){return static_cast<Sm8475*>(x)->claim(p,hz);},
        [](void *x,const Route&,const Pins&){static_cast<Sm8475*>(x)->drop();},
        [](void *x,unsigned p,bool high){return static_cast<Sm8475*>(x)->output(p,high);},
        [](void *x,Vote v,bool on){
            auto& s=*static_cast<Sm8475*>(x);
            if(!s.active||!s.io.rail(s.io.ctx,v,on)){s.unsafe=true;return s.fail(Stage::Power);}
            return true;
        },
        [](void *x,unsigned n,unsigned hz,bool on){return static_cast<Sm8475*>(x)->mclk(n,hz,on);},
        [](void *x,unsigned off){return static_cast<Sm8475*>(x)->get(W::Cci,off);},
        [](void *x,unsigned off,uint32_t val){static_cast<Sm8475*>(x)->put(W::Cci,off,val);},
        [](void *x,unsigned us){auto &s=*static_cast<Sm8475*>(x);s.io.delay(s.io.ctx,us);},
        [](void *x,const Route& r){auto &s=*static_cast<Sm8475*>(x);return !s.controlOnly&&s.io.ready(s.io.ctx,r);}};
}
} // namespace liuqin_camera
