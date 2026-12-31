// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "Sm8475Resources.h"
#include "Sm8475VoteIo.h"
namespace liuqin_camera {
// Board policy, not a property supplied by the boot loader. Keep the
// APPS ownership limits of LiuqinWifi. UFS starts its eight attempts at
// offset one as well as zero. Leave its entire upper nine-bank window free.
struct BoardClaim {
    unsigned bank,asid,slots[8];
    bool same(const CameraReservation& g)const{
        if(g.bank!=bank||g.asid!=asid)return false;
        for(unsigned i=0;i<8;i++)if(g.slots[i]!=slots[i])return false;
        return true;
    }
    template<class Map> bool select(Map& m,PowerReceipt& r,unsigned retainedBank) {
        const unsigned id=m.read(0x20),id1=m.read(0x24),count=id&255,banks=id1&255;
        const unsigned pages=1u<<(((id1>>28)&7)+1),stage2=(id1>>16)&255;
        // Other APPS clients on this particular board use SMR.VALID.
        if((id1>>31)||!(id&(1u<<30))||!(id&(1u<<27))||(id&256)||
           (m.read(0)&0x40fu)!=0x406u||m.read(0x48)||count<8||count>128||
           ((id>>9)&15)<12||banks<=stage2+9||banks>96||banks>pages||
           (pages+banks)*4096>0x100000)return false;
        bool used[96]={};
        unsigned freeSlots[8]={},found=0,have=0;
        for(unsigned i=0;i<count;i++){
            const auto s=m.read(0x800+i*4),c=m.read(0xc00+i*4);
            if(c==~0u||s==~0u)return false;
            if(!(s>>31)){
                // Exclude stale disabled translations with nonzero routes.
                if(i<120&&c==0x20000&&found<8)freeSlots[found++]=i;
                continue;
            }
            if(!(c&0x30000)){
                if((c&255)>=banks)return false;
                used[c&255]=true;
            }
            for(unsigned k=0;k<8;k++){
                if((s^cameraSid(k))&0xffffu&~((s>>16)&0x7fffu))continue;
                if(s!=(0x80000000u|cameraSid(k))||i>=120||c!=0x20000||(have&(1u<<k)))return false;
                have|=1u<<k;
                slots[k]=i;
            }
        }
        unsigned next=0;
        for(unsigned k=0;k<8;k++)if(!(have&(1u<<k))){
            if(next>=found)return false;
            slots[k]=freeSlots[next++];
        }
        // Conservatively treat the low byte of both active ASIDs as used,
        // including when a client has chosen a 16-bit address-space ID.
        unsigned taken[8]={7};
        unsigned selected=~0u;
        for(unsigned b=stage2;b<banks;b++){
            if(b>=78){if(used[b])return false;continue;}
            const unsigned base=(pages+b)*4096;
            const auto ctl=m.read(base);
            if(ctl==~0u)return false;
            if(ctl&1){
                for(unsigned off=0x24;off<=0x2c;off+=8){
                    const unsigned val=m.read(base+off);
                    if(val==~0u)return false;
                    const unsigned a=(val>>16)&255;
                    taken[a/32]|=1u<<(a%32);
                }
                continue;
            }
            if(!b||b+9>=banks||b+8>=78||used[b]||ctl||m.read(base+0x58)||
               (retainedBank!=~0u&&retainedBank!=b))continue;
            selected=b;
        }
        if(selected==~0u)return false;
        unsigned a=3;
        for(;a<256;a++)if(!(taken[a/32]&(1u<<(a%32))))break;
        if(a==256||m.read(0x48))return false;
        bank=selected;asid=a;
        for(auto& x:r.banks)x=0;
        for(auto& x:r.slots)x=0;
        for(auto& x:r.asids)x=0;
        r.banks[bank/32]=1u<<(bank%32);
        r.asids[a/32]=1u<<(a%32);
        for(auto s:slots)r.slots[s/32]|=1u<<(s%32);
        return true;
    }
};
// Aggregate only this image's active DRV0 requests. The display uses
// its own voter. The Adreno CN0 enable stays asserted. No writes to
// the USB supplies and no release-to-zero of a shared BCM/ARC.
struct BoardFloor {
    CameraVotes held{};
    bool valid=false,stalled=false;
    static unsigned greater(unsigned a,unsigned b){return a>b?a:b;}
    static unsigned bandwidth(unsigned a,unsigned b){
        return 0x60000000u|(greater((a>>14)&16383,(b>>14)&16383)<<14)|greater(a&16383,b&16383);
    }
    // Only before the first streaming reservation. The CCI client does
    // not own, inspect or change USB PHY rails, video BCMs or DMA routes.
    template<class Write> bool control(const CameraVotes& v,Write write){
        if(valid||stalled||!v.mxc.addr||!v.mmcx.addr||!v.cn0.addr||
           !v.mxc.value||!v.mmcx.value||!v.cn0.value)return false;
        const VotePair req[]={v.mxc,v.mmcx,v.cn0};
        for(auto p:req)if(!write(p.addr,p.value)){stalled=true;return false;}
        held=v;
        return true;
    }
    template<class Write> bool acquire(CameraVotes plan,const UsbProof& usb,PowerReceipt& r,Write write){
        if(stalled||!usb.valid()||usb.phy!=plan.phy||usb.pll!=plan.pll||usb.xo!=plan.xo)return false;
        if(!valid&&held.cn0.addr&&
           (held.mxc.addr!=plan.mxc.addr||held.mmcx.addr!=plan.mmcx.addr||
            held.cn0.addr!=plan.cn0.addr||held.mxc.value>plan.mxc.value||
            held.mmcx.value>plan.mmcx.value||(plan.cn0.value&held.cn0.value)!=held.cn0.value))return false;
        if(valid){
            if(held.mm0.addr!=plan.mm0.addr||held.mm1.addr!=plan.mm1.addr||held.cn0.addr!=plan.cn0.addr||
               held.mxc.addr!=plan.mxc.addr||held.mmcx.addr!=plan.mmcx.addr||
               held.mxcCount!=plan.mxcCount||held.mmcxCount!=plan.mmcxCount)return false;
            plan.mm0.value=bandwidth(plan.mm0.value,held.mm0.value);
            plan.cn0.value|=held.cn0.value;
            plan.mm1.value|=held.mm1.value;
            plan.mxc.value=greater(plan.mxc.value,held.mxc.value);
            plan.mmcx.value=greater(plan.mmcx.value,held.mmcx.value);
        }
        const VotePair supply[]={plan.mxc,plan.mmcx,plan.cn0,plan.mm0,plan.mm1};
        for(auto v:supply)if(!write(v.addr,v.value)){stalled=true;return false;}
        held=plan;valid=true;
        r.mxc=plan.mxc.value;r.mmcx=plan.mmcx.value;r.cn0=plan.cn0.value;
        r.mm0=plan.mm0.value;r.mm1=plan.mm1.value;
        r.phyAddr=usb.phy;r.pllAddr=usb.pll;r.phyUv=880000;r.pllUv=1200000;
        return true;
    }
};
}
