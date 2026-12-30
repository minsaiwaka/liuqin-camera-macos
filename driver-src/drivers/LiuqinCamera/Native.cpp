// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <kern/thread.h>
#include "Native.h"
#include "Commands.h"

using namespace liuqin_camera;
OSDefineMetaClassAndFinalStructors(LiuqinCamera,IOService)

bool LiuqinCamera::start(IOService *provider){
    if(!IOService::start(provider))return false;
    gate=IOLockAlloc();
    if(!gate){IOService::stop(provider);return false;}
    return true;
}
bool LiuqinCamera::publish(const LiuqinCameraBinding &b){
    if(!gate||!b.capture||!b.receiver||!b.authorized||!b.borrowBuffer||
       !b.capture->boundTo(b.receiver->receiver()))return false;
    IOLockLock(gate);
    bool ok=!published&&!online&&!isInactive()&&b.capture->probe()&&b.capture->info().available;
    if(ok)ok=setProperty("IOUserClientClass","LiuqinCameraClient");
    if(ok){board=b;online=published=true;}
    IOLockUnlock(gate);
    if(ok)registerService();
    return ok;
}
void LiuqinCamera::planesReady(LQLease armed,uint32_t y,uint32_t uv,bool error,uint64_t ticks){
    if(!gate)return;
    IOLockLock(gate);
    finishLocked(armed,y,uv,error,ticks);
    IOLockUnlock(gate);
}
void LiuqinCamera::finishLocked(LQLease armed,uint32_t y,uint32_t uv,bool error,uint64_t ticks){
    if(online){
        LQLease ticket{};
        uint32_t bytes=0;
        const auto result=board.receiver->finish(armed,y,uv,error||!ticks,ticket,bytes);
        if(result!=Result::Invalid){
            if(result!=Result::Ok||board.capture->complete(ticket,ticks,bytes)!=Result::Ok){
                online=false;
                drained=board.capture->shutdown();
                board={};
            }
            IOLockWakeup(gate,&board,false);
        }
    }
}
bool LiuqinCamera::shutdown(){
    if(!gate)return true;
    IOLockLock(gate);
    if(online){
        online=false;
        drained=board.capture->shutdown();
        board={};
        IOLockWakeup(gate,&board,false);
    }
    const bool safe=drained;
    IOLockUnlock(gate);
    return safe;
}
bool LiuqinCamera::withdraw(){
    const bool safe=shutdown();
    return (isInactive()||terminate(kIOServiceRequired))&&safe;
}
void LiuqinCamera::stop(IOService *provider){
    shutdown();
    IOService::stop(provider);
}
void LiuqinCamera::free(){
    shutdown();
    if(gate){IOLockFree(gate);gate=nullptr;}
    IOService::free();
}

class LiuqinCameraClient final : public IOUserClient {
    OSDeclareFinalStructors(LiuqinCameraClient)
    LiuqinCamera *service=nullptr;
    task_t task=nullptr;
    LQHandle mapping={};
    bool closed=false;
    void cancel();
public:
    bool initWithTask(task_t,void *,UInt32,OSDictionary *) APPLE_KEXT_OVERRIDE;
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t,IOExternalMethodArguments *,IOExternalMethodDispatch *,OSObject *,void *) APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32,IOOptionBits *,IOMemoryDescriptor **) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose() APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndFinalStructors(LiuqinCameraClient,IOUserClient)

#if defined(KERNEL)
// The class itself stays private to this translation unit. Check the
// registry entry by identity, not just by a matching class name.
const OSMetaClass *liuqinCameraClientClass(){
    return LiuqinCameraClient::metaClass;
}
#endif

bool LiuqinCameraClient::initWithTask(task_t owner,void *token,UInt32 type,OSDictionary *props){
    if(type||!owner||!IOUserClient::initWithTask(owner,token,type,props))return false;
    task=owner;
    return true;
}
bool LiuqinCameraClient::start(IOService *provider){
    auto *s=OSDynamicCast(LiuqinCamera,provider);
    if(!s||!s->gate)return false;
    IOLockLock(s->gate);
    const bool ok=s->online&&!s->isInactive()&&s->board.authorized(s->board.ctx,task);
    IOLockUnlock(s->gate);
    if(!ok||!IOUserClient::start(provider))return false;
    s->retain();service=s;
    return true;
}
static IOReturn asIOReturn(Result v){
    switch(v){
        case Result::Ok:return kIOReturnSuccess;
        case Result::Busy:return kIOReturnBusy;
        case Result::Invalid:return kIOReturnBadArgument;
        case Result::Absent:return kIOReturnNoDevice;
        case Result::Wait:return kIOReturnTimeout;
        case Result::Fault:return kIOReturnIOError;
    }
    return kIOReturnError;
}
IOReturn LiuqinCameraClient::externalMethod(uint32_t selector,IOExternalMethodArguments *a,
                                           IOExternalMethodDispatch *,OSObject *,void *){
    if(!service||task!=current_task())return kIOReturnNotPrivileged;
    if(!a||selector>LQStop||a->scalarInputCount||a->scalarOutputCount||
       a->structureInputDescriptor||a->structureOutputDescriptor||a->asyncWakePort)
        return kIOReturnBadArgument;
    auto *s=service;
    uint64_t deadline=0;
    if(selector==LQNext)clock_interval_to_deadline(100,kMillisecondScale,&deadline);
    IOLockLock(s->gate);
    Result code=Result::Absent;
    while(s->online&&!closed&&!s->isInactive()){
        code=command(*s->board.capture,this,selector,a->structureInput,a->structureInputSize,
                     a->structureOutput,a->structureOutputSize);
        if(code!=Result::Wait||selector!=LQNext)break;
        uint64_t wake=deadline;
        if(s->board.poll){
            // Only poll a verified owner after Next has validated its handle.
            // Sleep releases the same lock used by close, unplug and stop.
            if(mach_absolute_time()>=deadline)break;
            uint32_t y=0,uv=0;
            LQLease lease{};
            const Result state=s->board.poll(s->board.ctx,mapping.generation,lease,y,uv);
            if(state==Result::Ok||state==Result::Fault){
                s->finishLocked(lease,y,uv,state==Result::Fault,mach_absolute_time());
                continue;
            }
            if(state!=Result::Wait){code=Result::Fault;break;}
            clock_interval_to_deadline(2,kMillisecondScale,&wake);
            if(wake>deadline)wake=deadline;
        }
        if(IOLockSleepDeadline(s->gate,&s->board,wake,THREAD_UNINT)==THREAD_TIMED_OUT&&wake==deadline)break;
    }
    if(!s->online||closed||s->isInactive())code=Result::Absent;
    if(code==Result::Ok){
        if(selector==LQStart)copyBytes(&mapping,a->structureOutput,sizeof mapping);
        if(selector==LQStop){mapping={};IOLockWakeup(s->gate,&s->board,false);}
    }else a->structureOutputSize=0;
    IOLockUnlock(s->gate);
    return asIOReturn(code);
}
IOReturn LiuqinCameraClient::clientMemoryForType(UInt32 type,IOOptionBits *opts,IOMemoryDescriptor **out){
    if(!service||task!=current_task())return kIOReturnNotPrivileged;
    if(type!=LQMapping||!opts||!out)return kIOReturnBadArgument;
    auto *s=service;
    *out=nullptr;
    IOLockLock(s->gate);
    if(!closed&&s->online&&!s->isInactive()&&s->board.capture->canMap(this,mapping)){
        auto *buffer=s->board.borrowBuffer(s->board.ctx,this,mapping.generation);
        if(buffer&&buffer->getLength()==mapping.bytes){
            buffer->retain();*out=buffer;*opts=kIOMapReadOnly;
        }
    }
    IOLockUnlock(s->gate);
    return *out?kIOReturnSuccess:kIOReturnNotReady;
}
void LiuqinCameraClient::cancel(){
    if(!service)return;
    auto *s=service;
    IOLockLock(s->gate);
    if(!closed){
        closed=true;mapping={};
        if(s->online)s->board.capture->disconnect(this);
        IOLockWakeup(s->gate,&s->board,false);
    }
    IOLockUnlock(s->gate);
}
IOReturn LiuqinCameraClient::clientClose(){
    cancel();
    if(!isInactive())terminate();
    return kIOReturnSuccess;
}
void LiuqinCameraClient::free(){
    cancel();
    if(service){service->release();service=nullptr;}
    IOUserClient::free();
}
