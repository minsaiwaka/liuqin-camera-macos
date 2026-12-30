// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include "Ife680.h"

namespace liuqin_camera {
// One-time kernel class registration. Does not create a device or start DMA.
bool prepareCameraClasses();
}

// Board lifetime: keep hardware and receiver contexts alive through stop().
// Bind only a provider which has checked the actual module IDs and verified
// that the IFE returns NV12. Dispatch completions from a worker, not an ISR.
struct LiuqinCameraBinding {
    liuqin_camera::Capture *capture;
    liuqin_camera::Ife680 *receiver;
    void *ctx;
    bool (*authorized)(void *,task_t); // verify the signed CMIO extension
    IOMemoryDescriptor *(*borrowBuffer)(void *,const void *owner,uint64_t generation);
    // Optional serialized poller for the first live bring-up. The callback
    // cannot run under an interrupt or re-enter planesReady.
    liuqin_camera::Result (*poll)(void *,uint64_t,LQLease&,uint32_t&,uint32_t&)=nullptr;
};
class LiuqinCamera final : public IOService {
    OSDeclareFinalStructors(LiuqinCamera)
    friend class LiuqinCameraClient;
    IOLock *gate=nullptr;
    LiuqinCameraBinding board={};
    bool online=false,published=false,drained=true;
    void finishLocked(LQLease,uint32_t,uint32_t,bool,uint64_t);
    bool shutdown();
public:
    bool start(IOService *) APPLE_KEXT_OVERRIDE;
    void stop(IOService *) APPLE_KEXT_OVERRIDE;
    void free() APPLE_KEXT_OVERRIDE;
    bool publish(const LiuqinCameraBinding&);
    // Called on the board work loop before power loss. Invalidate all
    // clients and remove references to the pipeline before notifying IOKit.
    bool withdraw();
    // Only the hardware worker may deliver the latched lease and IOVAs.
    // Never wait on that worker in drain() while holding the gate.
    void planesReady(LQLease armed,uint32_t y,uint32_t uv,bool error,uint64_t hostTicks);
};
