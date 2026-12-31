// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CameraIommu.h"

namespace liuqin_camera {
// The SM8475 power owner holds its votes, interrupts and exclusive bank
// assignment across an entire awake epoch. Never infer ownership from an
// idle bank. The eight delegated slots may arrive in any order. This
// object must outlive CameraBoard and any pending faults.
struct CameraReservation {
    unsigned routes, bank, asid, slots[8], timerHz;
    bool coherent;
    ReceiverGrant votes;
    void *owner;
    // IRQ-safe validity and CAMNOC drain checks. May run under the apps
    // SMMU lock. No sleeping or callbacks into the capture path.
    bool (*online)(void *); // power, votes, SID ownership and shared APPS fault handler
    bool (*drained)(void *);
    void (*quarantine)(void *); // pinned through reset, never reuse buffers
    // Additional explicit delegation for a cold board. A DMA lease alone
    // does not grant ownership of any camera power domain or GCC branch.
    bool ownsColdPower=false;
    // Without this delegation online() also covers the context interrupt.
    // armcpu has no detach hook: only delegate a boot-long exclusive bank.
    bool ownsContextIrq=false;
    // Only already configured, non-voted PLLs. Bit 0 = PLL0, bit 3 = PLL3.
    unsigned standbyPlls=0;
    bool rateControl=false;
};
// A boot/PM owner can delegate a range instead of fixing the slot numbers.
// All set bits are reserved to this camera for the lifetime of the grant,
// including when the receiver is stopped. No inference from idle registers.
struct CameraPool {
    CameraReservation grant; // owner supplies the ASID, timer and existing votes
    uint32_t banks[3], slots[4];
    // Held by the platform, shared with the display and USB. The camera
    // must never lower, remove or reprogram either vote.
    uint32_t phyMicrovolts, pllMicrovolts;
    // Commit the exact tuple under the APPS lock. Failure leaves all
    // allocations unchanged. For pre-allocated pools this stays null.
    bool (*commit)(void *,const CameraReservation&)=nullptr;
};
CameraReservation assignCamera(const CameraPool&,const ArmSmmu4KIo&);
class CameraBus final {
    const CameraReservation region;
    ArmSmmu4KIo mmio;
    unsigned selected[8]={};
    unsigned held=0;
    bool poisoned=false,locked=false;
    size_t bankOffset=0;
    static CameraBus& get(void *p){return *static_cast<CameraBus *>(p);}
    bool online()const;
    bool valid()const;
    bool enter(const CameraLease&);
    bool take(const Route&,CameraLease&,unsigned *);
    bool finish(bool);
    void leave();
    bool idle()const;
    bool clean(const uint64_t *,size_t);
    bool layout(bool initiating);
    bool bindStreams(CameraLease&);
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
