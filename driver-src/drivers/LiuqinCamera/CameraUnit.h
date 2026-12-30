// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraReservation.h"
#include "CameraBoard.h"

namespace liuqin_camera {
// One off-stack owner per awake epoch. Reservations come from the APPS
// SMMU and power owner, never from a user client or kernel boot option.
// The owner keeps its resources and handlers online through stop().
class CameraUnit final {
    const CameraReservation res;
    const CameraIdentity identity;
    hardware::Map apps;
    CameraBus bus;
    const unsigned tested;
    CameraBoard board;
    bool used=false,closed=false,safe=true;
    ArmSmmu4KIo io();
    bool begin();
public:
    CameraUnit(CameraReservation,CameraIdentity,unsigned verified);
    CameraUnit(CameraReservation r,unsigned verified):CameraUnit(r,CameraIdentity::platform(),verified){}
    CameraUnit(const CameraUnit&)=delete;
    CameraUnit& operator=(const CameraUnit&)=delete;
    ~CameraUnit(){stop();}
    bool start(IOService *);
    TrialReport trial(TrialConsent,task_t,unsigned);
    bool stop();
};
}
