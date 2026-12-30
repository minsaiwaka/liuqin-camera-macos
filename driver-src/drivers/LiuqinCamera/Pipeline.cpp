// SPDX-License-Identifier: GPL-2.0-only
#include "Pipeline.h"
namespace liuqin_camera {
Pipeline::Pipeline(Registers r,CameraDomain d,CameraAccess a):
    io(r),access(a),memory(d),csi(io,resources()),isp(csi.access()),chip(sensorOps()),
    board(chip.hardware()),capture(board.platform(),isp.receiver()){}
Registers Pipeline::sensorOps(){
    if(!io.read||!io.write||!io.delay||!io.rail)return {};
    return {this,
        [](void *x,Window w,unsigned a){auto &r=ref(x).io;return r.read(r.ctx,w,a);},
        [](void *x,Window w,unsigned a,uint32_t v){auto &r=ref(x).io;r.write(r.ctx,w,a,v);},
        [](void *x,unsigned us){auto &r=ref(x).io;r.delay(r.ctx,us);},
        [](void *x,Vote v,bool on){auto &r=ref(x).io;return r.rail(r.ctx,v,on);},
        [](void *x,const Route& r){auto &s=ref(x);return s.chip.safe()&&s.isp.armed(r);}};
}
CsiResources Pipeline::resources(){
    return {this,
        [](void *x){
            auto &s=ref(x);
            auto b=s.memory.resources();
            const auto candidates=s.trialMask?s.trialMask:s.access.tested;
            return s.chip.safe()&&s.access.authorize?candidates&b.available(b.ctx)&3u:0u;
        },[](void *x,const void *owner,const Route& r,const Layout& l,uint64_t *a,unsigned *hz){
            auto b=ref(x).memory.resources();
            return b.claim(b.ctx,owner,r,l,a,hz);
        },[](void *x,unsigned slot,bool dev){
            auto b=ref(x).memory.resources();
            return b.syncSlot(b.ctx,slot,dev);
        },[](void *x,bool safe){
            auto b=ref(x).memory.resources();
            return b.release(b.ctx,safe);
        }};
}
bool Pipeline::readyToPublish()const{
    return !trialMask&&access.authorize&&access.tested&&!(access.tested&~3u)&&io.rail&&
       io.read&&io.write&&io.delay&&chip.safe()&&chip.inspect()==Stage::Ok;
}
bool Pipeline::publish(LiuqinCamera& service){
    if(!readyToPublish())return false;
    return service.publish({&capture,&isp,this,
        [](void *x,task_t t){
            auto &s=ref(x);
            return t&&s.access.authorize(s.access.context,t);
        },[](void *x,const void *client,uint64_t gen){
            return ref(x).memory.borrow(client,gen);
        },[](void *x,uint64_t gen,LQLease& l,uint32_t& y,uint32_t& uv){
            PlaneDone f{};
            auto result=ref(x).csi.poll(gen,f);
            l=f.lease;y=f.y;uv=f.uv;
            return result;
        }});
}
bool CameraProvider::attach(IOService *parent){
    if(started||!parent||parent->isInactive())return false;
    started=true;
    if(!path.readyToPublish()||!prepareCameraClasses()||parent->isInactive())return false;
    auto *device=new LiuqinCamera;
    if(!device)return false;
    const bool attached=device->init()&&device->attach(parent);
    const bool ready=attached&&device->start(parent);
    if(ready&&!parent->isInactive()&&path.publish(*device)){
        node=device;
        return true;
    }
    if(ready)device->stop(parent);
    if(attached)device->detach(parent);
    device->release();
    return false;
}
bool CameraProvider::withdraw(){
    if(!node)return clean&&path.safe();
    auto *device=node;
    node=nullptr;
    clean=device->withdraw()&&path.safe();
    device->release();
    return clean;
}
} // namespace liuqin_camera
