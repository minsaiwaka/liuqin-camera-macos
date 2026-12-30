// SPDX-License-Identifier: GPL-2.0-only
// Camera subsystem on liuqin. Use only on a matched board with exclusive
// ownership of the two CCI0 masters. See docs/camera-development.md.
#pragma once
#include "Board.h"
namespace liuqin_camera {
enum class Window : unsigned { Gcc, Cam, Tlmm, Cci, Phy2, Phy3, Wrapper, Csid0, Ife0, Count };
struct Range { uint32_t base,size; };
constexpr Range ranges[]={
    {0x136000,0x1000},{CamCcBase,0x20000},{0xf100000,0x80000},{CCI0Base,CCI0Bytes},
    {frontPins.phyBase,0x2000},{rearPins.phyBase,0x2000},{0xacb6000,0x1000},
    {0xacb7000,0xd00},{0xac62000,0xf000}
};
static_assert(sizeof ranges/sizeof *ranges==unsigned(Window::Count));
struct Registers {
    void *ctx;
    uint32_t (*read)(void*,Window,unsigned);
    void (*write)(void*,Window,unsigned,uint32_t);
    void (*delay)(void*,unsigned);
    bool (*rail)(void*,Vote,bool);
    bool (*ready)(void*,const Route&);
};
enum class Stage : unsigned { Ok,Gcc,Titan,Source,Gate,Occupied,Pin,Power,Timeout,Restore };
// Granted by the SM8475 power and interconnect owner before a receiver
// starts. Bandwidth is in kB/s, as in the board's two ICC votes.
struct ReceiverGrant {
    unsigned ahbAvg,ahbPeak,hfAvg,hfPeak,ifeHz;
    bool exclusive,drained;
};
class Sm8475 final {
    Registers io;
    const Pins *active=nullptr;
    struct Saved {Window reg; unsigned off; uint32_t mask,old; bool update;};
    Saved undo[24]={};
    unsigned size=0;
    Stage fault=Stage::Ok;
    bool unsafe=false,receiver=false;
    uint32_t get(Window w,unsigned off)const{return io.read(io.ctx,w,off);}
    void put(Window w,unsigned off,uint32_t val){io.write(io.ctx,w,off,val);}
    bool fail(Stage s){fault=s;return false;}
    bool wait(Window,unsigned,uint32_t,uint32_t);
    bool keep(Window,unsigned,uint32_t,bool=false);
    bool gate(unsigned branch, unsigned source, unsigned cfg);
    bool pin(unsigned gpio,unsigned mode,bool low);
    bool claim(const Pins&,unsigned *);
    void drop();
    bool output(unsigned,bool);
    bool mclk(unsigned,unsigned,bool);
public:
    explicit Sm8475(Registers access):io(access){}
    Sm8475(const Sm8475&)=delete;
    Sm8475& operator=(const Sm8475&)=delete;
    Stage status()const{return fault;}
    bool safe()const{return !unsafe;}
    BoardOps hardware();
    // No writes. Only read CAM_CC after GCC AHB and XO are enabled.
    Stage inspect()const;
    // A separate clock owner lives for exactly one IOMMU lease. Never
    // release its gates while either the DMA engine or a route is live.
    bool claimReceiver(const Route&,const ReceiverGrant&);
    bool releaseReceiver(bool fenced);
    bool receiverReady()const;
private:
    unsigned receiverPort=0,receiverHz=0;
    bool roots(unsigned hz)const;
};
} // namespace liuqin_camera
