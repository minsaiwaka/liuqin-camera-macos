// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CameraIommu.h"

namespace liuqin_camera {
// The SM8475 power owner holds its votes, interrupts and exclusive bank
// assignment across an entire awake epoch. Never infer ownership from an
// idle bank. Slots must already belong to the camera, in the SID order in
// CameraLease. This object must outlive CameraBoard and any pending faults.
struct CameraReservation {
    unsigned routes, bank, asid, slots[8], timerHz;
    bool coherent;
    ReceiverGrant votes;
    void *owner;
    // IRQ-safe validity and CAMNOC drain checks. May run under the apps
    // SMMU lock. No sleeping or callbacks into the capture path.
    bool (*online)(void *); // power, votes, SID ownership, both fault IRQs
    bool (*drained)(void *);
    void (*quarantine)(void *); // pinned through reset, never reuse buffers
    // Additional explicit delegation for a cold board. A DMA lease alone
    // does not grant ownership of any camera power domain or GCC branch.
    bool ownsColdPower=false;
};
class CameraBus final {
    const CameraReservation region;
    ArmSmmu4KIo mmio;
    unsigned held=0;
    bool poisoned=false,locked=false;
    size_t bankOffset=0;
    static CameraBus& get(void *p){return *static_cast<CameraBus *>(p);}
    bool valid()const;
    bool enter(const CameraLease&);
    bool take(const Route&,CameraLease&,unsigned *);
    bool finish(bool);
    void leave();
    bool idle()const;
    bool clean(const uint64_t *,size_t);
    bool layout(bool initiating);
    bool writable(size_t,unsigned)const;
    ArmSmmu4KIo restricted();
public:
    // The owner maps the APPS SMMU once at 0x15000000. No user mapping.
    CameraBus(CameraReservation r,ArmSmmu4KIo io):region(r),mmio(io){}
    CameraBus(const CameraBus&)=delete;
    CameraBus& operator=(const CameraBus&)=delete;
    CameraAllocator allocator();
    bool reusable()const{return !held&&!locked&&!poisoned;}
};
}
