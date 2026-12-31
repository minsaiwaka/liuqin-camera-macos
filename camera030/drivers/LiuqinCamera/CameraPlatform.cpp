// SPDX-License-Identifier: GPL-2.0-only
#include "BoardResources.h"
#include "CameraDiscovery.h"
#include "MapApps.h"
#include "Sm8475Resources.h"
#include "UvcSource.h"
#include "LiuqinUvc.h"
#include <IOKit/IOMapper.h>
#include <kern/thread.h>

namespace {
using namespace liuqin_camera;
struct Slot {alignas(UvcSource) unsigned char data[sizeof(UvcSource)];};
Slot slot;
struct AppsStorage {alignas(hardware::Map) unsigned char data[sizeof(hardware::Map)];};
AppsStorage storage;
}
inline void *operator new(size_t,Slot& s) noexcept{return s.data;}
inline void *operator new(size_t,AppsStorage& s) noexcept{return s.data;}

namespace {
unsigned ready,offered,queued,inventory;
BoardResources board;
hardware::Map *apps;
UvcSource *stream;
}
#include "Sm8475Owner.h"
namespace {
unsigned active=2;
const char *openStage="idle";
bool offline;
struct Owner {
    SharedPower power;
    PowerReceipt held;
    uint64_t previous;
    bool bound,lost;
};
Owner owner{};
unsigned brokerBound;
bool isLive(void *p){
    auto &b=*static_cast<Owner *>(p);
    return !b.lost&&b.held.epoch&&b.power.latched(b.power.context,b.held.epoch);
}
bool idle(void *p){
    auto &b=*static_cast<Owner *>(p);
    return isLive(p)&&b.power.quiet(b.power.context,b.held.epoch);
}
void quarantine(void *p){
    auto &b=*static_cast<Owner *>(p);
    if(!b.lost){b.lost=true;b.power.isolate(b.power.context,b.held.epoch);}
}
bool pin(void *p,const CameraReservation& g){
    auto &b=*static_cast<Owner *>(p);
    if(b.bound||!idle(p)||g.owner!=p||g.routes!=3||!g.asid||g.asid>=256||g.bank>=96)return false;
    const auto &r=b.held;
    auto test=[](const unsigned *set,unsigned i){return (set[i/32]>>(i%32))&1u;};
    if(!test(r.banks,g.bank)||!test(r.asids,g.asid))return false;
    for(unsigned i=0;i<8;i++){
        if(g.slots[i]>=120||!test(r.slots,g.slots[i]))return false;
        for(unsigned j=0;j<i;j++)if(g.slots[i]==g.slots[j])return false;
    }
    b.bound=b.power.pin(b.power.context,r.epoch,g);
    return b.bound;
}
bool releaseBoard(void *p){
    auto &b=*static_cast<Owner *>(p);
    if(!idle(p)||!b.power.drop(b.power.context,b.held.epoch)){quarantine(p);return false;}
    b.previous=b.held.epoch;
    b.held={};
    b.bound=false;
    return true;
}
bool readPlan(CameraVotes& plan,bool identifyOnly){
    hardware::Map cmd;
    constexpr unsigned size=0x20000;
    if(!cmd.bind({0x80860000,size}))return false;
    auto *db=static_cast<uint8_t*>(IOMallocData(size));
    if(!db)return false;
    for(unsigned i=0;i<size;i+=4){auto value=cmd.read(i);memcpy(db+i,&value,4);}
    const bool match=CameraVotes::plan(db,size,plan,identifyOnly);
    IOFreeData(db,size);
    if(!match)return false;
    return true;
}
// The CCI client only needs Titan, the three TCXO clock branches and
// sensor power. DMA, receiver clocks and shared USB rails belong to open.
bool discover(Discovery& result){
    if(offline||sleeping||stream||owner.lost||owner.held.epoch||platform.epoch||
       platform.quarantined||!sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock)
        return result.fail("owner");
    hardware::Device<4> dev;
    for(unsigned i=0;i<4;i++)
        if(!dev.mm[i].bind(ranges[i]))return result.fail("map",i);
    if(!dev.resources())return result.fail("rails");
    CameraVotes plan{};
    if(!readPlan(plan,true))return result.fail("control-db");
    {
        AppsSmmuLock guard;
        if(!guard.ready())return result.fail("power-lock");
        auto idle=[&](){
            return (dev.mm[0].read(0x10)&0x80000003u)==0x80000000u&&
                   (dev.mm[0].read(0x18)&0x80000001u)==0x80000000u;
        };
        if(!idle())return result.fail("axi-busy");
        unsigned index=0;
        if(!platform.floor.control(plan,[&](unsigned addr,unsigned data){
            ++index;
            return idle()&&RscAck::send(dev.rsc,[](unsigned us){IODelay(us);},addr,data);
        }))return result.fail("control-vote",index);
    }
    // Sensor rail callbacks take their own short APPS lock; never nest it.
    const bool ok=result.scan(dev.io());
    if(!result.safe||dev.failed){
        offline=true;
        result.mask=0;
        return false;
    }
    return ok;
}
bool acquireBoard(void *p,CameraPool& pool,uint32_t asids[8]){
    auto &b=*static_cast<Owner *>(p);
    if(b.held.epoch||b.bound||b.lost||!apps||!apps->words||!sm8550_apps_smmu_lock||
       !sm8550_apps_smmu_unlock)return false;
    openStage="stream-db";
    CameraVotes plan{};
    if(!readPlan(plan,false))return false;
    openStage="board-grant";
    PowerReceipt receipt{};
    if(!b.power.hold(b.power.context,plan,receipt))return false;
    b.held=receipt;
    auto &a=b.held;
    if(!covers(plan,a)||a.epoch<=b.previous||!idle(p)||
       !restrictPool(pool,asids,a,apps->read(0x24)&255,apps->read(0x20)&255)){
        releaseBoard(p);return false;
    }
    auto &g=pool.grant;
    g.owner=p;g.online=isLive;g.drained=idle;g.quarantine=quarantine;
    g.timerHz=400000000;g.coherent=a.coherent;g.routes=3;
    g.rateControl=a.rateControl;
    g.standbyPlls=a.standby;g.ownsColdPower=a.coldPower;g.ownsContextIrq=a.contextIrq;
    constexpr auto rate=CameraVotes::perPath;
    g.votes={rate,rate,rate,rate,a.ifeHz,true,true,a.hfBranch};
    pool.phyMicrovolts=a.phyUv;pool.pllMicrovolts=a.pllUv;pool.commit=pin;
    return true;
}

bool release(){
    if(offline)return false;
    if(stream){
        if(!stream->finish()){offline=true;return false;}
        stream->~UvcSource();
        stream=nullptr;
        active=2;
    }
    if(!board.release(board.context)){offline=true;return false;}
    return true;
}
// Grant the shared IFE exclusively for the active stream.
// Sleep and power changes must honor this grant until release returns true.
unsigned acquire(unsigned lens){
    openStage="mapper";
    if(offline||stream||IOMapper::gSystem)return 0;
    if(!apps){
        auto *mapped=new(storage) hardware::Map;
        if(!mapped->bind(appsWindow)){mapped->~Map();return 0;}
        apps=mapped;
    }
    CameraPool p{};
    uint32_t asids[8]{};
    if(!board.allocate(board.context,p,asids))return 0;
    auto &g=p.grant;
    g.asid=0;
    for(unsigned i=1;i<256;i++)
        if(asids[i/32]&(1u<<(i%32))){g.asid=i;break;}
    if(!g.asid||!p.commit||g.owner!=board.context){
        release();return 0;
    }
    auto io=appsIo(*apps);
    openStage="dma-routes";
    const auto res=assignCamera(p,io);
    if(res.routes!=3){release();return 0;}
    stream=new(slot) UvcSource(res,io);
    return stream->identify(lens,openStage);
}
IOReturn sleepEvent(void *,void *,UInt32 event,IOService *,void *,vm_size_t){
    if(event==kIOMessageSystemWillSleep){
        Session gate;
        sleeping=1;
        if(stream&&!release())IOLog("liuqin UVC: retaining DMA on suspend\n");
    }else if(event==kIOMessageSystemWillNotSleep||event==kIOMessageSystemHasPoweredOn){
        Session gate;
        sleeping=0;
    }
    return kIOReturnSuccess;
}
void initialize(void *,wait_result_t){
    cameraGate=IOLockAlloc();
    IONotifier *notifier=nullptr;
    if(cameraGate)for(unsigned n=0;n<120;n++){
        if(!notifier&&IOService::getPMRootDomain())
            notifier=registerSleepWakeInterest(sleepEvent,nullptr,nullptr);
        if(n>=18&&notifier&&__atomic_load_n(&usbState,__ATOMIC_ACQUIRE))break;
        IOSleep(250);
    }
    Discovery result{};
    if(notifier){
        Session gate;
        if(discover(result))__atomic_store_n(&inventory,result.mask,__ATOMIC_RELEASE);
    }else result.fail(cameraGate?"pm":"lock");
    char summary[160];
    const auto& a=result.lens[0];
    const auto& b=result.lens[1];
    snprintf(summary,sizeof summary,
        "stage=%s code=%u front=%u/%u/%u rear=%u/%u/%u usb=%u",
        result.stage,result.code,unsigned(a.read),a.error,a.hardware,
        unsigned(b.read),b.error,b.hardware,__atomic_load_n(&usbState,__ATOMIC_ACQUIRE));
    if(auto *root=IOService::getPMRootDomain()){
        root->setProperty("LiuqinCamera",summary);
        root->setProperty("LiuqinCameraMask",uint64_t(liuqin_uvc_probed()),32);
    }
    IOLog("liuqin UVC: identified mask=%u %s\n",liuqin_uvc_probed(),summary);
    if(liuqin_uvc_probed())sheng_uvc_start();
    thread_terminate(current_thread());
}
void schedule(){
    if(!__atomic_load_n(&ready,__ATOMIC_ACQUIRE)||
       __atomic_load_n(&offered,__ATOMIC_ACQUIRE)!=2||
       __atomic_exchange_n(&queued,1u,__ATOMIC_ACQ_REL))return;
    thread_t t=nullptr;
    if(kernel_thread_start(initialize,nullptr,&t)==KERN_SUCCESS)thread_deallocate(t);
    else IOLog("liuqin UVC: worker unavailable\n");
}
}
static bool liuqin_camera_resources(const BoardResources *r){
    unsigned empty=0;
    if(!r||!r->context||!r->allocate||!r->release||
       !__atomic_compare_exchange_n(&offered,&empty,1u,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return false;
    board=*r;
    __atomic_store_n(&offered,2u,__ATOMIC_RELEASE);
    schedule();return true;
}
extern "C" bool liuqin_camera_bind_power(const SharedPower *p){
    if(!p||!p->context||!p->hold||!p->latched||!p->quiet||!p->pin||!p->drop||!p->isolate||
       __atomic_exchange_n(&brokerBound,1u,__ATOMIC_ACQ_REL))return false;
    owner.power=*p;
    const BoardResources resources{&owner,acquireBoard,releaseBoard};
    return liuqin_camera_resources(&resources);
}
extern "C" void liuqin_camera_board_start(){
    const auto hooks=platform.api();
    if(!liuqin_camera_bind_power(&hooks))return;
    __atomic_store_n(&ready,1u,__ATOMIC_RELEASE);
    schedule();
}
extern "C" unsigned liuqin_uvc_probed(){
    return __atomic_load_n(&inventory,__ATOMIC_ACQUIRE);
}
extern "C" bool liuqin_uvc_start(uint32_t lens){
    if(!liuqin_uvc_probed())return false;
    Session gate;
    if(sleeping||lens>LQRear||stream||!(liuqin_uvc_probed()&(1u<<lens)))return false;
    if(acquire(lens)&(1u<<lens)){
        openStage="receiver-start";
        if(stream->start(lens)){active=lens;return true;}
    }
    if(auto *root=IOService::getPMRootDomain())root->setProperty("LiuqinCameraOpen",openStage);
    IOLog("liuqin UVC: open lens=%u stage=%s usb=%u\n",lens,openStage,__atomic_load_n(&usbState,__ATOMIC_ACQUIRE));
    if(stream)release();
    return false;
}
extern "C" void liuqin_uvc_stop(uint32_t lens){
    if(!liuqin_uvc_probed())return;
    Session gate;
    if(stream&&lens==active)release();
}
extern "C" bool liuqin_uvc_frame(uint32_t lens,uint8_t *buf,size_t size,uint64_t *seq,unsigned ms){
    if(!liuqin_uvc_probed())return false;
    Session gate;
    return !sleeping&&stream&&lens==active&&stream->frame(lens,buf,size,seq,ms);
}
