// SPDX-License-Identifier: GPL-2.0-only
#include "CameraBoard.h"
namespace liuqin_camera {
CameraBoard::CameraBoard(CameraAllocator allocator,CameraIdentity id,unsigned mask,ControlAccess grant,PowerTarget t):
    control(device.io()),access(grant),power(device.io()),target(t),identity(id),iommu(allocator,device.io()),
    provider(device.io(),iommu.domain(),identity.access(mask)),
    trial(device.io(),iommu.domain(),identity.access(0)),verified(mask){}

bool CameraBoard::begin(unsigned mask){
    if(spent||closed||!mask||(mask&~3u)||!identity.configured())return false;
    if(target!=PowerTarget::Observe&&(target!=PowerTarget::Capture||access!=ControlAccess::Exclusive))return false;
    spent=true;
    auto domain=iommu.domain();
    if((domain.available(domain.ctx)&mask)!=mask||
       !sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock)return false;
    for(unsigned i=0;i<unsigned(Window::Count);i++){
        if(i==unsigned(Window::Phy2)&&!(mask&1))continue;
        if(i==unsigned(Window::Phy3)&&!(mask&2))continue;
        if(!device.mm[i].bind(ranges[i]))return false;
    }
    // Power ownership is independent of the actual receiver lease.
    const auto result=control.begin(access);
    if(result!=ControlResult::Ok){safe=result!=ControlResult::Unsafe;return false;}
    Sm8475 chip(device.io());
    if(device.resources()&&power.begin(target)==PowerStatus::Ok&&chip.inspect()==Stage::Ok)return true;
    safe=control.finish(power.finish(true));
    return false;
}
TrialReport CameraBoard::testOne(TrialConsent consent,task_t owner,unsigned lens){
    if(verified||lens>LQRear||!owner||!identity.accepts(owner)||!consent.consume||
       !consent.allowed||!consent.ticks||!consent.allowed(consent.ctx,owner,lens))
        return {TrialResult::Denied,0,0};
    if(!begin(1u<<lens))return {safe?TrialResult::Unready:TrialResult::StopFailed,0,0};
    auto result=trial.run(consent,owner,lens);
    const bool clean=shutdown();
    if(result.result==TrialResult::StopFailed||!clean){
        safe=false;
        result.result=TrialResult::StopFailed;
    }
    return result;
}
bool CameraBoard::publish(IOService *parent){
    if(!parent||parent->isInactive()||!begin(verified))return false;
    if(provider.attach(parent))return true;
    shutdown();
    return false;
}
bool CameraBoard::shutdown(){
    if(!closed){
        closed=true;
        const bool drained=provider.withdraw();
        safe=safe&&drained&&trial.safe()&&!iommu.quarantined()&&!device.failed;
        if(!power.finish(safe))safe=false;
        if(!control.finish(safe))safe=false;
    }
    return safe;
}
}
