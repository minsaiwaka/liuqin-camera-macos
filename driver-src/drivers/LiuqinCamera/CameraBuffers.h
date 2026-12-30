// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Csi680.h"
#include "CameraDomain.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
namespace liuqin_camera {
class CameraBuffers final {
    friend class FrameTrial;
    struct Table {
        IOBufferMemoryDescriptor *storage=nullptr;
        ArmSmmu4KConfig config={};
        ArmSmmu4KResult result={};
    };
    Table tables[LQSlots]={};
    CameraDomain domain;
    IOBufferMemoryDescriptor *frames=nullptr;
    const void *owner=nullptr;
    uint64_t epoch=0;
    unsigned active=LQSlots;
    bool claimed=false,poisoned=false;
    bool prepare(const Layout&);
    bool acquire(const void *,const Route&,const Layout&,uint64_t *,unsigned *);
    bool sync(unsigned,bool);
    bool release(bool);
    void freeAll();
public:
    explicit CameraBuffers(CameraDomain d):domain(d){}
    ~CameraBuffers(){release(false);}
    CameraBuffers(const CameraBuffers&)=delete;
    CameraBuffers& operator=(const CameraBuffers&)=delete;
    CsiResources resources();
    // Native.cpp checks the requesting task, the handle and length before
    // retaining this descriptor under the service lock. Never return tables.
    IOMemoryDescriptor *borrow(const void *,uint64_t)const;
    bool quarantined()const{return poisoned;}
};
} // namespace liuqin_camera
