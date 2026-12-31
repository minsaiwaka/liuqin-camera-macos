// SPDX-License-Identifier: BSD-2-Clause-Patent
// An awake-epoch allocator for the liuqin APPS SMMU. Only the authorized
// camera slots, their bank and the bank's TLB may be programmed.
#include "CameraReservation.h"
#include "AppsSmmuLock.h"

extern "C" int armcpu_spi_attach(uint32_t,bool,void (*)(void *),void *,uint32_t *,uint64_t *) __attribute__((weak_import));
extern "C" int armcpu_spi_mask(uint32_t,bool) __attribute__((weak_import));

namespace liuqin_camera {
namespace {
// liuqin /soc@0/iommu@15000000. The first SPI (65) belongs to the
// shared controller. The 96 context SPIs are not sequential on SM8475.
constexpr uint16_t contextSpi[]={
    97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,
    113,114,115,116,117,118,181,182,183,184,185,186,187,188,189,190,
    191,192,315,316,317,318,319,320,321,322,323,324,325,326,327,328,
    329,330,331,332,333,334,335,336,337,338,339,340,341,342,343,344,
    345,395,396,397,398,399,400,401,402,403,404,405,406,407,408,409,
    418,419,412,421,707,423,424,425,690,691,692,693,694,695,696,697
};
constexpr unsigned contexts=sizeof contextSpi/sizeof *contextSpi;
static_assert(contexts==96);
enum : unsigned { Unbound, Binding, Armed, Faulted };
// The handler never holds a pointer to an awake-epoch object or any MMIO.
// A translation fault latches the bank off for this boot. The normal worker
// retains the affected pages. Never mask or acknowledge another client's SPI.
struct FaultLine { unsigned state,intid; };
FaultLine lines[contexts]={};
unsigned status(const FaultLine& l){return __atomic_load_n(&l.state,__ATOMIC_ACQUIRE);}
void contextFault(void *arg){
    auto& l=*static_cast<FaultLine*>(arg);
    __atomic_store_n(&l.state,Faulted,__ATOMIC_RELEASE);
    armcpu_spi_mask(l.intid,true);
}
bool armContext(unsigned bank){
    if(bank>=contexts||!armcpu_spi_attach||!armcpu_spi_mask)return false;
    auto& line=lines[bank];
    unsigned expected=Unbound;
    if(!__atomic_compare_exchange_n(&line.state,&expected,Binding,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return expected==Armed;
    line.intid=32u+contextSpi[bank];
    uint32_t bits=0;
    if(armcpu_spi_attach(line.intid,false,contextFault,&line,&bits,nullptr)||(bits&7)!=3){
        __atomic_store_n(&line.state,Faulted,__ATOMIC_RELEASE);
        return false;
    }
    expected=Binding;
    return __atomic_compare_exchange_n(&line.state,&expected,Armed,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
}
CameraReservation assignCamera(const CameraPool& pool,const ArmSmmu4KIo& io){
    auto candidate=pool.grant;
    const auto& g=candidate.votes;
    if(!candidate.owner||candidate.routes!=3||!candidate.online||!candidate.drained||
       !candidate.quarantine||!candidate.asid||candidate.asid>255||candidate.timerHz!=400000000||
       !g.exclusive||g.ahbAvg<2097152||g.hfAvg<2097152||g.ahbPeak<g.ahbAvg||g.hfPeak<g.hfAvg||
       !supportedIfeRate(g.ifeHz)||(candidate.standbyPlls&~9u)||
       (candidate.standbyPlls&&!candidate.ownsColdPower)||
       pool.phyMicrovolts<880000||pool.phyMicrovolts>958000||
       pool.pllMicrovolts<1200000||pool.pllMicrovolts>1304000||
       !sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock||
       !io.read32||!io.read64||!io.write32||!io.write64||!io.barrier||
       io.register_bytes<0x4000||io.register_bytes>0x100000)return {};
    AppsSmmuLock guard;
    if(!guard.ready())return {};
    const auto quiet=[&](){return candidate.online(candidate.owner)&&candidate.drained(candidate.owner);};
    uint32_t id0=0,id1=0;
    if(!quiet()||io.read32(io.cookie,0x20,&id0)||io.read32(io.cookie,0x24,&id1)||
       (id1>>31)||!(id0&(1u<<30))||!(id0&(1u<<27)))return {};
    const unsigned slots=id0&255u,banks=id1&255u,stage2=(id1>>16)&255u;
    const unsigned pages=1u<<(((id1>>28)&7u)+1);
    if(slots<8||slots>128||banks<=stage2+1||banks>contexts||banks>pages||
       (pages+banks)*4096u>io.register_bytes)return {};
    const bool extended=id0&(1u<<8);
    const unsigned validSmr=extended?0u:1u<<31,validS2cr=extended?1u<<10:0u;
    const auto allowed=[](const uint32_t *a,unsigned i){return (a[i/32]>>(i%32))&1u;};
    uint32_t used[3]={};
    unsigned matched=0,empty[8]={},count=0;
    for(unsigned i=0;i<slots;i++){
        uint32_t smr=0,s2cr=0;
        if(io.read32(io.cookie,0x800+4*i,&smr)||io.read32(io.cookie,0xc00+4*i,&s2cr))return {};
        const bool live=(smr&validSmr)||(s2cr&validS2cr);
        if(live&&!(s2cr&(3u<<16))){
            const unsigned b=s2cr&255u;
            if(b>=banks)return {};
            used[b/32]|=1u<<(b%32);
        }
        if(!allowed(pool.slots,i)||(s2cr&~validS2cr)!=(2u<<16))continue;
        if(!live){
            if(count<8)empty[count++]=i;
            continue;
        }
        for(unsigned j=0;j<8;j++)if(smr==(validSmr|cameraSid(j))){
            if(matched&(1u<<j))return {};
            candidate.slots[j]=i;
            matched|=1u<<j;
            break;
        }
    }
    ArmSmmu4KStream streams[8]={};
    unsigned next=0;
    for(unsigned i=0;i<8;i++){
        if(!(matched&(1u<<i))){
            if(next>=count)return {};
            candidate.slots[i]=empty[next++];
        }
        streams[i]={candidate.slots[i],cameraSid(i)};
    }
    // Exclude the final shared bank even if an erroneous grant includes it.
    for(unsigned bank=stage2;bank+1<banks;bank++){
        if(!allowed(pool.banks,bank)||allowed(used,bank))continue;
        const auto irq=status(lines[bank]);
        if(irq!=Unbound&&!(irq==Armed&&candidate.ownsContextIrq))continue;
        const unsigned base=(pages+bank)*4096;
        uint32_t ctl=0,fault=0;
        if(io.read32(io.cookie,base,&ctl)||io.read32(io.cookie,base+0x58,&fault))return {};
        if((ctl&1u)||fault)continue;
        ArmSmmu4KStreamResult result{};
        if(!quiet()||ArmSmmu4KCheckFaultedStreams(&io,streams,8,bank,&result)!=ArmSmmu4KSuccess||
           result.id0!=id0||result.streams_verified!=8||!quiet())return {};
        candidate.bank=bank;
        if(pool.commit&&!pool.commit(candidate.owner,candidate))return {};
        return candidate;
    }
    return {};
}
bool CameraBus::online()const{
    if(region.bank>=contexts)return false;
    const auto irq=status(lines[region.bank]);
    if(irq==Faulted||irq==Binding||(!region.ownsContextIrq&&irq!=Unbound))return false;
    return region.online&&region.online(region.owner);
}
bool CameraBus::valid()const{
    const auto& r=region;
    if(poisoned||!sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock||
       !r.owner||!r.online||!r.drained||!r.quarantine||!r.routes||(r.routes&~3u)||
       !r.votes.exclusive||!r.asid||r.asid>255||r.bank>255||r.timerHz!=400000000||
       !mmio.read32||!mmio.read64||!mmio.write32||!mmio.write64||!mmio.barrier||
       mmio.register_bytes<0x4000||mmio.register_bytes>0x100000)return false;
    for(unsigned i=0;i<8;i++){
        if(r.slots[i]>=128)return false;
        for(unsigned j=0;j<i;j++)if(r.slots[i]==r.slots[j])return false;
    }
    return online();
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
    if(n>pages||region.bank<stage2||region.bank>=n||(id0&255u)>128||
       (pages+n)*4096u>mmio.register_bytes)return false;
    for(auto s:region.slots)if(s>=(id0&255u))return false;
    const auto base=(pages+region.bank)*4096u;
    if((!initiating&&bankOffset!=base)||mmio.read32(mmio.cookie,base+0x58,&fsr)||
       fsr||mmio.read32(mmio.cookie,base,&ctl)||ctl==~0u||(initiating&&(ctl&1)))return false;
    if(initiating)bankOffset=base;
    return true;
}
bool CameraBus::bindStreams(CameraLease& l){
    // Never search for an arbitrary unused slot. Preserve every existing
    // exact faulting binding in the grant, then fill its unbound entries.
    uint32_t id=0;
    if(!locked||!idle()||mmio.read32(mmio.cookie,0x20,&id))return false;
    const bool extended=(id&(1u<<8))!=0;
    const unsigned validSmr=extended?0u:1u<<31;
    const unsigned validS2cr=extended?1u<<10:0u;
    unsigned bound=0,unbound[8]={},count=0;
    for(auto slot:region.slots){
        uint32_t smr=0,s2cr=0;
        if(slot>=(id&255u)||mmio.read32(mmio.cookie,0x800+4*slot,&smr)||
           mmio.read32(mmio.cookie,0xc00+4*slot,&s2cr)||
           (s2cr&~validS2cr)!=(2u<<16))return false;
        if(!(smr&validSmr)&&!(s2cr&validS2cr)){
            unbound[count++]=slot;
            continue;
        }
        unsigned i=0;
        while(i<8&&smr!=(validSmr|cameraSid(i)))++i;
        if(i==8||(bound&(1u<<i)))return false;
        selected[i]=slot;
        bound|=1u<<i;
    }
    ArmSmmu4KStream streams[8]={};
    unsigned next=0;
    for(unsigned i=0;i<8;i++){
        if(!(bound&(1u<<i))){
            if(next>=count)return false;
            selected[i]=unbound[next++];
        }
        l.slots[i]=selected[i];
        streams[i]={selected[i],cameraSid(i)};
    }
    ArmSmmu4KStreamResult proof{};
    return next==count&&idle()&&
        ArmSmmu4KCheckFaultedStreams(&l.io,streams,8,l.bank,&proof)==ArmSmmu4KSuccess&&
        proof.id0==id&&proof.streams_verified==8;
}
bool CameraBus::enter(const CameraLease& l){
    if(locked||!idle()||l.bank!=region.bank||l.asid!=region.asid||l.io.cookie!=this)return false;
    for(unsigned i=0;i<8;i++)if(selected[i]!=l.slots[i])return false;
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
       !online())return false;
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
            return b.locked&&v&&!(a&3)&&a<=b.mmio.register_bytes-4&&b.online()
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
    if(!sm8550_apps_smmu_lock()){finish(true);l={};return false;}
    locked=true;
    const bool ready=layout(true)&&bindStreams(l);
    leave();
    // IRQ registration may allocate. Keep it out of the shared APPS lock.
    // The caller revalidates the layout and all streams under lock before
    // programming the first translation.
    if(!ready||(region.ownsContextIrq&&!armContext(region.bank))||!idle()){
        finish(true);l={};return false;
    }
    l.handlers=true;l.grant=region.votes;l.grant.drained=true;
    *timer=region.timerHz;
    return true;
}
bool CameraBus::finish(bool safe){
    if(!held||locked||poisoned)return false;
    if(!safe||!online()){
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
