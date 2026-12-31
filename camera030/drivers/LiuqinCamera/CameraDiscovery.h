// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraGcc.h"
#include "CameraPower.h"

namespace liuqin_camera {
// Hardware model reads only. The board owner has voted MMCX/MXC/CN0,
// serialized PM and checked the idle data lanes. No CSI or IFE mappings.
struct Discovery {
    const char *stage="waiting";
    unsigned code=0,mask=0;
    struct Outcome {
        unsigned error=0,hardware=0;
        bool read=false;
    } lens[2];
    bool safe=true;
    bool fail(const char *where,unsigned why=0){
        stage=where;
        code=why;
        return false;
    }
    bool scan(Registers io){
        stage="control";
        CameraGcc control(io);
        const auto c=control.begin(ControlAccess::Exclusive);
        if(c!=ControlResult::Ok){
            safe=c!=ControlResult::Unsafe;
            return fail("gcc",unsigned(c));
        }
        CameraPower power(io);
        const auto p=power.begin(PowerTarget::Control);
        if(p!=PowerStatus::Ok)fail("titan",unsigned(p));
        else{
            Sm8475 chip(io,true);
            Board board(chip.hardware(),SensorClock);
            const auto check=chip.inspect();
            if(check!=Stage::Ok)fail("roots",unsigned(check));
            else{
                stage="cci";
                for(unsigned i=0;i<2;i++){
                    SensorControl sensor(board.platform());
                    ModelRead id{};
                    const bool match=sensor.open(i?Lens::Rear:Lens::Front,id);
                    const bool closed=sensor.close();
                    lens[i]={unsigned(sensor.failure()),unsigned(chip.status()),id.complete};
                    if(!closed||!chip.safe()){
                        safe=false;
                        fail("sensor-release",i+1);
                        break;
                    }
                    if(match&&id.complete)mask|=1u<<i;
                }
            }
        }
        // A failed unwind takes the whole control path out of service.
        // Never publish a matching ID if a rail or gate has uncertain state.
        if(!power.finish(safe)){
            if(safe)fail("titan-release");
            safe=false;
        }
        if(!control.finish(safe)){
            if(safe)fail("gcc-release");
            safe=false;
        }
        if(!safe)mask=0;
        if(mask)stage="identified";
        return mask!=0;
    }
};
}
