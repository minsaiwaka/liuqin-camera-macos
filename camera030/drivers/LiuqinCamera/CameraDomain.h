// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Sensor.h"
#include "ArmSmmu4K.h"
namespace liuqin_camera {
// The board must hold an isolated, translation-only camera context. A failed
// detach leaves the memory pinned. Never select a bank used by another device.
struct CameraDomain {
    void *ctx;
    unsigned (*available)(void *);
    bool (*acquire)(void *,const Route&,unsigned *phyTimer);
    // Commit CPU-visible table changes before activation. The two camera
    // stream groups must remain blocked throughout a root change and TLBI.
    bool (*attach)(void *,const ArmSmmu4KConfig&,const ArmSmmu4KResult&,const uint64_t *);
    // On success there are no pending writes and all camera streams are
    // fenced. On failure retain every page, including the translation tables.
    bool (*detach)(void *);
    bool (*release)(void *,bool safe);
};
} // namespace liuqin_camera
