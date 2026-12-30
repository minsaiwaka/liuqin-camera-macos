// SPDX-License-Identifier: BSD-2-Clause-Patent
// Frames are read-only, single-owner leases. Only a successful release lets
// the camera provider reuse the slot. Absolutely no physical addresses here.
#pragma once
#include <stddef.h>
#include <stdint.h>
#define LIUQIN_CAMERA_SERVICE "LiuqinCamera"
enum { LQVersion=1, LQInfo=0, LQStart=1, LQNext=2, LQRelease=3, LQStop=4, LQMapping=0,
       LQFront=0, LQRear=1, LQSlots=3, LQMaxBytes=64*1024*1024 };
typedef struct { uint32_t version, available; } LQHardware;
typedef struct { uint32_t version, sensor; } LQRequest;
typedef struct { uint64_t generation, bytes; } LQHandle;
typedef struct { uint64_t generation, sequence; uint32_t slot,reserved; } LQLease;
typedef struct {
    LQLease ref;
    uint64_t hostTicks;
    uint32_t sensor, width, height, stride, offset, bytes;
} LQFrame;
#ifdef __cplusplus
static_assert(sizeof(LQFrame)==56 && sizeof(LQLease)==24 && sizeof(LQHandle)==16,"camera ABI");
#endif
#ifdef __cplusplus
extern "C" {
#endif
int LQConvert(const LQHandle*,const LQFrame*,uint32_t sensor,const uint8_t*,size_t,
              uint8_t*,size_t,size_t,uint8_t*,size_t,size_t,unsigned,unsigned);
#ifdef __cplusplus
}
#endif

