// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Sensor.h"
#include "LiuqinCameraStream.h"

namespace liuqin_camera {
// One owner, one lens and up to three transfers per generation. The provider
// dispatches every method and completion on the same serialized work loop.
// Only the trusted camera extension may be a client. owner is an opaque
// kernel-side connection object, never derived from a user-supplied integer.
struct Layout {
    LQHandle handle;
    unsigned sensor, width, height, stride, frameBytes, slotBytes;
};
struct Receiver {
    void *context;
    uint32_t (*probed)(void *); // only after successful ID + receiver setup
    // Allocate new zeroed pages; map read-only to the authorized connection.
    // Do not expose an IOVA, CPU physical address or an MMIO mapping.
    bool (*prepare)(void *,const void *owner,const Route&,const Layout&);
    bool (*queue)(void *,const LQLease&);
    // Revoke access, stop and drain DMA, release mappings. Quarantine on
    // failed drain. Must also support partially completed prepare().
    bool (*retire)(void *,const Layout&);
};
enum class Result { Ok, Invalid, Busy, Absent, Wait, Fault };
class Capture final {
    enum class State { Idle, Writing, Ready, Held };
    struct Slot { State state; LQFrame frame; };
    Slot slots[LQSlots]={};
    SensorControl sensor;
    Receiver rx;
    Layout shape={};
    const void *owner=nullptr;
    uint64_t generation=0,serial=0,delivered=0;
    uint32_t detected=0;
    uint32_t activeInventory=0;
    uint32_t candidates()const;
    bool quarantined=false;
    bool queueFrameSlot(unsigned slot);
    bool drain();
    bool owns(const void *client,const LQHandle& handle)const;
public:
    Capture(Platform h,Receiver r):sensor(h),rx(r){}
    Capture(const Capture&)=delete;
    Capture& operator=(const Capture&)=delete;
    ~Capture(){drain();}
    // Probe once before publication on the serialized provider worker.
    // This reads the chip ID, then powers down. No DMA or mode writes.
    uint32_t probe(uint32_t requested=3);
    LQHardware info()const;
    Result start(const void *client,const LQRequest& request,LQHandle& handle);
    Result complete(const LQLease& ticket,uint64_t hostTicks,uint32_t produced);
    Result next(const void *client,const LQHandle& handle,LQFrame& frame);
    Result release(const void *client,const LQLease& ticket);
    Result stop(const void *client,const LQHandle& handle);
    void disconnect(const void *client);
    bool shutdown(){return drain();}
    bool boundTo(const Receiver &r)const{
        return r.context==rx.context&&r.probed==rx.probed&&r.prepare==rx.prepare&&
               r.queue==rx.queue&&r.retire==rx.retire;
    }
    bool canMap(const void *client,const LQHandle& h)const{return owns(client,h);}
};
} // namespace liuqin_camera
