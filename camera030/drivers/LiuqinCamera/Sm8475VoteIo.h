// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "QcomRpmh.h"
namespace liuqin_camera {
// APPS RSC DRV0 active TCS2 is shared under AppsSmmuLock. Keep the
// interrupt enable untouched. Each request must witness a fresh completion.
struct RscAck {
    static constexpr unsigned base=0xd00,channel=2,bit=1u<<channel;
    static constexpr unsigned hwDone=(1u<<8)|(1u<<16);
    template<class Read> static bool received(const QcomRscLayout& l,Read read,
                                              uint32_t address,uint32_t value){
        unsigned b=base+channel*l.tcs_stride;
        auto s=read(base+l.irq_status),sts=read(b+l.status),cmd=read(b+l.cmd_data+4);
        return s!=~0u&&sts!=~0u&&cmd!=~0u&&(s&bit)&&(sts&1)&&
            (cmd&hwDone)==hwDone&&read(b+l.cmd_enable)==1&&read(b+l.wait_for_cmpl)==1&&
            read(b+l.cmd_addr)==address&&read(b+l.cmd_data)==value;
    }
    template<class Map,class Pause> static bool send(Map& m,Pause pause,uint32_t address,uint32_t value){
        const auto rev=m.read(0),major=(rev>>16)&255;
        if(!address||(address&3)||major<2||major>3)return false;
        const auto l=qcom_rsc_layout(rev);
        const auto b=base+channel*l.tcs_stride;
        const auto idle=[&](){
            const auto v=m.read(b+l.status);
            return v!=~0u&&(v&1)&&!m.read(b+l.cmd_enable)&&
                !(m.read(b+l.control)&(1u<<24))&&!(m.read(base+l.irq_status)&bit);
        };
        if(!idle())return false;
        QcomRpmhWrite w[12];
        const unsigned n=qcom_rpmh_active_request(&l,channel,&address,&value,1,w,12);
        if(!n)return false;
        for(unsigned i=0;i<n;i++){
            const unsigned a=base+w[i].offset;
            m.write(a,w[i].value);
            if(i==1&&(m.read(base+l.irq_status)&bit))return false;
            if(a==b+l.control&&i+1<n&&m.read(a)!=w[i].value)return false;
        }
        for(unsigned n=0;n<200;n++){
            pause(50);
            if(!received(l,[&](unsigned a){return m.read(a);},address,value))continue;
            const unsigned end=qcom_rpmh_finish(&l,channel,w,12);
            if(!end)return false;
            for(unsigned j=0;j<end;j++)m.write(base+w[j].offset,w[j].value);
            return idle();
        }
        // Never clear another client's request or reset a stalled sequencer.
        return false;
    }
};
// USB is already the owner of both supplies. This is a read-only observer
// of its actual mode, voltage, enable and XO transactions, not a PMIC read.
struct UsbProof {
    uint32_t phy,pll,xo,count;
    bool record(uint32_t address,uint32_t value,bool ack){
        if(!ack||count>=7||!address||(address&3u)){count=8;return false;}
        if(count==0||count==3){
            if(address<12||((address>>16)&7)!=4){count=8;return false;}
            if(!count)phy=address-8;
            else pll=address-8;
        }
        if(count==6)xo=address;
        const unsigned a[]={phy+8,phy,phy+4,pll+8,pll,pll+4,xo};
        constexpr unsigned d[]={7,880,1,7,1200,1,3};
        if(address!=a[count]||value!=d[count]||(count>=3&&pll==phy)||
           (count==6&&((address>>16)&7)!=3)){count=8;return false;}
        ++count;
        return true;
    }
    bool valid()const{return count==7&&phy&&pll&&xo;}
};
}
