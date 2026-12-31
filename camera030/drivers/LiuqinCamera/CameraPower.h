// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475.h"

namespace liuqin_camera {
// SM8475 CAM_CC, not the SM8750 sequence. See qcom/camcc-sm8450.c and
// qcom/gdsc.c. Called under CameraGcc's owner; no voltage or PLL programming.
enum class PowerTarget : unsigned { Observe, Control, Capture };
enum class PowerStatus : unsigned { Ok, Invalid, Clocks, Busy, Unknown, Timeout, Changed };
struct PowerReadback {
    // Unreached checkpoints stay invalid. Never reread CAM_CC after dropping XO.
    uint32_t cold=~0u,awake=~0u,retained=~0u,last=~0u,cfg=~0u;
};
class CameraPower final {
    Registers io;
    static constexpr unsigned titan=0x131dc,ife=0x11004;
    static constexpr uint32_t timing=0x22f000, waitMask=0xfff000, retain=1u<<11;
    static constexpr uint32_t on=1u<<31, collapse=1u, up=1u<<16, down=1u<<15;
    static constexpr uint32_t state=on|7u; // PWR_ON, SW_OVERRIDE, HW_CONTROL, SW_COLLAPSE
    unsigned held=0;
    PowerReadback trace[2];
    uint32_t activeWord[2]={};
    bool requestedRetention[2]={};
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
    static constexpr unsigned otherChildren[]={0x10004,0x10078,0x100d0,0x12004,0x12050,0x13050,0x13098};
    bool childrenOff()const{
        if(!idle(read(ife)))return false;
        for(auto reg:otherChildren)if(!idle(read(reg)))return false;
        return true;
    }
    bool stable(unsigned r,bool enabled)const{
        const uint32_t cfg=read(r+4);
        return cfg!=~0u&&(cfg&(enabled?up:down))&&
               (read(r)&state)==(enabled?on:collapse);
    }
    bool wait(unsigned r,bool enabled){
        for(unsigned i=0;i<1000;i++){
            if(stable(r,enabled)){
                io.delay(io.ctx,1);
                if(stable(r,enabled))return true;
            }
            io.delay(io.ctx,2);
        }
        return false;
    }
    bool isolated(unsigned i)const{
        if(!i)return childrenOff();
        if(!stable(titan,true)||read(titan)!=activeWord[0])return false;
        for(unsigned reg:otherChildren)if(!idle(read(reg)))return false;
        return true;
    }
    PowerStatus acquire(unsigned i,const PowerReadback *previous=nullptr){
        const unsigned r=i?ife:titan;
        const auto before=read(r);
        if(!idle(before)||!clocks())return PowerStatus::Busy;
        // Preserve the 2/2/15 wait configuration observed on liuqin. Refuse
        // an unknown hardware layout rather than overwriting timing fields.
        if((before&waitMask)!=timing||read(r+4)==~0u)return PowerStatus::Unknown;
        if(!isolated(i)||(previous&&before!=previous->cold))return PowerStatus::Changed;
        if(read(r)!=before)return PowerStatus::Changed;
        auto& log=trace[i];
        log.cold=before;
        held|=1u<<i;
        write(r,before&~collapse);
        if(!wait(r,true))return PowerStatus::Timeout;
        // The cold word is the off-state restore target, not an on-state
        // register image. Check the wait fields, all low control bits, power
        // and retention, then pin the entire live word for this transaction.
        const auto active=log.awake=read(r);
        const auto expected=(before&~collapse)|on;
        if(((active^expected)&(on|waitMask|0xfffu))||
           !clocks()||!stable(r,true)||read(r)!=active)return PowerStatus::Changed;
        activeWord[i]=active;
        if((previous&&active!=previous->awake)||!isolated(i)||read(r)!=active)
            return PowerStatus::Changed;
        if(!(active&retain)){
            requestedRetention[i]=true;
            write(r,active|retain);
        }
        log.retained=read(r);
        if(log.retained!=(active|retain)||(previous&&log.retained!=previous->retained)||
           !clocks()||!isolated(i)||!stable(r,true)||read(r)!=log.retained)
            return PowerStatus::Changed;
        activeWord[i]=log.retained;
        return PowerStatus::Ok;
    }
    bool release(unsigned i){
        const unsigned r=i?ife:titan;
        if(!clocks()||!isolated(i))return false;
        auto& log=trace[i];
        const auto original=log.cold;
        log.cfg=read(r+4);
        uint32_t v=log.last=read(r);
        if(v&collapse)return v==original&&stable(r,false);
        if((v&state)!=on||!stable(r,true))return false;
        // Failed acquisition may have stopped before or during the retain
        // write. Never clear a bit set by someone else or undo a changed
        // wait configuration. Refuse to collapse on a live-word mismatch.
        const auto owned=activeWord[i]?activeWord[i]:((original&~collapse)|on);
        if(v!=owned&&!(requestedRetention[i]&&v==(owned|retain)))return false;
        if(!clocks()||!isolated(i)||read(r)!=v)return false;
        write(r,v|collapse);
        const bool off=wait(r,false);
        log.cfg=read(r+4);
        v=log.last=read(r);
        if(!off)return false;
        if(v!=original){
            if(!requestedRetention[i]||v!=(original|retain)||!clocks()||
               !stable(r,false)||read(r)!=v)return false;
            write(r,v&~retain);
            log.last=read(r);
        }
        return log.last==original&&stable(r,false)&&read(r)==original&&clocks()&&isolated(i);
    }
    PowerStatus acquireForCapture(unsigned i){
        const auto status=acquire(i);
        if(status!=PowerStatus::Ok)return status;
        const auto first=trace[i];
        if(first.awake==((first.cold&~collapse)|on))return PowerStatus::Ok;
        // Only bits 24..30 could differ here. Do not infer a meaning from
        // their values. Before enabling a child or DMA, require a complete
        // reversible transition and the SAME cold, awake and retained words
        // on this domain in the same exclusive clock epoch. No retry after
        // a failure, no state shared between Titan and IFE or across boots.
        if(!release(i)){
            blocked=true;
            return PowerStatus::Changed;
        }
        held&=~(1u<<i);
        requestedRetention[i]=false;
        activeWord[i]=0;
        trace[i]={};
        return acquire(i,&first);
    }
public:
    explicit CameraPower(Registers regs):io(regs){}
    CameraPower(const CameraPower&)=delete;
    CameraPower& operator=(const CameraPower&)=delete;
    unsigned mask()const{return held;}
    const PowerReadback& titanReadback()const{return trace[0];}
    PowerStatus begin(PowerTarget target){
        if(used||blocked)return PowerStatus::Busy;
        used=true;
        if(target==PowerTarget::Observe)return PowerStatus::Ok;
        if((target!=PowerTarget::Control&&target!=PowerTarget::Capture)||
           !io.read||!io.write||!io.delay)return PowerStatus::Invalid;
        if(!clocks())return PowerStatus::Clocks;
        if(!idle(read(titan))||!childrenOff())return PowerStatus::Busy;
        if(target==PowerTarget::Control)return acquire(0);
        auto result=acquireForCapture(0);
        if(result==PowerStatus::Ok)result=acquireForCapture(1);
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
