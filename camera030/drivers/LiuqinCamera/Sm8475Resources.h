// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraReservation.h"
#include "QcomRpmh.h"
namespace liuqin_camera {
// SM8450 family camera HF path: qnm_camnoc_hf -> qns_mem_noc_hf
// (2 channels, 32 bytes). BCM units and width are from this device's AOP.
// References: Linux drivers/interconnect/qcom/{sm8450,bcm-voter}.c,
// drivers/clk/qcom/camcc-sm8450.c, sm8450.dtsi. Not SM8550 corner IDs.
struct VotePair { uint32_t addr,value; };
struct CameraVotes {
    VotePair mmcx,mxc,cn0,mm0,mm1;
    uint32_t phy,pll,xo,mmcxCount,mxcCount;
    static constexpr unsigned lowSvs=64, perPath=2097152;
    static bool corner(QcomRpmhResource r,VotePair& v){
        if(!r.level_count||r.level_count>16||r.levels[0])return false;
        for(unsigned i=1;i<r.level_count;i++)
            if(r.levels[i]<=r.levels[i-1])return false;
        unsigned idx=0;
        if(qcom_rpmh_level_index(&r,lowSvs,&idx)||idx>=r.level_count||r.levels[idx]<lowSvs)return false;
        v={r.address,idx};return true;
    }
    static bool lookup(const uint8_t *db,size_t len,const char *name,unsigned type,QcomRpmhResource& r){
        // BCM data uses a u32 unit, not a zero-terminated array of ARC levels.
        // Check the owner and duplicates separately from the corner decoder.
        auto le=[](const uint8_t *p){return unsigned(p[0])|(unsigned(p[1])<<8);};
        if(qcom_cmd_db_find(db,len,name,&r))return false;
        unsigned seen=0;
        uint8_t key[8]={};
        for(unsigned i=0;i<8&&name[i];i++)key[i]=name[i];
        for(unsigned s=0;s<8;s++){
            const auto *h=db+8+s*16;
            if(!le(h))break;
            const unsigned begin=144+le(h+2),count=le(h+6);
            if(begin>len||count>(len-begin)/24)return false;
            for(unsigned i=0;i<count;i++){
                const auto *p=db+begin+i*24;
                bool match=true;
                for(unsigned k=0;k<8;k++)if(p[k]!=key[k])match=false;
                if(!match)continue;
                if(seen++||le(h)!=type)return false;
                const unsigned aux=144+le(h+4)+le(p+22),n=le(p+20);
                if(aux>len||n>len-aux)return false;
                if(type==5){
                    if(n!=8||db[aux+7])return false;
                    for(unsigned j=0;j<4;j++)r.levels[j]=uint16_t(le(db+aux+2*j));
                    r.level_count=4;
                }
                if(type==3&&(!n||n>32||(n&1)))return false;
            }
        }
        return seen==1;
    }
    static bool plan(const uint8_t *db,size_t len,CameraVotes& out,bool identifyOnly=false){
        out={};
        QcomRpmhResource r[7]={};
        const char *names[]={"mmcx.lvl","mxc.lvl","CN0","MM0","MM1","ldob5","ldoc10"};
        if(!db||len<144||len>0x20000)return false;
        for(unsigned i=0;i<(identifyOnly?3u:7u);i++){
            const unsigned type=i<2?3:i<5?5:4;
            if(!lookup(db,len,names[i],type,r[i]))return false;
            const auto a=r[i].address;
            if(!a||(a&3u)||((a>>16)&7)!=type)return false;
            for(unsigned j=0;j<i;j++)if(r[j].address==a)return false;
        }
        CameraVotes v{};
        if(!corner(r[0],v.mmcx)||!corner(r[1],v.mxc))return false;
        // Supply addresses are cross-checked with the shared rail owner.
        // Do not reprogram or withdraw the votes used by USB and display.
        v.mmcxCount=r[0].level_count;v.mxcCount=r[1].level_count;
        v.cn0={r[2].address,0x60004001u};
        if(identifyOnly){out=v;return true;}
        v.phy=r[5].address;v.pll=r[6].address;
        QcomRpmhResource xo{};
        if(qcom_cmd_db_find(db,len,"xo.lvl",&xo)||((xo.address>>16)&7)!=3||
           (xo.address&3)||xo.address==v.mxc.addr||xo.address==v.mmcx.addr)return false;
        v.xo=xo.address;
        v.mm1={r[4].address,0x60000001u};
        if(r[3].level_count<3)return false;
        const auto unit=uint32_t(r[3].levels[0])|(uint32_t(r[3].levels[1])<<16);
        const auto width=r[3].levels[2];
        if(!unit||!width)return false;
        const uint64_t rate=uint64_t(perPath)*width*1000;
        const auto avg=(rate+uint64_t(unit)*64-1)/(uint64_t(unit)*64);
        const auto peak=(rate+uint64_t(unit)*32-1)/(uint64_t(unit)*32);
        if(!avg||peak>0x3fff)return false;
        v.mm0={r[3].address,0x60000000u|uint32_t((avg<<14)|peak)};
        out=v;return true;
    }
};
// The shared PM owner must aggregate votes across USB, display, memory and
// camera, fence suspend and hold the supplies until close. This structure
// is kernel-private. A board map or a compile-time constant is not a grant.
struct PowerReceipt {
    uint64_t epoch;
    uint32_t mmcx,mxc,cn0,mm0,mm1,phyAddr,pllAddr,phyUv,pllUv;
    uint32_t ifeHz,standby;
    unsigned banks[3],slots[4],asids[8];
    bool coherent,globalFaultIrq,contextIrq,coldPower,hfBranch;
    bool controls,awake,rateControl;
};
inline bool covers(const CameraVotes& v,const PowerReceipt& a){
    constexpr unsigned mask=0x3fff;
    return v.mm0.addr&&a.epoch&&a.controls&&a.awake&&a.globalFaultIrq&&a.contextIrq&&
        a.phyAddr==v.phy&&a.pllAddr==v.pll&&a.phyUv>=880000&&a.phyUv<=958000&&
        a.pllUv>=1200000&&a.pllUv<=1304000&&a.mmcx>=v.mmcx.value&&a.mmcx<v.mmcxCount&&
        a.mxc>=v.mxc.value&&a.mxc<v.mxcCount&&supportedIfeRate(a.ifeHz)&&
        (!a.rateControl||(a.coldPower&&(a.standby&8)&&a.ifeHz==594000000))&&
        !(a.standby&~9u)&&(!a.standby||a.coldPower)&&
        (a.cn0&v.cn0.value)==v.cn0.value&&(a.mm1&v.mm1.value)==v.mm1.value&&
        (a.mm0&0xe0000000u)==0x60000000u&&
        ((a.mm0>>14)&mask)>=((v.mm0.value>>14)&mask)&&(a.mm0&mask)>=(v.mm0.value&mask);
}
// Explicit reservations only. In addition to the current stream scan leave
// all eight warm-start candidates for both WLAN (78-bank upper limit) and
// native UFS. Reserve no slots above the 120-group APPS ownership limit.
inline bool restrictPool(CameraPool& p,uint32_t ids[8],const PowerReceipt& a,unsigned total,unsigned groups){
    if(total<10||total>96||groups<8||groups>128)return false;
    const unsigned top=total<78?total:78;
    bool bank=false,asid=false;
    unsigned count=0;
    for(unsigned i=0;i<3;i++)p.banks[i]=0;
    for(unsigned i=0;i<4;i++)p.slots[i]=0;
    for(unsigned b=0;b+8<top&&b+9<total;b++)
        if(a.banks[b/32]&(1u<<(b%32))){p.banks[b/32]|=1u<<(b%32);bank=true;}
    for(unsigned s=0;s<groups&&s<120;s++)
        if(a.slots[s/32]&(1u<<(s%32))){p.slots[s/32]|=1u<<(s%32);++count;}
    for(unsigned i=0;i<8;i++){
        // WLAN uses ASID 0x1c01. Exclude its low byte in 8-bit mode.
        ids[i]=a.asids[i]&(i?~0u:~3u);
        asid|=ids[i]!=0;
    }
    return count>=8&&bank&&asid;
}
struct SharedPower {
    void *context;
    bool (*hold)(void *,const CameraVotes&,PowerReceipt&);
    bool (*latched)(void *,uint64_t);
    bool (*quiet)(void *,uint64_t);
    bool (*pin)(void *,uint64_t,const CameraReservation&);
    bool (*drop)(void *,uint64_t);
    void (*isolate)(void *,uint64_t);
};
}
extern "C" bool liuqin_camera_bind_power(const liuqin_camera::SharedPower *);
