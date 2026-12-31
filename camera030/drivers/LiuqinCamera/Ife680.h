// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Board.h"
#include "Capture.h"
namespace liuqin_camera {
enum class Block {Csid, Ife};
struct IspAccess {
    void *context;
    // Return the verified hardware mask. No untested camera is advertised.
    unsigned (*usable)(void *);
    // Only a full IFE, never a lite block. Own fresh cleared pages, the camera
    // SMMU mapping, CSIPHY, CSID routing, IRQ and clocks until drain().
    bool (*acquire)(void *,const void *,const Route&,const Layout&,uint64_t *iova);
    void (*write)(void *,Block,uint32_t offset,uint32_t word);
    // Synchronize the sole outstanding plane pair for the next DMA access.
    bool (*sync)(void *,unsigned slot,bool forDevice);
    // Guarantee no write when unarmed. Admit the next frame at a boundary.
    bool (*admit)(void *,const LQLease&);
    bool (*drain)(void *);
};
class Ife680 final {
    IspAccess hw;
    Layout shape={};
    uint32_t base=0;
    LQLease pending[LQSlots]={};
    unsigned head=0,count=0;
    bool acquired=false,configured=false,active=false,bad=false;
    void setup(const Route&);
    bool submit();
    bool prepare(const void *,const Route&,const Layout&);
    bool queue(const LQLease&);
    bool retire();
public:
    explicit Ife680(IspAccess ops):hw(ops){}
    Ife680(const Ife680&)=delete;
    Ife680& operator=(const Ife680&)=delete;
    ~Ife680(){retire();}
    bool armed(const Route& r)const;
    Receiver receiver();
    // Caller serializes with queue and stop. The ISR worker supplies the
    // lease copied when arming and both plane-complete addresses. The
    // sequence number disambiguates later reuse of the same physical slot.
    // On Fault abort the session before releasing or remapping pages.
    Result finish(LQLease armed,uint32_t y,uint32_t uv,bool error,LQLease& ticket,uint32_t& bytes);
};
} // namespace liuqin_camera
