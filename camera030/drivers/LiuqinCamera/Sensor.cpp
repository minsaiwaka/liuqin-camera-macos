// SPDX-License-Identifier: GPL-2.0-only
// SM8475 CCI0 transactions with a fixed slave. No arbitrary register access
// from userspace. Register layout: Qualcomm CCI v2 (i2c-qcom-cci.c).
#include "Sensor.h"
namespace liuqin_camera {
namespace {
struct Setting { uint16_t reg, value; };
#include "SensorModes.inc"
constexpr unsigned status=0xc0c, mask=0xc04;
constexpr uint32_t resetAck=1u<<24;
constexpr uint32_t errors(unsigned m){return m ? 0x60ee6000u : 0x18000ee6u;}
constexpr unsigned bit(Resource r){return 1u<<unsigned(r);}
using R=Resource;
}
bool SensorControl::fail(Failure why){
    if(fault==Failure::None)fault=why;
    return false;
}
void SensorControl::clear(uint32_t bits){
    if(bits){ p.write(p.context,0xc08,bits); p.write(p.context,0xc00,1); }
}
bool SensorControl::wait(uint32_t done){
    const unsigned bad=errors(selected->sensor.master);
    for(unsigned i=0;i<1000;++i){
        const uint32_t bits=p.read(p.context,status)&(done|bad);
        if(bits){
            clear(bits);
            return (bits&bad)?fail(Failure::Transfer):true;
        }
        p.sleepUs(p.context,100);
    }
    return fail(Failure::Timeout);
}
bool SensorControl::resetMaster(unsigned frequency){
    if(frequency!=37500000 && frequency!=19200000)return fail(Failure::Clock);
    const bool fastClock=frequency==37500000;
    const unsigned m=selected->sensor.master,base=0x100+0x100*m;
    const uint32_t interrupts=resetAck|errors(m)|(0x11u<<(12*m));
    clear(p.read(p.context,status)&interrupts);
    p.write(p.context,mask,p.read(p.context,mask)|interrupts);
    // Local reset only. The other master may have been configured earlier.
    p.write(p.context,4,m?0x0003f001:0x000003f1);
    if(!wait(resetAck))return false;
    p.write(p.context,mask,p.read(p.context,mask)|interrupts);
    // liuqin uses a 1 MHz bus on 37.5 MHz CCI0. Keep 400 kHz for the slower test clock.
    p.write(p.context,base,fastClock?(16u<<16|22u):(20u<<16|28u));
    p.write(p.context,base+4,fastClock?(17u<<16|18u):(21u<<16|21u));
    p.write(p.context,base+8,fastClock?(16u<<16|15u):(13u<<16|18u));
    p.write(p.context,base+12,fastClock?24:32);
    p.write(p.context,base+16,fastClock?0x133:0x163);
    return true;
}
bool SensorControl::run(unsigned queue,const uint32_t *words,unsigned count){
    const unsigned m=selected->sensor.master, q=0x300+0x200*m+0x100*queue;
    const uint32_t done=(queue?1u:16u)<<(12*m);
    if(p.read(p.context,q+4)!=0)return fail(Failure::Busy);
    const auto stale=p.read(p.context,status)&(done|errors(m));
    if(stale&errors(m))return fail(Failure::Transfer);
    clear(stale);
    for(unsigned i=0;i<count;++i)p.write(p.context,q+16,words[i]);
    if(p.read(p.context,q+4)!=count)return fail(Failure::Fifo);
    p.write(p.context,q,count);
    p.write(p.context,8,1u<<(m*2+queue));
    return wait(done);
}
bool SensorControl::writeValue(uint16_t address,uint16_t value,unsigned bytes){
    uint32_t words[4]={1u|(unsigned(selected->sensor.address)<<4),
        9u|((2u+bytes)<<4)|(unsigned(address>>8)<<8)|(unsigned(address&255)<<16),0,0};
    words[1]|=uint32_t(bytes==2?value>>8:value&255)<<24;
    if(bytes==2)words[2]=value&255;
    words[bytes==2?3:2]=0x108;
    return run(0,words,bytes==2?4:3);
}
bool SensorControl::match(ModelRead& model){
    const auto &s=selected->sensor;
    const unsigned fifo=0x118+0x100*s.master;
    if(p.read(p.context,fifo+4))return fail(Failure::Fifo);
    const uint32_t tx[]={1u|(unsigned(s.address)<<4),
        0x29u|(unsigned(s.idRegister>>8)<<8)|(unsigned(s.idRegister&255)<<16),0x108u};
    const uint32_t rx[]={tx[0],0x2au};
    if(!run(0,tx,3)||!run(1,rx,2))return false;
    if(p.read(p.context,fifo+4)!=1)return fail(Failure::Fifo);
    const auto v=p.read(p.context,fifo);
    const uint16_t id=uint16_t((v&0xff00u)|((v>>16)&255u));
    model={id,true};
    return id==s.expectedId||fail(Failure::Identity);
}
bool SensorControl::powerUp(){
    const auto on=[this](Resource r){
        if(!p.vote(p.context,*selected,r,true))return fail(Failure::Power);
        enabled|=bit(r);return true;
    };
    if(!on(R::Digital))return false;
    if(selected->sensor.master==0){
        if(!on(R::IO)||!on(R::Analog))return false;
        p.sleepUs(p.context,2000);
        if(!on(R::ReleaseReset)||!on(R::Clock))return false;
        p.sleepUs(p.context,11000);
    }else{
        p.sleepUs(p.context,1000);
        if(!on(R::Analog)||!on(R::IO)||!on(R::FocusSupply)||!on(R::Clock)||!on(R::ReleaseReset))return false;
        p.sleepUs(p.context,10000);
    }
    return true;
}
bool SensorControl::mode(){
    const auto apply=[this](const auto &table,unsigned size){
        for(const auto &v:table)if(!writeValue(v.reg,v.value,size))return false;
        return true;
    };
    if(selected->sensor.master==0){
        if(!apply(frontSetup,1)||!apply(frontCrop,1)||!writeValue(0x0104,1,1))return false;
        const bool ok=writeValue(0x0340,6302,2)&&writeValue(0x0202,1000,2)&&
                      writeValue(0x0204,0,2)&&writeValue(0x0101,0,1);
        // Faulted queues must be isolated by reset rather than reused.
        return ok&&writeValue(0x0104,0,1);
    }
    constexpr Setting reset[]={{0x6028,0x4000},{0,3},{0,0x38e1},{0x001e,7},{0x6028,0x4000},{0x6010,1}};
    if(!apply(reset,2))return false;
    p.sleepUs(p.context,5000);
    if(!writeValue(0x6226,1,2))return false;
    p.sleepUs(p.context,10000);
    return apply(rearSetup,2)&&apply(rearBin,2)&&writeValue(0x0340,3164,2)&&
           writeValue(0x0202,3060,2)&&writeValue(0x0204,6u<<5,2)&&writeValue(0x0101,0,1);
}
bool SensorControl::open(Lens lens){
    ModelRead ignored;
    return open(lens,ignored);
}
bool SensorControl::open(Lens lens,ModelRead& model){
    model={};
    const Route *r=route(lens);
    if(selected||unsafe||!r)return false;
    fault=Failure::None;
    unsigned frequency=0;
    if(!p.claim||!p.drop||!p.vote||!p.read||!p.write||!p.sleepUs||!p.receiverArmed||
       !p.claim(p.context,*r,&frequency))return fail(Failure::Power);
    selected=r;
    if(frequency!=19200000&&frequency!=37500000)fail(Failure::Clock);
    if(fault==Failure::None&&powerUp()&&resetMaster(frequency)&&match(model))return true;
    close();return false;
}
bool SensorControl::start(){
    if(!selected||sending)return false;
    if(startArmed())return true;
    close();return false;
}
bool SensorControl::startArmed(){
    if(!selected||sending)return false;
    if(!p.receiverArmed(p.context,*selected))return fail(Failure::Receiver);
    if(fault!=Failure::None||!mode()||!writeValue(0x0100,1,1))return false;
    sending=true;
    return true;
}
bool SensorControl::standby(){
    if(!sending)return true;
    sending=false;
    return writeValue(0x0100,0,1);
}
bool SensorControl::close(){
    if(!selected)return !unsafe;
    bool ok=standby();
    const auto off=[this](Resource r){
        if(enabled&bit(r)){
            if(!p.vote(p.context,*selected,r,false))unsafe=true;
            enabled&=~bit(r);
        }
    };
    if(selected->sensor.master==0){
        off(R::Clock);p.sleepUs(p.context,1000);
        off(R::ReleaseReset);p.sleepUs(p.context,1000);
        off(R::Digital);off(R::IO);off(R::Analog);
    }else{
        off(R::ReleaseReset);off(R::Clock);off(R::FocusSupply);
        off(R::IO);off(R::Analog);p.sleepUs(p.context,1000);off(R::Digital);
    }
    p.drop(p.context,*selected);selected=nullptr;
    return (ok&&!unsafe)||fail(Failure::Shutdown);
}
} // namespace liuqin_camera
