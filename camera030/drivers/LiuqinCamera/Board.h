// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Sensor.h"
namespace liuqin_camera {
// Board constants are for liuqin only. Values below are DT byte addresses;
// map only the named device window, never export a mapping to user space.
struct Pins {
    uint8_t cciPinA, cciPinB, mclk, reset, dvdd, avdd;
    unsigned analogMicrovolts, phyBase;
};
inline constexpr Pins frontPins={110,111,105,127,74,119,2900000,0xace8000};
inline constexpr Pins rearPins={112,113,102,126,85,52,2800000,0xacea000};
constexpr uint32_t CCI0Base=0xac15000, CCI0Bytes=4096, CamCcBase=0xade0000;
constexpr uint32_t CCIClock=37500000, CciBusHz=1000000, SensorClock=19200000;
constexpr uint32_t CamnocAxi=300000000;
enum class Vote { Pm8350cL1_1800, Pm8350cL7_3100, Pm8350cBob };
// Reservation requires an exact SM8475 board match, pinmux ownership, reset
// asserted, 37.5 MHz CCI0 and active Titan domain. Preserve shared votes.
// Unsuccessful reservations must have no side effects. Release restores
// pinmux and CCI masks only; CSI and DMA have independent resource lifetimes.
struct BoardOps {
    void *context;
    bool (*reserve)(void *,const Route &,const Pins &,unsigned *controllerRate);
    void (*restore)(void *,const Route &,const Pins &);
    bool (*drive)(void *,unsigned gpio,bool level);
    bool (*supply)(void *,Vote,bool enable);
    bool (*clock)(void *,unsigned mclk,unsigned hz,bool enable);
    uint32_t (*cciRead)(void *,unsigned offset);
    void (*cciWrite)(void *,unsigned offset,uint32_t value);
    void (*delay)(void *,unsigned us);
    bool (*armed)(void *,const Route&);
};
class Board final {
    BoardOps ops;
    const unsigned cciRate;
    const Pins *pins=nullptr;
    bool bob=false, bad=false;
    bool reserve(const Route &,unsigned *);
    bool change(const Route &,Resource,bool);
    void restore(const Route &);
public:
    explicit Board(BoardOps platform,unsigned rate=CCIClock):ops(platform),cciRate(rate){}
    Board(const Board&)=delete;
    Board& operator=(const Board&)=delete;
    Platform platform();
};
} // namespace liuqin_camera
