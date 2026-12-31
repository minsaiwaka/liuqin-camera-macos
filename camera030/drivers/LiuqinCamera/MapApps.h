// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "CameraHardware.h"
#include "CameraReservation.h"
namespace liuqin_camera {
namespace {
// Same SM8475 APPS window as the liuqin WLAN and UFS clients.
constexpr Range appsWindow={0x15000000,0x100000};
ArmSmmu4KIo appsIo(hardware::Map& apps){
    using M=hardware::Map;
    return {&apps,appsWindow.size,
        [](void *p,size_t a,uint32_t *v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||!v||a>m.bytes-4||(a&3))return -1;
            *v=m.read(unsigned(a));return 0;
        },
        [](void *p,size_t a,uint64_t *v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||!v||a>m.bytes-8||(a&7))return -1;
            *v=*reinterpret_cast<volatile uint64_t*>(m.words+a/4);
            __asm__ volatile("dmb oshld":::"memory");
            return 0;
        },
        [](void *p,size_t a,uint32_t v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||a>m.bytes-4||(a&3))return -1;
            m.write(unsigned(a),v);return 0;
        },
        [](void *p,size_t a,uint64_t v){
            auto &m=*static_cast<M*>(p);
            if(!m.words||a>m.bytes-8||(a&7))return -1;
            *reinterpret_cast<volatile uint64_t*>(m.words+a/4)=v;
            __asm__ volatile("dsb sy":::"memory");return 0;
        },
        [](void *){__asm__ volatile("dsb sy":::"memory");return 0;}};
}
}
}
