// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CameraBuffers.h"
#include <IOKit/IOLib.h>
#include <kern/task.h>
#include <string.h>
#if !defined(__aarch64__)
#include <atomic>
#endif
namespace liuqin_camera {
namespace {
constexpr unsigned granule=4096, hostPage=16384, tableBytes=16*granule;
constexpr uint64_t base=0x10000000,limit=1ULL<<36;
void fence(){
#if defined(__aarch64__)
    __asm__ volatile("dsb sy":::"memory");
#else
    std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}
IOBufferMemoryDescriptor *pages(unsigned length,bool tables){
    IOOptionBits options=IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryMapperNone);
    if(tables)options|=IOOptionBits(kIOMemoryPhysicallyContiguous);
    else options|=IOOptionBits(kIOMapInhibitCache);
    auto *p=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,options,length,hostPage);
    if(!p)return nullptr;
    if(p->getLength()!=length||!p->getBytesNoCopy()||
       (reinterpret_cast<uintptr_t>(p->getBytesNoCopy())&(hostPage-1))||
       p->prepare()!=kIOReturnSuccess){p->release();return nullptr;}
    memset(p->getBytesNoCopy(),0,length);
    return p;
}
uint64_t physical(IOBufferMemoryDescriptor *p,unsigned offset,unsigned bytes){
    IOByteCount span=0;
    auto a=p->getPhysicalSegment(offset,&span,kIOMemoryMapperNone);
    if(!a||(a&(granule-1))||span<bytes||a>limit-bytes)return 0;
    return a;
}
void dispose(IOBufferMemoryDescriptor *&p){
    if(!p)return;
    memset(p->getBytesNoCopy(),0,p->getLength());
    fence();
    p->complete();
    p->release();
    p=nullptr;
}
}
bool CameraBuffers::prepare(const Layout& l){
    if(l.sensor>1||!l.handle.generation||l.handle.bytes>LQMaxBytes||
       !l.frameBytes||l.frameBytes>l.slotBytes||l.slotBytes-l.frameBytes>=hostPage||
       (l.slotBytes&(hostPage-1))||l.handle.bytes!=uint64_t(l.slotBytes)*LQSlots)return false;
    const auto& r=l.sensor?Main:Selfie;
    if(l.width!=r.rawWidth||l.height!=r.rawHeight||l.stride!=((l.width+127u)&~127u)||
       l.frameBytes!=l.height*l.stride*3/2)return false;
    frames=pages(unsigned(l.handle.bytes),false);
    if(!frames)return false;
    const unsigned mapped=(l.frameBytes+granule-1)&~(granule-1);
    const size_t budget=mapped/granule;
    auto *runs=static_cast<ArmSmmu4KRange *>(IOMallocData(budget*sizeof(ArmSmmu4KRange)));
    if(!runs)return false;
    bool ok=true;
    for(unsigned slot=0;ok&&slot<LQSlots;slot++){
        Table& t=tables[slot];
        t.storage=pages(tableBytes,true);
        if(!t.storage){ok=false;break;}
        auto pa=physical(t.storage,0,tableBytes);
        if(!pa){ok=false;break;}
        unsigned n=0;
        const unsigned start=l.slotBytes*slot;
        for(unsigned off=0;off<mapped;off+=granule){
            uint64_t page=physical(frames,start+off,granule);
            if(!page){ok=false;break;}
            if(n&&runs[n-1].physical+runs[n-1].bytes==page)runs[n-1].bytes+=granule;
            else runs[n++]={base+start+off,page,granule,ArmSmmu4KRead|ArmSmmu4KWrite,0,2};
        }
        if(!ok)break;
        t.config={32,36,pa,budget};
        auto *words=static_cast<uint64_t *>(t.storage->getBytesNoCopy());
        // One immutable root per slot. No identity map, CPU pointers, table
        // pages, other frame slots, or tail pages outside the NV12 payload.
        ok=ArmSmmu4KBuild(&t.config,runs,n,words,tableBytes/granule,&t.result)==ArmSmmu4KSuccess&&
           t.result.root_physical==pa&&t.result.leaf_pages==budget;
    }
    IOFreeData(runs,budget*sizeof(ArmSmmu4KRange));
    fence();
    return ok;
}
void CameraBuffers::freeAll(){
    for(auto& t:tables){dispose(t.storage);t={};}
    dispose(frames);
}
bool CameraBuffers::acquire(const void *client,const Route& r,const Layout& l,uint64_t *addr,unsigned *rate){
    if(claimed||poisoned||!client||!rate||!addr||r.sensor.master!=l.sensor||
       !domain.attach||!domain.detach||!domain.acquire||!domain.release||!domain.available||
       l.sensor>1||!(domain.available(domain.ctx)&(1u<<l.sensor)))return false;
    *addr=0;*rate=0;
    if(!prepare(l)||!domain.acquire(domain.ctx,r,rate)){freeAll();return false;}
    claimed=true;epoch=l.handle.generation;owner=client;
    *addr=base;
    return true;
}
bool CameraBuffers::sync(unsigned slot,bool device){
    if(!claimed||poisoned||slot>=LQSlots)return false;
    if(device){
        if(active!=LQSlots)return false;
        const auto& t=tables[slot];
        active=slot; // an attach failure may have touched a table
        fence();
        return domain.attach(domain.ctx,t.config,t.result,
            static_cast<const uint64_t *>(t.storage->getBytesNoCopy()));
    }
    if(active!=slot)return false;
    if(!domain.detach(domain.ctx)){poisoned=true;return false;}
    fence();
    active=LQSlots;
    return true;
}
bool CameraBuffers::release(bool safe){
    if(!claimed)return !poisoned;
    owner=nullptr;epoch=0;
    if(!safe)poisoned=true;
    if(!poisoned&&active!=LQSlots&&!domain.detach(domain.ctx))poisoned=true;
    active=LQSlots;
    if(!domain.release(domain.ctx,safe&&!poisoned)||!safe)poisoned=true;
    claimed=false;
    if(!poisoned)freeAll();
    return !poisoned;
}
IOMemoryDescriptor *CameraBuffers::borrow(const void *client,uint64_t generation)const{
    return !poisoned&&claimed&&owner&&client==owner&&generation==epoch?frames:nullptr;
}
CsiResources CameraBuffers::resources(){
    return {this,
        [](void *p){
            auto& b=*static_cast<CameraBuffers*>(p);
            const auto& d=b.domain;
            return !b.poisoned&&d.available&&d.acquire&&d.attach&&d.detach&&d.release?d.available(d.ctx)&3u:0u;
        },
        [](void *p,const void *o,const Route& r,const Layout& l,uint64_t *a,unsigned *t){
            return static_cast<CameraBuffers*>(p)->acquire(o,r,l,a,t);
        },
        [](void *p,unsigned s,bool dev){return static_cast<CameraBuffers*>(p)->sync(s,dev);},
        [](void *p,bool safe){return static_cast<CameraBuffers*>(p)->release(safe);}};
}
} // namespace liuqin_camera
