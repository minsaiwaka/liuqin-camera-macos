// SPDX-License-Identifier: GPL-2.0-only
#include "CameraUnit.h"
#include <IOKit/IOMapper.h>

namespace liuqin_camera {
namespace {
// Same SM8475 APPS window as the liuqin WLAN and UFS clients.
constexpr Range appsWindow={0x15000000,0x100000};
}
CameraUnit::CameraUnit(CameraReservation r,CameraIdentity id,unsigned verified):
    res(r),identity(id),bus(r,io()),tested(verified),
    board(bus.allocator(),id,verified,
          r.ownsColdPower?ControlAccess::Exclusive:ControlAccess::Observe,
          r.ownsColdPower?PowerTarget::Capture:PowerTarget::Observe){}
ArmSmmu4KIo CameraUnit::io(){
    using M=hardware::Map;
    return {&apps,appsWindow.size,
        [](void *p,size_t a,uint32_t *v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||!v||a>m.bytes-4||(a&3))return -1;
            *v=m.read(unsigned(a));return 0;
        },
        [](void *p,size_t a,uint64_t *v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||!v||a>m.bytes-8||(a&7))return -1;
            *v=*reinterpret_cast<volatile uint64_t*>(m.words+a/4);
            __asm__ volatile("dmb oshld":::"memory");
            return 0;
        },
        [](void *p,size_t a,uint32_t v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||a>m.bytes-4||(a&3))return -1;
            m.write(unsigned(a),v);return 0;
        },
        [](void *p,size_t a,uint64_t v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||a>m.bytes-8||(a&7))return -1;
            *reinterpret_cast<volatile uint64_t*>(m.words+a/4)=v;
            __asm__ volatile("dsb sy":::"memory");return 0;
        },
        [](void *){__asm__ volatile("dsb sy":::"memory");return 0;}};
}
bool CameraUnit::begin(){
    if(used||closed||!identity.configured()||IOMapper::gSystem)return false;
    auto a=bus.allocator();
    if(!a.available(a.context)||!res.drained(res.owner))return false;
    used=true;
    return apps.bind(appsWindow);
}
bool CameraUnit::start(IOService *parent){
    if(!parent||parent->isInactive()||!tested||(tested&~res.routes)||!begin())return false;
    if(board.publish(parent))return true;
    stop();return false;
}
TrialReport CameraUnit::trial(TrialConsent consent,task_t task,unsigned lens){
    if(tested||lens>1||!(res.routes&(1u<<lens))||!task||!identity.accepts(task)||
       !consent.consume||!consent.ticks||!consent.allowed||
       !consent.allowed(consent.ctx,task,lens))return {TrialResult::Denied,0,0};
    if(!begin())return {TrialResult::Unready,0,0};
    auto result=board.testOne(consent,task,lens);
    if(!stop())result.result=TrialResult::StopFailed;
    return result;
}
bool CameraUnit::stop(){
    if(!closed){
        closed=true;
        const bool stopped=board.shutdown();
        safe=stopped&&bus.reusable()&&(!used||(res.online(res.owner)&&res.drained(res.owner)));
        // The bus has already notified its owner for a quarantined bank.
        if(!safe&&bus.reusable()&&used)res.quarantine(res.owner);
    }
    return safe;
}
}
