// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Native.h"
#include "CameraBuffers.h"
namespace liuqin_camera {
// One board, two lenses, one shared IFE. The caller supplies exclusive
// hardware access and a signed-client verifier. Keep the context alive
// until the IOService's stop() has fully drained all pending transfers.
struct CameraAccess {
    void *context;
    bool (*authorize)(void *,task_t);
    unsigned tested;  // only routes with validated plane/format output
};
class Pipeline final {
    friend class FrameTrial;
    Registers io;
    CameraAccess access;
    unsigned trialMask=0;
    CameraBuffers memory;
    Csi680 csi;
    Ife680 isp;
    Sm8475 chip;
    Board board;
    Capture capture;
    Registers sensorOps();
    CsiResources resources();
    static Pipeline& ref(void *x){return *static_cast<Pipeline*>(x);}
public:
    Pipeline(Registers,CameraDomain,CameraAccess);
    Pipeline(const Pipeline&)=delete;
    Pipeline& operator=(const Pipeline&)=delete;
    bool readyToPublish()const;
    bool safe()const{return chip.safe()&&!memory.quarantined();}
    bool publish(LiuqinCamera&);
};

// Own one published instance, including its capture buffers. Call attach
// only from the serialized board worker after Native.cpp metaclass loading,
// authorization setup and validation of the physical lenses. On sleep,
// unregister before relinquishing the board resources. A fresh instance is
// required on resume so a stale client can never reach the new pipeline.
class CameraProvider final {
    Pipeline path;
    LiuqinCamera *node=nullptr;
    bool started=false,clean=true;
public:
    CameraProvider(Registers io,CameraDomain d,CameraAccess a):path(io,d,a){}
    CameraProvider(const CameraProvider&)=delete;
    CameraProvider& operator=(const CameraProvider&)=delete;
    ~CameraProvider(){withdraw();}
    bool attach(IOService *parent);
    bool withdraw();
};
} // namespace liuqin_camera
