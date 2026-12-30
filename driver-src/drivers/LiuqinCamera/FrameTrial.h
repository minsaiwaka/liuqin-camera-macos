// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Pipeline.h"
namespace liuqin_camera {
// Private acceptance test, on a serialized board worker with a dedicated
// hardware reservation. Never run from probe(), start() or driver matching.
// There is no user client, file output, frame mapping or boot argument here.
struct TrialConsent {
    void *ctx;
    // One use, bound to this task and sensor, after explicit owner approval.
    bool (*consume)(void *,task_t,unsigned);
    // Check revocation, foreground status and teardown before each poll.
    bool (*allowed)(void *,task_t,unsigned);
    uint64_t (*ticks)(void *);
};
enum class TrialResult : unsigned {
    Denied, Unready, NoIdentity, StartFailed, Timeout, ReceiveError,
    InvalidFrame, IncompletePlanes, NoChange, StopFailed, Passed
};
struct TrialReport {
    TrialResult result;
    unsigned frames, slots;
};
class FrameTrial final {
    // Keep this single-use object in board-owned storage, off the kernel stack.
    Pipeline path;
    bool spent=false;
    static bool inspect(CameraBuffers&,const void *,const LQHandle&,const LQFrame&,
                        uint8_t *,bool&);
public:
    // Return status only. A pass is evidence of DMA activity, not calibration,
    // a color-space check, or permission to publish a CMIO device.
    FrameTrial(Registers io,CameraDomain d,CameraAccess a):path(io,d,a){}
    bool safe()const{return path.safe();}
    TrialReport run(TrialConsent,task_t,unsigned);
};
}
