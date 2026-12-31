// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475.h"
#include "Ife680.h"
namespace liuqin_camera {
// Exclusive full IFE0 + CSID0, not the RDI-only lite path. Worker calls
// below must be serialized with Capture, including the completion handler.
struct CsiResources {
    void *ctx;
    // Report only routes with clocks, pinctrl, PHY, bus votes, and an
    // isolated camera domain available. No RDI or other concurrent owner.
    unsigned (*available)(void *);
    // On failure undo all partial setup. On success the MMIO windows are
    // accessible and the 400 MHz timer rate and fresh mapping are returned.
    bool (*claim)(void *,const void *,const Route&,const Layout&,uint64_t *,unsigned *);
    // Make only the requested slot writable by the IFE, revoke on completion.
    bool (*syncSlot)(void *,unsigned,bool);
    // Stop all in-flight writes before freeing the IOVA. Keep buffers and
    // translations quarantined on failure. Must support partial configuration.
    bool (*release)(void *,bool safe);
};
struct PlaneDone {
    LQLease lease;
    uint32_t y,uv;
    bool error;
};
class Csi680 final {
    Registers io;
    CsiResources resources;
    Window phy=Window::Count;
    bool pendingWrite=false;
    bool claimed=false,configured=false,streaming=false,broken=false;
    bool touched=false;
    uint32_t savedRoute=0;
    uint64_t generation=0;
    LQLease ticket={};
    uint32_t get(Window w,unsigned reg)const{return io.read(io.ctx,w,reg);}
    void put(Window w,unsigned reg,uint32_t v){io.write(io.ctx,w,reg,v);}
    bool freeBlocks()const;
    bool connect(const Route&);
    bool reset();
    void initLanes(unsigned);
    bool admit(const LQLease&);
    bool acquire(const void *,const Route&,const Layout&,uint64_t *);
    bool release();
    unsigned available()const;
public:
    Csi680(Registers r,CsiResources p):io(r),resources(p){}
    ~Csi680(){release();}
    Csi680(const Csi680&)=delete;
    Csi680& operator=(const Csi680&)=delete;
    IspAccess access();
    bool drained()const{return !pendingWrite&&!streaming&&!broken;}
    bool pending()const{return streaming&&pendingWrite;}
    // Call on the owning work loop. Do not reuse a scheduling epoch after
    // close. A returned completion goes directly to LiuqinCamera::planesReady.
    Result poll(uint64_t epoch,PlaneDone&);
};
} // namespace liuqin_camera
