// SPDX-License-Identifier: GPL-2.0-only
// SM8475 / 0.3.0. Lives in the board binary. Serialized by the camera PM
// gate, then (for resource arbitration only) the common APPS SMMU lock.
#pragma once
#include "Sm8475Claim.h"
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
extern "C" int armcpu_spi_attach(uint32_t,bool,void (*)(void *),void *,uint32_t *,uint64_t *) __attribute__((weak_import));
extern "C" int armcpu_spi_mask(uint32_t,bool) __attribute__((weak_import));
namespace {
using namespace liuqin_camera;
IOLock *cameraGate;
unsigned sleeping,usbState;
UsbProof railProof{};
struct Session {
    Session(){IOLockLock(cameraGate);}
    ~Session(){IOLockUnlock(cameraGate);}
};
struct PlatformPower {
    BoardFloor floor;
    BoardClaim claim;
    uint64_t serial,epoch;
    unsigned irq,retained; // bank number + 1, pinned while the IRQ exists
    bool bound,quarantined;
    static constexpr unsigned intid=32+65;
    static PlatformPower& self(void *x){return *static_cast<PlatformPower*>(x);}
    static void fault(void *x){
        // Only installed on a successful exclusive registration of the
        // board's APPS line. Never clear GFSR or reset another DMA master.
        auto& s=self(x);
        __atomic_store_n(&s.irq,3u,__ATOMIC_RELEASE);
        armcpu_spi_mask(intid,true);
    }
    bool listen(){
        if(!armcpu_spi_attach||!armcpu_spi_mask)return false;
        unsigned expected=0;
        if(!__atomic_compare_exchange_n(&irq,&expected,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
            return expected==2;
        uint32_t bits=0;
        if(armcpu_spi_attach(intid,false,fault,this,&bits,nullptr)||(bits&7)!=3){
            __atomic_store_n(&irq,3u,__ATOMIC_RELEASE);
            return false;
        }
        expected=1;
        return __atomic_compare_exchange_n(&irq,&expected,2u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
    bool available()const{
        return !quarantined&&apps&&apps->words&&__atomic_load_n(&irq,__ATOMIC_ACQUIRE)==2&&
               __atomic_load_n(&usbState,__ATOMIC_ACQUIRE)==1&&
               (apps->read(0)&0x40f)==0x406&&!apps->read(0x48);
    }
    bool take(const CameraVotes& v,PowerReceipt& r){
        if(epoch||serial==~0ull||quarantined||sleeping||!cameraGate||!apps||
           __atomic_load_n(&usbState,__ATOMIC_ACQUIRE)!=1||!sm8550_apps_smmu_lock||
           !sm8550_apps_smmu_unlock||IOMapper::gSystem)return false;
        hardware::Map rsc,gcc;
        if(!rsc.bind({0x17a20000,0x10000})||!gcc.bind(ranges[0]))return false;
        const auto gated=[&](){return (gcc.read(0x10)&0x80000003u)==0x80000000u&&
                                      (gcc.read(0x18)&0x80000001u)==0x80000000u;};
        if(!gated()||apps->read(0x48)||(apps->read(0)&0x40f)!=0x406||!listen())return false;
        AppsSmmuLock guard;
        if(!guard.ready()||!available()||!gated())return false;
        PowerReceipt fresh{};
        const unsigned permanent=__atomic_load_n(&retained,__ATOMIC_ACQUIRE);
        if(!claim.select(*apps,fresh,permanent?permanent-1:~0u))return false;
        if(!floor.acquire(v,railProof,fresh,[&](unsigned a,unsigned d){
            return available()&&gated()&&RscAck::send(rsc,[](unsigned us){IODelay(us);},a,d);
        })||!available()||!gated())return false;
        // Power and clocks are requested by this board only. PLL3's
        // actual divider must still be verified after Titan is up.
        fresh.epoch=++serial;
        fresh.ifeHz=594000000;
        fresh.coherent=false; // explicitly clean 4K translation tables
        fresh.globalFaultIrq=__atomic_load_n(&irq,__ATOMIC_ACQUIRE)==2;
        fresh.contextIrq=armcpu_spi_attach&&armcpu_spi_mask;
        fresh.hfBranch=fresh.coldPower=fresh.controls=gated();
        // Four lanes, RAW10, two transfers per clock and CAMSS's 5%
        // timing margin. Both ports fit the 594 MHz source, not 432.
        static_assert(uint64_t(Main.linkHz)*8*105/1000<=594000000);
        static_assert(uint64_t(Selfie.linkHz)*8*105/1000<=594000000);
        fresh.standby=9;
        fresh.rateControl=fresh.coldPower;
        fresh.awake=!sleeping;
        if(!covers(v,fresh))return false;
        epoch=fresh.epoch;bound=false;r=fresh;
        return true;
    }
    bool valid(uint64_t t)const{return t&&t==epoch&&available();}
    bool quiet(uint64_t t)const{return valid(t)&&(!stream||stream->drained());}
    bool commit(uint64_t t,const CameraReservation& r){
        if(bound||!quiet(t)||!claim.same(r))return false;
        PowerReceipt recheck{};
        BoardClaim next{};
        if(!next.select(*apps,recheck,r.bank)||!next.same(r))return false;
        __atomic_store_n(&retained,r.bank+1,__ATOMIC_RELEASE);
        bound=true;
        return true;
    }
    SharedPower api(){
        return {this,
            [](void *x,const CameraVotes& v,PowerReceipt& a){return self(x).take(v,a);},
            [](void *x,uint64_t t){return self(x).valid(t);},
            [](void *x,uint64_t t){return self(x).quiet(t);},
            [](void *x,uint64_t t,const CameraReservation& r){return self(x).commit(t,r);},
            [](void *x,uint64_t t){
                auto& s=self(x);
                if(!s.quiet(t))return false;
                s.epoch=0;s.bound=false;return true;
            },
            [](void *x,uint64_t){self(x).quarantined=true;}};
    }
};
PlatformPower platform{};
}
// The two hooks below execute under the USB driver's own AppsSmmuLock.
extern "C" bool liuqin_camera_bank_reserved(unsigned b){
    return __atomic_load_n(&platform.retained,__ATOMIC_ACQUIRE)==b+1;
}
extern "C" void liuqin_camera_usb_rails(const liuqin_camera::UsbProof *proof){
    const unsigned state=__atomic_load_n(&usbState,__ATOMIC_ACQUIRE);
    if(!proof||!proof->valid()||state==2||
       (state&&(railProof.phy!=proof->phy||railProof.pll!=proof->pll||railProof.xo!=proof->xo))){
        __atomic_store_n(&usbState,2u,__ATOMIC_RELEASE);return;
    }
    railProof=*proof;
    __atomic_store_n(&usbState,1u,__ATOMIC_RELEASE);
}
