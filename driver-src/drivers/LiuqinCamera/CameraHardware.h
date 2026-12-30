// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <string.h>
#include "AppsSmmuLock.h"
#include "QcomRpmh.h"
#include "Sm8475.h"
namespace liuqin_camera::hardware {
struct Map {
    IOMemoryMap *mapping=nullptr;
    volatile uint32_t *words=nullptr;
    uint32_t bytes=0;
    Map()=default;
    Map(const Map&)=delete;
    Map& operator=(const Map&)=delete;
    ~Map(){if(mapping)mapping->release();}
    bool bind(Range r){
        if(mapping||r.size<4)return false;
        auto *mem=IODeviceMemory::withRange(r.base,r.size);
        if(!mem)return false;
        mapping=mem->map(kIOMapAnywhere|kIOMapInhibitCache);
        mem->release();
        if(!mapping)return false;
        words=reinterpret_cast<volatile uint32_t*>(mapping->getVirtualAddress());
        bytes=r.size;
        return words!=nullptr;
    }
    uint32_t read(unsigned a)const{
        if(!words||(a&3)||a>bytes-4)return ~0u;
        uint32_t v=words[a/4];
        __asm__ volatile("dmb oshld":::"memory");
        return v;
    }
    void write(unsigned a,uint32_t x){
        if(!words||(a&3)||a>bytes-4)return;
        words[a/4]=x;
        __asm__ volatile("dsb sy":::"memory");
    }
};
template<unsigned Windows> struct Device {
    static_assert(Windows==4||Windows==unsigned(Window::Count));
    Map mm[Windows],rsc;
    uint32_t railAddress[3]={};
    bool failed=false;
    static Device& self(void *p){return *static_cast<Device*>(p);}
    bool resources(){
        constexpr unsigned bytes=0x20000;
        Map db;
        if(!db.bind({0x80860000,bytes})||!rsc.bind({0x17a20000,0x10000}))return false;
        auto *copy=static_cast<uint8_t*>(IOMallocData(bytes));
        if(!copy)return false;
        for(unsigned i=0;i<bytes;i+=4){uint32_t v=db.read(i);memcpy(copy+i,&v,4);}
        const char *names[]={"ldoc1","ldoc7","bobc1"};
        bool ok=true;
        for(unsigned n=0;n<3;n++){
            QcomRpmhResource r={};
            if(qcom_cmd_db_find(copy,bytes,names[n],&r)||!r.address||(r.address&3)||r.address>0xfffffff0u){
                ok=false;break;
            }
            railAddress[n]=r.address;
        }
        IOFreeData(copy,bytes);
        return ok&&railAddress[0]!=railAddress[1]&&railAddress[1]!=railAddress[2]&&railAddress[0]!=railAddress[2];
    }
    bool rail(Vote v,bool enable){
        const unsigned i=unsigned(v);
        if(i>=3||!railAddress[i]||failed||!sm8550_apps_smmu_lock||!sm8550_apps_smmu_unlock)return false;
        // BOB also feeds WCD938x. Keep the same vote as AudioProbe and
        // never withdraw it behind the microphone driver's back.
        if(i==2&&!enable)return true;
        AppsSmmuLock lock;
        if(!lock.ready())return false;
        constexpr unsigned channel=2,base=0xd00;
        const auto rev=rsc.read(0);
        if(!rev||rev==~0u)return false;
        auto layout=qcom_rsc_layout(rev);
        const unsigned bank=base+channel*layout.tcs_stride;
        if((rsc.read(bank+layout.status)&1)==0||rsc.read(bank+layout.cmd_enable))return false;
        const uint32_t addr=railAddress[i];
        const uint32_t addrs[]={addr+8,addr,addr+4};
        const uint32_t data[]={i==2?2u:7u,i==0?1800u:(i==1?3100u:3300u),enable?1u:0u};
        const unsigned start=enable?0:2;
        QcomRpmhWrite writes[16];
        const unsigned count=qcom_rpmh_active_request(&layout,channel,addrs+start,data+start,3-start,writes,16);
        if(!count)return false;
        for(unsigned k=0;k<count;k++)rsc.write(base+writes[k].offset,writes[k].value);
        for(unsigned n=0;n<100;n++){
            IODelay(50);
            if((rsc.read(base+layout.irq_status)&(1u<<channel))&&(rsc.read(bank+layout.status)&1u)){
                const unsigned m=qcom_rpmh_finish(&layout,channel,writes,16);
                for(unsigned k=0;k<m;k++)rsc.write(base+writes[k].offset,writes[k].value);
                return true;
            }
        }
        failed=true;
        return false;
    }
    Registers io(){
        return {this,
            [](void *x,Window w,unsigned a){return unsigned(w)<Windows?self(x).mm[unsigned(w)].read(a):~0u;},
            [](void *x,Window w,unsigned a,uint32_t v){if(unsigned(w)<Windows)self(x).mm[unsigned(w)].write(a,v);},
            [](void *,unsigned us){if(us>=1000)IOSleep((us+999)/1000);else IODelay(us);},
            [](void *x,Vote v,bool on){return self(x).rail(v,on);},
            [](void *,const Route&){return false;}};
    }
};
} // namespace liuqin_camera::hardware
