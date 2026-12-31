// SPDX-License-Identifier: GPL-2.0-only
// liuqin SM8475. Reference: camss-csiphy-3ph-1-0 lane_regs_sm8475,
// camss-csid-680 (full PIX/IPP), camss-vfe-680. See camera-development.md.
#include "Csi680.h"
namespace liuqin_camera {
namespace {
using W=Window;
constexpr W C=W::Csid0,V=W::Ife0,R=W::Wrapper;
constexpr unsigned common=0x1000,ctrl5=common+20,ctrl6=common+24;
constexpr unsigned resetDone=1,bufTop=1u<<13,pixDone=1u,rup=1u<<23;
constexpr unsigned timer=400000000;
constexpr unsigned settle(unsigned hz){
    return unsigned((85000+6*((1000000000000ULL/hz)/2))/(1000000000000ULL/timer)-6);
}
static_assert(settle(Selfie.linkHz)==29&&settle(Main.linkHz)==29);
constexpr unsigned lanes[]={0,0xe00,0x400,0x800,0xc00};
constexpr unsigned clients[]={0xe00,0xf00};
}
unsigned Csi680::available()const{
    if(broken||!io.read||!io.write||!io.delay||!resources.available||!resources.claim||
       !resources.syncSlot||!resources.release)return 0;
    return resources.available(resources.ctx)&3;
}
bool Csi680::freeBlocks()const{
    if(get(phy,ctrl5)||get(phy,ctrl6)||get(R,0)&~1u||get(C,0x300)&(1u<<31)||
       get(C,0x304)||get(C,0x18)||get(C,0x8c)||get(C,0x80)||get(C,0x90)||get(C,0xb0))return false;
    for(unsigned off:clients)if(get(V,off)&1)return false;
    return !get(V,0xc64)&&!get(V,0xc68)&&!get(V,0xc70);
}
bool Csi680::reset(){
    // Discard a previous reset IRQ before requesting a fresh completion.
    put(C,0x84,resetDone);put(C,0x14,1);
    if(get(C,0x7c)&resetDone)return false;
    put(C,0x80,resetDone);
    put(C,0xc,0x11);
    put(C,0x10,3);
    for(unsigned n=0;n<1000;n++){
        io.delay(io.ctx,10);
        auto status=get(C,0x7c);
        if(status==~0u)return false;
        if(status&resetDone){
            put(C,0x84,resetDone);put(C,0x14,1);put(C,0x80,0);
            return !(get(C,0x7c)&resetDone);
        }
    }
    return false;
}
void Csi680::initLanes(unsigned cnt){
    // Four data lanes and a dedicated clock lane with a distinct sequence.
    // No 3-phase mode, DNP records, skew calibration or test generator.
    for(unsigned b:lanes){
        auto set=[&](unsigned a,unsigned v){put(phy,b+a,v);};
        set(0x94,0);set(0xa0,0);set(0x90,15);set(0x98,8);
        set(0x94,7);io.delay(io.ctx,1);set(0x30,0);
        if(b==0xe00){
            set(0x28,4);set(0,0x80);set(0x0c,0xff);set(0x38,0x1f);
        }else{
            set(0,0x8e);set(0x38,0xfe);
        }
        set(0x2c,1);set(0x34,15);set(0x1c,10);set(0x14,0x60);
        set(0x3c,0xb8);set(4,0x0c);set(0x20,0);set(8,cnt);set(0x10,0x52);
    }
    for(unsigned i=11;i<22;i++)put(phy,common+4*i,0);
}
bool Csi680::connect(const Route& r){
    savedRoute=get(R,0);
    touched=true;
    put(phy,common,1);io.delay(io.ctx,5000);put(phy,common,0);
    if(!reset())return false;
    put(R,0,0x101);
    put(phy,ctrl5,0xd5);put(phy,ctrl6,1);put(phy,common+28,2);put(phy,common,0);
    initLanes(settle(r.linkHz));
    // Board DT uses four receiver lanes in natural order, VC0, RAW10.
    uint32_t rx=((r.csi+1)<<20)|0x32103u;
    put(C,0x200,rx);put(C,0x204,1);
    put(C,0x94,pixDone);put(C,0xb4,rup);put(C,0x14,1);
    if(get(C,0x200)!=rx||get(C,0x204)!=1||get(R,0)!=0x101||
       get(phy,ctrl5)!=0xd5||get(phy,ctrl6)!=1||get(C,0x8c))return false;
    put(C,0x90,pixDone);
    put(C,0x80,bufTop);
    return true;
}
bool Csi680::acquire(const void *owner,const Route& r,const Layout& l,uint64_t *addr){
    if(!owner||!addr||claimed||l.sensor>1||!(available()&(1u<<l.sensor)))return false;
    const auto& path=l.sensor?Main:Selfie;
    if(r.sensor.master!=l.sensor||r.lanes!=4||r.csi!=path.csi||r.linkHz!=path.linkHz||
       r.sensor.expectedId!=path.sensor.expectedId||!l.handle.generation||
       l.handle.bytes>LQMaxBytes||!l.handle.bytes)return false;
    unsigned rate=0;
    *addr=0;
    if(!resources.claim(resources.ctx,owner,r,l,addr,&rate))return false;
    claimed=true;
    phy=l.sensor?W::Phy3:W::Phy2;
    generation=l.handle.generation;
    if(rate!=timer||!*addr||(*addr&0x3fff)||*addr>(1ULL<<32)-l.handle.bytes||!freeBlocks())return false;
    configured=connect(r);
    return configured;
}
bool Csi680::admit(const LQLease& lease){
    if(broken||streaming||!configured||lease.generation!=generation||!lease.sequence||
       lease.reserved||lease.slot>=LQSlots||get(C,0x8c))return false;
    ticket=lease;
    streaming=true;
    put(C,0x18,0x10001);
    return true;
}
Result Csi680::poll(uint64_t epoch,PlaneDone& out){
    out={};
    if(!streaming||!configured||!epoch||epoch!=generation)return Result::Invalid;
    const auto top=get(C,0x7c),done=get(C,0x8c),ipp=get(C,0xac);
    const bool fault=top==~0u||(top&resetDone)||ipp==~0u||(done&~pixDone)||
        get(V,0xc64)||get(V,0xc68)||get(V,0xc70);
    if(!fault&&!(done&pixDone)){
        if(ipp&rup){put(C,0x18,0);put(C,0xb4,rup);put(C,0x14,1);}
        return Result::Wait;
    }
    // Freeze both clients before any slot is handed back to the CPU.
    put(C,0x304,0);put(V,0xe00,0);put(V,0xf00,0);
    out={ticket,get(V,0xe70),get(V,0xf70),fault};
    ticket={};streaming=false;
    put(C,0x18,0);put(C,0xb4,ipp&rup);put(C,0x94,done&pixDone);
    put(C,0x84,top&bufTop);put(C,0x14,1);
    if(get(C,0x8c)||get(C,0x304)||get(V,0xe00)||get(V,0xf00))out.error=true;
    if(!out.error&&(done&pixDone))pendingWrite=false;
    return out.error?Result::Fault:Result::Ok;
}
bool Csi680::release(){
    bool ok=true;
    if(touched){
        put(C,0x80,0);put(C,0x90,0);put(C,0xb0,0);
        put(C,0x304,0);put(C,0x300,0);put(C,0x18,0);
        for(unsigned a:clients)put(V,a,0);
        put(phy,ctrl5,0);put(phy,ctrl6,0);
        ok=reset();
        put(C,0x80,0);
        put(R,0,savedRoute);
        ok=ok&&get(R,0)==savedRoute&&!get(phy,ctrl5)&&!get(phy,ctrl6)&&!get(V,0xe00)&&!get(V,0xf00);
    }
    // A reset is not a frame completion. Retain the mappings on
    // timeout instead of freeing pages while AXI writes might be pending.
    if(pendingWrite)ok=false;
    if(claimed&&!resources.release(resources.ctx,ok))ok=false;
    if(!ok)broken=true;
    generation=0;ticket={};touched=streaming=configured=claimed=false;phy=W::Count;
    return !broken;
}
IspAccess Csi680::access(){
    return {this,
        [](void *p){return static_cast<Csi680*>(p)->available();},
        [](void *p,const void *o,const Route& r,const Layout& l,uint64_t *addr){
            return static_cast<Csi680*>(p)->acquire(o,r,l,addr);
        },
        [](void *p,Block b,uint32_t a,uint32_t val){
            auto& d=*static_cast<Csi680*>(p);
            W w=b==Block::Csid?C:V;
            if(!d.configured||(a&3)||a>=ranges[unsigned(w)].size){d.broken=true;return;}
            if(w==V&&(a==0xe00||a==0xf00)&&(val&1))d.pendingWrite=true;
            d.put(w,a,val);
        },
        [](void *p,unsigned i,bool dev){
            auto& d=*static_cast<Csi680*>(p);
            return d.configured&&!d.broken&&!d.streaming&&i<LQSlots&&
                d.resources.syncSlot(d.resources.ctx,i,dev);
        },
        [](void *p,const LQLease& l){return static_cast<Csi680*>(p)->admit(l);},
        [](void *p){return static_cast<Csi680*>(p)->release();}};
}
} // namespace liuqin_camera
