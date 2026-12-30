// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CameraIommu.h"
namespace liuqin_camera {
namespace {
constexpr unsigned polls=1024;
constexpr uint16_t sid(unsigned i){
    return uint16_t((i<4?0x800:0xc00)|((i&3)<<5));
}
struct Guard {
    CameraAllocator& ops;
    bool held;
    Guard(CameraAllocator& a,const CameraLease& l):ops(a),held(ops.lock(ops.context,l)){}
    ~Guard(){if(held)ops.unlock(ops.context);}
    Guard(const Guard&)=delete;
    Guard& operator=(const Guard&)=delete;
};
}
unsigned CameraIommu::available()const{
    if(broken||!hw.available||!hw.take||!hw.idle||!hw.lock||!hw.unlock||!hw.clean||!hw.drop)return 0;
    return hw.available(hw.context)&3u;
}
bool CameraIommu::check()const{
    ArmSmmu4KStreamResult s{};
    return ArmSmmu4KCheckFaultedStreams(&lease.io,streams,8,lease.bank,&s)==ArmSmmu4KSuccess&&
        s.streams_verified==8;
}
bool CameraIommu::acquire(const Route& r,unsigned *rate){
    if(owned||!rate||r.sensor.master>1||!(available()&(1u<<r.sensor.master)))return false;
    lease={};*rate=0;
    if(!hw.take(hw.context,r,lease,rate))return false;
    owned=true;
    const auto& io=lease.io;
    if(*rate==400000000&&lease.handlers&&lease.bank<=255&&lease.asid<=65535&&
       io.read32&&io.read64&&io.write32&&io.write64&&io.barrier&&hw.idle(hw.context)){
        for(unsigned i=0;i<8;i++)streams[i]={lease.slots[i],sid(i)};
        bool isolated=false;
        {
            Guard guard(hw,lease);
            isolated=guard.held&&check();
        }
        // Poll clock branches outside the shared SMMU lock. No translation
        // is enabled until attach() checks the streams again under lock.
        if(isolated&&clocks.claimReceiver(r,lease.grant))return true;
    }
    drop(true);
    return false;
}
bool CameraIommu::attach(const ArmSmmu4KConfig& c,const ArmSmmu4KResult& r,const uint64_t *pt){
    if(!owned||active||broken||!pt||c.input_bits!=32||c.output_bits!=36||!c.table_physical||
       c.table_physical!=r.root_physical||r.start_level!=1||r.upper_region||
       !r.table_pages||r.table_pages>16||!r.leaf_pages||r.leaf_pages!=c.leaf_budget||
       !clocks.receiverReady()||!hw.idle(hw.context)||!hw.clean(hw.context,pt,4096*r.table_pages))return false;
    Guard guard(hw,lease);
    if(!guard.held||!check())return false;
    context={};
    context.lower=&c;context.lower_tables=&r;
    context.asid=lease.asid;context.coherent_walk=lease.coherent?1u:0u;
    ArmSmmu4KProgramResult p{};
    auto& io=lease.io;
    auto status=ArmSmmu4KProgramDisabledContext(&io,lease.bank,&context,polls,&p);
    if(status!=ArmSmmu4KSuccess){
        // No automatic retry on a partly programmed or busy bank.
        if(p.writes&&p.must_retain_tables)broken=true;
        return false;
    }
    active=true;
    routes={};
    ArmSmmu4KStreamResult s{};
    if(!p.enabled||!p.tlb_synchronized||!p.readback_valid||
       ArmSmmu4KAttachStreams(&io,&routes,streams,8,lease.bank,&context,&s)!=ArmSmmu4KSuccess||
       !routes.attached||s.streams_verified!=8||routes.poisoned){
        broken=true;return false;
    }
    return true;
}
bool CameraIommu::detach(){
    if(!owned||broken)return false;
    if(!active)return true;
    if(!clocks.receiverReady()||!hw.idle(hw.context)){broken=true;return false;}
    Guard guard(hw,lease);
    ArmSmmu4KStreamResult s{};
    ArmSmmu4KProgramResult p{};
    auto& io=lease.io;
    if(!guard.held||ArmSmmu4KObserveStreams(&io,&routes,&context,&s)!=ArmSmmu4KSuccess||
       ArmSmmu4KFaultStreams(&io,&routes,&s)!=ArmSmmu4KSuccess||
       s.streams_faulted!=8||!check()||
       ArmSmmu4KDisableOwnedContext(&io,lease.bank,&context,polls,&p)!=ArmSmmu4KSuccess||
       !p.disabled_verified||!p.tlb_synchronized||p.must_retain_tables){
        broken=true;return false;
    }
    active=false;context={};routes={};
    return true;
}
bool CameraIommu::drop(bool safe){
    if(!owned)return !broken;
    if(active&&!broken&&!detach())broken=true;
    if(!safe||active)broken=true;
    if(!clocks.releaseReceiver(!broken))broken=true;
    if(!hw.drop(hw.context,!broken))broken=true;
    if(!broken){lease={};context={};routes={};}
    owned=false;
    return !broken;
}
CameraDomain CameraIommu::domain(){
    return {this,
        [](void *x){return self(x).available();},
        [](void *x,const Route& r,unsigned *rate){return self(x).acquire(r,rate);},
        [](void *x,const ArmSmmu4KConfig& c,const ArmSmmu4KResult& r,const uint64_t *p){
            return self(x).attach(c,r,p);
        },
        [](void *x){return self(x).detach();},
        [](void *x,bool safe){return self(x).drop(safe);}};
}
} // namespace liuqin_camera
