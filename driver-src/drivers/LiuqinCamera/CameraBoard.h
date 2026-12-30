// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraHardware.h"
#include "CameraGcc.h"
#include "CameraPower.h"
#include "CameraIdentity.h"
#include "CameraIommu.h"
#include "FrameTrial.h"

namespace liuqin_camera {
// One instance per power-management epoch. Allocate off-stack. The device
// owner serializes registration, withdrawal and sleep and retains the
// immutable signing configuration and allocator until shutdown finishes.
class CameraBoard final {
    hardware::Device<unsigned(Window::Count)> device;
    CameraGcc control;
    const ControlAccess access;
    CameraPower power;
    const PowerTarget target;
    CameraIdentity identity;
    CameraIommu iommu;
    CameraProvider provider;
    FrameTrial trial;
    const unsigned verified;
    bool spent=false,closed=false,safe=true;
    bool begin(unsigned);
public:
    // verifiedRoutes is board validation data, never supplied by a client.
    // Zero creates a trial-only instance that cannot publish a service.
    CameraBoard(CameraAllocator,CameraIdentity,unsigned verifiedRoutes,
                ControlAccess=ControlAccess::Observe,PowerTarget=PowerTarget::Observe);
    CameraBoard(const CameraBoard&)=delete;
    CameraBoard& operator=(const CameraBoard&)=delete;
    ~CameraBoard(){shutdown();}
    TrialReport testOne(TrialConsent,task_t,unsigned);
    bool publish(IOService *parent);
    bool shutdown();
};
}
