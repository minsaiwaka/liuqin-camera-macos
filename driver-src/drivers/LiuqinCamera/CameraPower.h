// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475.h"

namespace liuqin_camera {
// SM8475 CAM_CC, not the SM8750 sequence. See qcom/camcc-sm8450.c and
// qcom/gdsc.c. Called under CameraGcc's owner; no voltage or PLL programming.
enum class PowerTarget : unsigned { Observe, Control, Capture };
enum class PowerStatus : unsigned { Ok, Invalid, Clocks, Busy, Unknown, Timeout, Changed };
class CameraPower final {
    Registers io;
    static constexpr unsigned titan=0x131dc,ife=0x11004;
    static constexpr uint32_t timing=0x22f000, waitMask=0xfff000, retain=1u<<11;
    static constexpr uint32_t on=1u<<31, collapse=1u, up=1u<<16, down=1u<<15;
    static constexpr uint32_t state=on|7u; // PWR_ON, SW_OVERRIDE, HW_CONTROL, SW_COLLAPSE
    unsigned held=0;
    uint32_t original[2]={};
    bool used=false,blocked=false;
    uint32_t read(unsigned r)const{return io.read(io.ctx,Window::Cam,r);}
    void write(unsigned r,uint32_t v){io.write(io.ctx,Window::Cam,r,v);}
    bool clocks()const{
        for(unsigned i=0;i<4;i++){
            constexpr unsigned reg[]={4,0x20,0x10,0x18};
            if((io.read(io.ctx,Window::Gcc,reg[i])&(on|1u))!=(i<2?1u:on))return false;
        }
        return true;
    }
    static bool idle(uint32_t v){return (v&state)==collapse;}
    bool childrenOff()const{
        constexpr unsigned subs[]={0x10004,0x10078,0x100d0,ife,0x12004,0x12050,0x13050,0x13098};
        for(auto reg:subs)if(!idle(read(reg)))return false;
        return true;
    }
    bool stable(unsigned r,bool enabled)const{
        const uint32_t cfg=read(r+4);
        return cfg!=~0u&&(cfg&(enabled?up:down))&&
               (read(r)&state)==(enabled?on:collapse);
    }
    bool wait(unsigned r,bool enabled){
        for(unsigned i=0;i<1000;i++){
            if(stable(r,enabled)){io.delay(io.ctx,1);return stable(r,enabled);}
            io.delay(io.ctx,2);
        }
        return false;
    }
    PowerStatus acquire(unsigned i){
        const unsigned r=i?ife:titan;
        const auto before=read(r);
        if(!idle(before)||!clocks())return PowerStatus::Busy;
        // Preserve the 2/2/15 wait configuration observed on liuqin. Refuse
        // an unknown hardware layout rather than overwriting timing fields.
        if((before&waitMask)!=timing||read(r+4)==~0u)return PowerStatus::Unknown;
        if(i&&!stable(titan,true))return PowerStatus::Changed;
        if(read(r)!=before)return PowerStatus::Changed;
        original[i]=before;
        held|=1u<<i;
        write(r,before&~collapse);
        if(!wait(r,true))return PowerStatus::Timeout;
        const auto active=read(r);
        if((active&~on)!=(before&~collapse))return PowerStatus::Changed;
        if(!(active&retain))write(r,active|retain);
        if(read(r)!=(active|retain)||!stable(r,true))return PowerStatus::Changed;
        return PowerStatus::Ok;
    }
    bool release(unsigned i){
        const unsigned r=i?ife:titan;
        if(!clocks()||(!i&&!childrenOff())||(i&&!stable(titan,true)))return false;
        uint32_t v=read(r);
        if((v&~(on|retain|collapse))!=(original[i]&~(retain|collapse)))return false;
        if(v&collapse)return v==original[i]&&stable(r,false);
        if((v&state)!=on||!stable(r,true))return false;
        if((original[i]&retain)&&!(v&retain))return false;
        write(r,v|collapse);
        if(!wait(r,false))return false;
        v=read(r);
        if((v&~retain)!=(original[i]&~retain))return false;
        if(v!=original[i])write(r,original[i]);
        return read(r)==original[i]&&stable(r,false);
    }
public:
    explicit CameraPower(Registers regs):io(regs){}
    CameraPower(const CameraPower&)=delete;
    CameraPower& operator=(const CameraPower&)=delete;
    unsigned mask()const{return held;}
    PowerStatus begin(PowerTarget target){
        if(used||blocked)return PowerStatus::Busy;
        used=true;
        if(target==PowerTarget::Observe)return PowerStatus::Ok;
        if((target!=PowerTarget::Control&&target!=PowerTarget::Capture)||
           !io.read||!io.write||!io.delay)return PowerStatus::Invalid;
        if(!clocks())return PowerStatus::Clocks;
        if(!idle(read(titan))||!childrenOff())return PowerStatus::Busy;
        auto result=acquire(0);
        if(result==PowerStatus::Ok&&target==PowerTarget::Capture)result=acquire(1);
        return result;
    }
    // On an uncertain transition keep both the control clocks and the
    // unresolved domain. The next owner must never inherit an unsafe bus.
    bool finish(bool drained){
        if(blocked)return false;
        if(!held)return drained;
        blocked=true;
        if(!drained)return false;
        for(unsigned i=2;i;--i){
            const auto bit=1u<<(i-1);
            if((held&bit)&&!release(i-1))return false;
            held&=~bit;
        }
        blocked=false;
        return true;
    }
};
}
