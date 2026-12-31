// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraReservation.h"
namespace liuqin_camera {
// Boot-long kernel owner. allocate and release may sleep. commit and online
// run under the APPS lock, so neither may block. No properties supplied by
// userspace or the firmware boot arguments are accepted as a power grant.
struct BoardResources {
    void *context;
    bool (*allocate)(void *,CameraPool&,uint32_t asids[8]);
    bool (*release)(void *);
};
}
extern "C" void liuqin_camera_board_start(void);
