// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraHardware.h"
#include "CameraGcc.h"
#include "CameraPower.h"
#include "CameraPll.h"
#include "CameraReservation.h"
#include "CameraBuffers.h"
#include "UvcFrame.h"

namespace liuqin_camera {
// A single serialized controller owns both sensors. Each activation uses
// a fresh hardware lifetime, even on a switch between two USB ports.
class UvcSource final {
    CameraReservation res;
    hardware::Device<unsigned(Window::Count)> dev;
    Registers io;
    CameraGcc control;
    CameraPower power;
    CameraPll pll;
    CameraBus bus;
    CameraIommu iommu;
    CameraBuffers memory;
    Csi680 csi;
    Ife680 isp;
    Sm8475 chip;
    Board board;
    Capture capture;
    bool dirty=false,finished=false;
    LQHandle handle{};
    unsigned selected=2;
    uint64_t last=0;
    Registers sensorOps();
    static UvcSource& ref(void *x){return *static_cast<UvcSource*>(x);}
    bool online()const;
public:
    UvcSource(CameraReservation,ArmSmmu4KIo);
    unsigned identify(unsigned lens,const char *&stage);
    bool start(unsigned);
    bool frame(unsigned,uint8_t *,size_t,uint64_t *,unsigned);
    bool finish();
    bool drained()const{return csi.drained()&&!memory.quarantined()&&!iommu.quarantined();}
};
}
