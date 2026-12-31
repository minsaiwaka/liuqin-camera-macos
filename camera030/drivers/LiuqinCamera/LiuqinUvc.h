// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stddef.h>
#include <stdint.h>
// Private link between the in-kernel class transport and the physical receiver.
// No user-client selectors, mmap or ability to open a lens from an IORegistry property.
extern "C" unsigned liuqin_uvc_probed();
extern "C" bool liuqin_uvc_start(uint32_t lens);
extern "C" bool liuqin_uvc_frame(uint32_t lens,uint8_t *dest,size_t size,uint64_t *sequence,unsigned timeoutMs);
extern "C" void liuqin_uvc_stop(uint32_t lens);
extern "C" void sheng_uvc_start(void);
