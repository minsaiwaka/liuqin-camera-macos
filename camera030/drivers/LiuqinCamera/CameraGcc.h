// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475.h"
#if defined(_MSC_VER) && !defined(__clang__)
#include <atomic>
#endif

namespace liuqin_camera {
// One control-clock owner across the boot probe and CameraBoard. The board
// must explicitly delegate the two GCC branches. This does not arbitrate
// with an unrelated platform driver or grant any power/AXI votes.
enum class ControlAccess : unsigned { Observe, Exclusive };
enum class ControlResult : unsigned { Ok, Busy, Invalid, Traffic, Timeout, Changed, Unsafe };
class CameraGcc final {
    Registers io;
#if defined(_MSC_VER) && !defined(__clang__)
    inline static std::atomic_flag occupied=ATOMIC_FLAG_INIT;
    static bool take(){return !occupied.test_and_set(std::memory_order_acquire);}
    static void release(){occupied.clear(std::memory_order_release);}
#else
    static unsigned occupied;
    static bool take(){return !__atomic_exchange_n(&occupied,1u,__ATOMIC_ACQ_REL);}
    static void release(){__atomic_store_n(&occupied,0u,__ATOMIC_RELEASE);}
#endif
    unsigned borrowed=0;
    bool held=false,poisoned=false;
    static constexpr unsigned branch(unsigned n){return n==0?4:0x20;}
    static constexpr bool running(uint32_t v){return (v&0x80000001u)==1;}
    uint32_t read(unsigned r)const{return io.read(io.ctx,Window::Gcc,r);}
    bool quiet()const{
        // Never force HF or SF on. Both data paths must be gated before
        // changing ownership of control clocks, including during rollback.
        const auto hf=read(0x10),sf=read(0x18);
        return (hf&0x80000001u)==0x80000000u&&(sf&0x80000001u)==0x80000000u;
    }
    bool poll(unsigned r,bool on)const{
        for(unsigned i=0;i<250;i++){
            const auto v=read(r);
            if(v==~0u)return false;
            // CLK_OFF can remain clear if another hardware vote is active.
            if(on?running(v):!(v&1))return true;
            io.delay(io.ctx,2);
        }
        return false;
    }
    ControlResult enable(){
        const auto ahb=read(4),xo=read(0x20);
        if(ahb==~0u||xo==~0u)return ControlResult::Invalid;
        if(running(ahb)&&running(xo))return ControlResult::Ok;
        if(!io.write||!io.delay)return ControlResult::Invalid;
        if(!quiet())return ControlResult::Traffic;
        for(unsigned i=0;i<2;i++){
            const auto r=branch(i),v=read(r);
            if(v==~0u)return ControlResult::Invalid;
            if((v&1)!=((i?xo:ahb)&1))return ControlResult::Changed;
            if(!(v&1)){
                if(!quiet())return ControlResult::Traffic;
                borrowed|=1u<<i;
                io.write(io.ctx,Window::Gcc,r,v|1u);
            }
            if(!poll(r,true))return ControlResult::Timeout;
        }
        return running(read(4))&&running(read(0x20))?
            ControlResult::Ok:ControlResult::Changed;
    }
public:
    explicit CameraGcc(Registers r):io(r){}
    CameraGcc(const CameraGcc&)=delete;
    CameraGcc& operator=(const CameraGcc&)=delete;
    ControlResult begin(ControlAccess access){
        if(!io.read||(access!=ControlAccess::Observe&&access!=ControlAccess::Exclusive))
            return ControlResult::Invalid;
        if(held||poisoned||!take())
            return ControlResult::Busy;
        held=true;
        if(access==ControlAccess::Observe)return ControlResult::Ok;
        const auto result=enable();
        if(result!=ControlResult::Ok&&!finish(true))return ControlResult::Unsafe;
        return result;
    }
    unsigned mask()const{return borrowed;}
    // Keep ownership on an unverified stop. No path may restart a failed
    // domain or cut a clock underneath a pending transfer this boot.
    bool finish(bool drained){
        if(poisoned)return false;
        if(!held)return true;
        poisoned=true;
        if(!drained)return false;
        for(unsigned n=2;n>0;n--){
            const auto bit=1u<<(n-1);
            if(!(borrowed&bit))continue;
            if(!quiet())return false;
            const auto r=branch(n-1),v=read(r);
            if(v==~0u)return false;
            if(v&1)io.write(io.ctx,Window::Gcc,r,v&~1u);
            if(!poll(r,false))return false;
            borrowed&=~bit;
        }
        held=poisoned=false;
        release();
        return true;
    }
};
}
