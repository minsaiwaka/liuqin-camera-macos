// SPDX-License-Identifier: GPL-2.0-only
// SM8475 / liuqin, opt-in XNU identity test. No image capture, no VCM,
// EEPROM or flash writes. Register mappings never escape this worker.
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "CameraHardware.h"
#include "CameraGcc.h"
#include "CameraPower.h"
namespace {
using namespace liuqin_camera;
#if defined(LIUQIN_CAMERA_CONTROL_OWNER) && LIUQIN_CAMERA_CONTROL_OWNER == 1
constexpr bool boardDelegated=true;
#else
constexpr bool boardDelegated=false;
#endif
#if defined(LIUQIN_CAMERA_POWER_OWNER) && LIUQIN_CAMERA_POWER_OWNER == 1
constexpr bool powerDelegated=boardDelegated;
#else
constexpr bool powerDelegated=false;
#endif
static void inspect(unsigned mode){
    if(mode==4&&!powerDelegated)return;
    hardware::Device<4> d;
    for(unsigned i=0;i<4;i++)if(!d.mm[i].bind(ranges[i])){
        IOLog("[liuqin camera] map failed block=%u\n",i);return;
    }
    const bool resources=d.resources();
    // lqcam=3 is for a dedicated liuqin probe build with exclusive use
    // of AHB and XO. Do not perform a write for modes 1 or 2 here.
    const bool grant=boardDelegated&&(mode==3||mode==4)&&resources&&sm8550_apps_smmu_lock&&sm8550_apps_smmu_unlock;
    if(mode==4&&!grant)return;
    CameraGcc control(d.io());
    const auto result=control.begin(grant?ControlAccess::Exclusive:ControlAccess::Observe);
    if(mode>=3||result!=ControlResult::Ok)
        IOLog("[liuqin camera] control grant=%u result=%u mask=%u\n",
              unsigned(grant),unsigned(result),control.mask());
    if(result!=ControlResult::Ok)return;
    CameraPower power(d.io());
    if(mode==4){
        auto status=power.begin(PowerTarget::Control);
        IOLog("[liuqin camera] domain result=%u mask=%u\n",unsigned(status),power.mask());
        if(status!=PowerStatus::Ok){
            bool safe=power.finish(true);
            IOLog("[liuqin camera] domain clean=%u remaining=%u\n",unsigned(safe),power.mask());
            bool released=control.finish(safe);
            IOLog("[liuqin camera] control clean=%u remaining=%u\n",unsigned(released),control.mask());
            return;
        }
    }
    Sm8475 platform(d.io());
    const auto stage=platform.inspect();
    IOLog("[liuqin camera] stage=%u rails=%u mode=%u\n",unsigned(stage),unsigned(resources),mode);
    IOLog("[liuqin camera] gcc ahb=%x xo=%x hf=%x sf=%x\n",d.mm[0].read(4),d.mm[0].read(0x20),
          d.mm[0].read(0x10),d.mm[0].read(0x18));
    if(stage!=Stage::Gcc){
        const auto& c=d.mm[1];
        IOLog("[liuqin camera] power titan=%x ife0=%x\n",c.read(0x131dc),c.read(0x11004));
        if(stage!=Stage::Titan){
            IOLog("[liuqin camera] titan=%x ife0=%x pll=%x l=%x alpha=%x user=%x\n",
                  c.read(0x131e0),c.read(0x11008),c.read(0),c.read(0x10),c.read(0x14),c.read(0x18));
            IOLog("[liuqin camera] cci=%x cpas=%x camnoc=%x mclk2=%x mclk5=%x\n",
                  c.read(0x13144),c.read(0x13164),c.read(0x131ac),c.read(0x15050),c.read(0x150a4));
        }
    }
    bool clean=true;
    if((mode==2||grant)&&stage==Stage::Ok&&resources){
        Board board(platform.hardware());
        SensorControl cci(board.platform());
        for(unsigned i=0;i<2;i++){
            ModelRead model{};
            const bool found=cci.open(i?Lens::Rear:Lens::Front,model);
            clean=cci.close()&&platform.safe()&&!d.failed;
            // Reuse the identity transaction. Never retry a failed CCI read
            // or infer a chip ID from the route's expected model.
            if(model.complete)
                IOLog("[liuqin camera] %s model=0x%04x\n",i?"rear":"front",unsigned(model.value));
            else
                IOLog("[liuqin camera] %s model=unread\n",i?"rear":"front");
            IOLog("[liuqin camera] %s id_match=%u cci=%u stage=%u clean=%u\n",
                  i?"S5KJN1":"IMX596",unsigned(found),unsigned(cci.failure()),unsigned(platform.status()),unsigned(clean));
            if(!clean)break;
        }
    }
    if(mode==4){
        clean=power.finish(clean);
        IOLog("[liuqin camera] domain clean=%u remaining=%u\n",unsigned(clean),power.mask());
    }
    const bool returned=control.finish(clean);
    if(mode>=3||!returned)
        IOLog("[liuqin camera] control clean=%u remaining=%u\n",unsigned(returned),control.mask());
}
static void run(void *arg,wait_result_t){
    IOSleep(16000);
    inspect(unsigned(reinterpret_cast<uintptr_t>(arg)));
    thread_terminate(current_thread());
}
}
extern "C" void liuqin_camera_probe(void){
    unsigned mode=0;
    if(!PE_parse_boot_argn("lqcam",&mode,sizeof mode)||mode<1||mode>(powerDelegated?4u:3u))return;
    static unsigned once;
    if(__atomic_exchange_n(&once,1u,__ATOMIC_ACQ_REL))return;
    thread_t t=nullptr;
    if(kernel_thread_start(run,reinterpret_cast<void*>(uintptr_t(mode)),&t)==KERN_SUCCESS)thread_deallocate(t);
}
