// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "LiuqinCamera.h"
namespace liuqin_camera {
enum class Resource : uint8_t { Digital, Analog, IO, FocusSupply, Clock, ReleaseReset };
// All callbacks run on a serialized worker, never an interrupt handler.
// claim() reserves CCI0, initially holds reset, pins the clock and maps the
// CCI register window. read/write use ordered 32-bit relative MMIO. The
// platform provides reference-counted votes and restores its IRQ mask on drop.
struct Platform {
    void *context;
    bool (*claim)(void *,const Route&,unsigned *cciHz);
    void (*drop)(void *,const Route&);
    bool (*vote)(void *,const Route&,Resource,bool);
    uint32_t (*read)(void *,unsigned);
    void (*write)(void *,unsigned,uint32_t);
    void (*sleepUs)(void *,unsigned);
    bool (*receiverArmed)(void *,const Route&);
};
enum class Failure : uint8_t { None, Power, Clock, Busy, Timeout, Transfer, Fifo, Identity, Receiver, Shutdown };
// The two-byte chip model register, never a module serial or EEPROM.
// A completed read returning zero differs from a failed transaction.
struct ModelRead { uint16_t value; bool complete; };
class SensorControl final {
    Platform p;
    const Route *selected=nullptr;
    unsigned enabled=0;
    bool sending=false, unsafe=false;
    Failure fault=Failure::None;
    bool fail(Failure why);
    void clear(uint32_t bits);
    bool wait(uint32_t done);
    bool resetMaster(unsigned frequency);
    bool run(unsigned queue,const uint32_t *words,unsigned count);
    bool writeValue(uint16_t address,uint16_t value,unsigned bytes);
    bool powerUp();
    bool match(ModelRead&);
    bool mode();
public:
    explicit SensorControl(Platform platform):p(platform){}
    ~SensorControl(){close();}
    SensorControl(const SensorControl&)=delete;
    SensorControl& operator=(const SensorControl&)=delete;
    bool open(Lens);       // power and identity only
    bool open(Lens,ModelRead&);
    // The pipeline must stop DMA while CAMNOC/CPAS clocks are still voted.
    friend class Capture;
private:
    bool startArmed();
    bool standby();
public:
    bool start();          // only after CSI/ISP buffer arming
    bool close();          // standby, reset and release in module-specific order
    Failure failure()const{return fault;}
};
} // namespace liuqin_camera
