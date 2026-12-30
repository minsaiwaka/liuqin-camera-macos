// SPDX-License-Identifier: BSD-2-Clause-Patent
// An awake-epoch allocator for the liuqin APPS SMMU. Only the authorized
// camera slots, their bank and the bank's TLB may be programmed.
#include "CameraReservation.h"
#include "AppsSmmuLock.h"

namespace liuqin_camera {
bool CameraBus::valid()const{
    const auto& r=region;
    if(poisoned||!sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock||
       !r.owner||!r.online||!r.drained||!r.quarantine||!r.routes||(r.routes&~3u)||
       !r.votes.exclusive||!r.asid||r.asid>255||r.bank>255||r.timerHz!=400000000||
       !mmio.read32||!mmio.read64||!mmio.write32||!mmio.write64||!mmio.barrier||
       mmio.register_bytes<0x4000||mmio.register_bytes>0x100000)return false;
    for(unsigned i=0;i<8;i++){
        if(r.slots[i]>254)return false;
        for(unsigned j=0;j<i;j++)if(r.slots[i]==r.slots[j])return false;
    }
    return r.online(r.owner);
}

bool CameraBus::idle()const{
    return held&&valid()&&region.drained(region.owner);
}
bool CameraBus::layout(bool initiating){
    uint32_t id0=0,id1=0,fsr=0,ctl=0;
    if(!locked||!idle()||mmio.read32(mmio.cookie,0x20,&id0)||
       mmio.read32(mmio.cookie,0x24,&id1)||(id1>>31)||!(id0&(1u<<27)))return false;
    const auto pages=1u<<(((id1>>28)&7u)+1);
    const unsigned n=id1&255u,stage2=(id1>>16)&255u;
    if(n>pages||region.bank<stage2||region.bank>=n||
       (pages+n)*4096u>mmio.register_bytes)return false;
    for(auto s:region.slots)if(s>=(id0&255u))return false;
    const auto base=(pages+region.bank)*4096u;
    if((!initiating&&bankOffset!=base)||mmio.read32(mmio.cookie,base+0x58,&fsr)||
       fsr||mmio.read32(mmio.cookie,base,&ctl)||ctl==~0u||(initiating&&(ctl&1)))return false;
    if(initiating)bankOffset=base;
    return true;
}
bool CameraBus::enter(const CameraLease& l){
    if(locked||!idle()||l.bank!=region.bank||l.asid!=region.asid||l.io.cookie!=this)return false;
    for(unsigned i=0;i<8;i++)if(region.slots[i]!=l.slots[i])return false;
    if(!sm8550_apps_smmu_lock())return false;
    locked=true;
    if(layout(!bankOffset))return true;
    leave();
    return false;
}
void CameraBus::leave(){
    if(locked){locked=false;sm8550_apps_smmu_unlock();}
}
bool CameraBus::writable(size_t a,unsigned width)const{
    if(!locked||!bankOffset||(a&(width-1))||a>mmio.register_bytes-width||
       !region.online(region.owner))return false;
    if(width==8)return a==bankOffset+0x20||a==bankOffset+0x28;
    if(a==0x1000+4*region.bank||a==0x1800+4*region.bank)return true;
    for(auto slot:region.slots)if(a==0x800+4*slot||a==0xc00+4*slot)return true;
    if(a<bankOffset)return false;
    switch(a-bankOffset){
        case 0:case 0x10:case 0x30:case 0x38:case 0x3c:case 0x58:case 0x610:case 0x7f0:return true;
        default:return false;
    }
}
ArmSmmu4KIo CameraBus::restricted(){
    return {this,mmio.register_bytes,
        [](void *p,size_t a,uint32_t *v){
            auto &b=get(p);
            return b.locked&&v&&!(a&3)&&a<=b.mmio.register_bytes-4&&b.region.online(b.region.owner)
                ?b.mmio.read32(b.mmio.cookie,a,v):-1;
        },
        [](void *p,size_t a,uint64_t *v){
            auto &b=get(p);
            return v&&b.writable(a,8)?b.mmio.read64(b.mmio.cookie,a,v):-1;
        },
        [](void *p,size_t a,uint32_t v){
            auto &b=get(p);
            if(!b.writable(a,4)||(a==b.bankOffset+0x610&&v!=b.region.asid))return -1;
            return b.mmio.write32(b.mmio.cookie,a,v);
        },
        [](void *p,size_t a,uint64_t v){
            auto &b=get(p);
            return b.writable(a,8)&&unsigned(v>>48)==b.region.asid?b.mmio.write64(b.mmio.cookie,a,v):-1;
        },
        [](void *p){
            auto &b=get(p);return b.locked?b.mmio.barrier(b.mmio.cookie):-1;
        }};
}
bool CameraBus::take(const Route& route,CameraLease& l,unsigned *timer){
    if(!timer||route.sensor.master>1||route.sensor.controller||route.csi!=2+route.sensor.master||
       !(region.routes&(1u<<route.sensor.master))||!valid()||
       __atomic_exchange_n(&held,1u,__ATOMIC_ACQ_REL))return false;
    l={};*timer=0;
    l.io=restricted();l.bank=region.bank;l.asid=region.asid;l.coherent=region.coherent;
    for(unsigned i=0;i<8;i++)l.slots[i]=region.slots[i];
    if(!enter(l)){finish(true);l={};return false;}
    leave();
    l.handlers=true;l.grant=region.votes;l.grant.drained=true;
    *timer=region.timerHz;
    return true;
}
bool CameraBus::finish(bool safe){
    if(!held||locked||poisoned)return false;
    if(!safe||!region.online(region.owner)){
        poisoned=true;
        region.quarantine(region.owner);
        return false;
    }
    bankOffset=0;
    __atomic_store_n(&held,0u,__ATOMIC_RELEASE);
    return true;
}
bool CameraBus::clean(const uint64_t *pt,size_t n){
    if(!idle()||locked||!pt||!n||(n&4095)||n>65536||(reinterpret_cast<uintptr_t>(pt)&4095))return false;
#if defined(__aarch64__)
    if(!region.coherent){
        // All SM8475 CPUs have 64-byte D-cache lines. Clean exactly the
        // map's allocated pages to the point of coherency.
        auto a=reinterpret_cast<uintptr_t>(pt);
        for(size_t p=0;p<n;p+=64)__asm__ volatile("dc cvac, %0"::"r"(a+p):"memory");
    }
    __asm__ volatile("dsb sy":::"memory");
#else
    if(!region.coherent)return false;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
    return true;
}
CameraAllocator CameraBus::allocator(){
    return {this,[](void *p){auto& b=get(p);return b.valid()?b.region.routes:0u;},
        [](void *p,const Route& r,CameraLease& l,unsigned *t){return get(p).take(r,l,t);},
        [](void *p){return get(p).idle();},
        [](void *p,const CameraLease& l){return get(p).enter(l);},
        [](void *p){get(p).leave();},
        [](void *p,const uint64_t *pt,size_t n){return get(p).clean(pt,n);},
        [](void *p,bool ok){return get(p).finish(ok);}};
}
}
