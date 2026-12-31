// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Board.h"
namespace liuqin_camera {
bool Board::reserve(const Route& r,unsigned *frequency){
    if(!frequency||bad||pins||!ops.reserve||!ops.restore||!ops.drive||!ops.supply||
       !ops.clock||!ops.cciRead||!ops.cciWrite||!ops.delay||!ops.armed)return false;
    const bool front=r.sensor.master==0;
    const Pins &set=front?frontPins:rearPins;
    if(r.sensor.controller||r.sensor.master>1||r.sensor.address!=16||r.lanes!=4||
       r.mclkHz!=SensorClock||r.reset!=set.reset||r.mclk!=(front?5u:2u)||r.csi!=(front?2u:3u))
        return false;
    if(!ops.reserve(ops.context,r,set,frequency))return false;
    pins=&set;
    if((cciRate!=CCIClock&&cciRate!=SensorClock)||*frequency!=cciRate){restore(r);return false;}
    return true;
}
bool Board::change(const Route& r,Resource id,bool on){
    if(!pins||r.reset!=pins->reset)return false;
    const bool front=r.sensor.master==0;
    void *p=ops.context;
    bool success=false;
    switch(id){
    case Resource::Digital:success=ops.drive(p,pins->dvdd,on);break;
    case Resource::IO:success=ops.supply(p,Vote::Pm8350cL1_1800,on);break;
    case Resource::FocusSupply:
        if(front)return false;
        success=ops.supply(p,Vote::Pm8350cL7_3100,on);break;
    case Resource::Clock:success=ops.clock(p,r.mclk,SensorClock,on);break;
    case Resource::ReleaseReset:success=ops.drive(p,pins->reset,on);break;
    case Resource::Analog:
        if(front&&on){
            if(!ops.supply(p,Vote::Pm8350cBob,true))return false;
            bob=true;
        }
        success=ops.drive(p,pins->avdd,on);
        if(bob&&(!on||!success)){
            if(!ops.supply(p,Vote::Pm8350cBob,false)){bad=true;success=false;}
            else bob=false;
        }
        break;
    }
    if(on&&success&&(id==Resource::Analog||id==Resource::Digital))ops.delay(p,100);
    if(!success&&!on)bad=true;
    return success;
}
void Board::restore(const Route& r){
    if(!pins)return;
    if(bob){
        if(ops.supply(ops.context,Vote::Pm8350cBob,false))bob=false;
        else bad=true;
    }
    ops.restore(ops.context,r,*pins);
    pins=nullptr;
}
Platform Board::platform(){
    return {this,
        [](void *p,const Route& r,unsigned *hz){return static_cast<Board*>(p)->reserve(r,hz);},
        [](void *p,const Route& r){static_cast<Board*>(p)->restore(r);},
        [](void *p,const Route& r,Resource v,bool on){return static_cast<Board*>(p)->change(r,v,on);},
        [](void *p,unsigned offset)->uint32_t{
            auto *b=static_cast<Board*>(p);
            if(!b->pins||offset>=CCI0Bytes||(offset&3))return ~0u;
            return b->ops.cciRead(b->ops.context,offset);
        },
        [](void *p,unsigned offset,uint32_t value){
            auto *b=static_cast<Board*>(p);
            if(b->pins&&offset<CCI0Bytes&&!(offset&3))b->ops.cciWrite(b->ops.context,offset,value);
        },
        [](void *p,unsigned us){auto *b=static_cast<Board*>(p);b->ops.delay(b->ops.context,us);},
        [](void *p,const Route& r){
            auto *b=static_cast<Board*>(p);
            return b->pins&&!b->bad&&b->ops.armed(b->ops.context,r);
        }};
}
} // namespace liuqin_camera
