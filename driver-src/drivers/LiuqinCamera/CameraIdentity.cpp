// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CameraIdentity.h"
#include <IOKit/IOUserClient.h>
#include <kern/thread.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>

extern "C" int liuqin_camera_signed_extension(const char *);
namespace liuqin_camera {
bool CameraIdentity::configured()const{
    if(!team||!group)return false;
    for(unsigned i=0;i<10;i++){
        const char c=team[i];
        if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9'))||group[i]!=c)return false;
    }
    if(team[10]||group[10]!='.')return false;
    bool first=true;
    for(unsigned i=11;i<256;i++){
        const char c=group[i];
        if(!c)return !first;
        if(c=='.'){if(first)return false;first=true;continue;}
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'))return false;
        first=false;
    }
    return false;
}
bool CameraIdentity::accepts(task_t t)const{
    if(!t||t!=current_task()||!configured()||!liuqin_camera_signed_extension(team))return false;
    auto ent=IOUserClient::copyClientEntitlements(t);
    if(!ent)return false;
    auto *groups=OSDynamicCast(OSArray,ent->getObject("com.apple.security.application-groups"));
    auto *id=groups&&groups->getCount()==1?OSDynamicCast(OSString,groups->getObject(0)):nullptr;
    const bool ok=id&&id->isEqualTo(group)&&ent->getObject("com.apple.security.app-sandbox")==kOSBooleanTrue&&
        !ent->getObject("com.apple.security.cs.disable-library-validation")&&
        !ent->getObject("com.apple.security.cs.allow-unsigned-executable-memory")&&
        !ent->getObject("com.apple.security.cs.allow-dyld-environment-variables");
#if !defined(IOKIT_ENABLE_SHARED_PTR)
    ent->release();
#endif
    return ok;
}
CameraAccess CameraIdentity::access(unsigned verifiedRoutes) &{
    if(!configured()||(verifiedRoutes&~3u))return {};
    return {this,[](void *x,task_t t){return static_cast<const CameraIdentity*>(x)->accepts(t);},verifiedRoutes};
}
}
