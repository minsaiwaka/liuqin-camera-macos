// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board work loop only. Native.cpp is linked without __mod_init_func, as
// for the other built-in liuqin drivers. Keep the constructors out of probe.
#include "Native.h"
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/OSKextLib.h>

extern kmod_info_t g_kernel_kmod_info;
extern const OSMetaClass *liuqinCameraClientClass();
extern "C" void liuqinCameraStaticInit() __asm__("__GLOBAL__sub_I_Native.cpp");

namespace liuqin_camera {
namespace {
enum : unsigned { Cold, Loading, Ready, Failed };
unsigned state;
bool load(){
    auto service=OSSymbol::withCStringNoCopy("LiuqinCamera");
    auto client=OSSymbol::withCStringNoCopy("LiuqinCameraClient");
    bool ok=false;
    if(service&&client&&!OSMetaClass::getMetaClassWithName(service)&&
       !OSMetaClass::getMetaClassWithName(client)){
        void *token=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if(token){
            liuqinCameraStaticInit();
            // postModLoad must also run on a constructor error: it drops
            // the global metaclass registration lock and returns the error.
            ok=OSMetaClass::postModLoad(token)==kOSReturnSuccess&&
               LiuqinCamera::metaClass&&liuqinCameraClientClass()&&
               OSMetaClass::getMetaClassWithName(service)==LiuqinCamera::metaClass&&
               OSMetaClass::getMetaClassWithName(client)==liuqinCameraClientClass();
        }
    }
#if !defined(IOKIT_ENABLE_SHARED_PTR)
    if(client)client->release();
    if(service)service->release();
#endif
    return ok;
}
}
bool prepareCameraClasses(){
    unsigned expected=Cold;
    if(!__atomic_compare_exchange_n(&state,&expected,Loading,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return expected==Ready;
    const bool ok=load();
    // Never rerun static constructors, even after a partial registration.
    __atomic_store_n(&state,ok?Ready:Failed,__ATOMIC_RELEASE);
    return ok;
}
}
