// SPDX-License-Identifier: BSD-2-Clause-Patent
// XNU-internal C interface, built with the BSD kernel flags.
#include <sys/param.h>
#include <sys/proc_internal.h>
#include <sys/vm.h>
#include <sys/codesign.h>
#include <kern/cs_blobs.h>
#include <libkern/libkern.h>

int liuqin_camera_signed_extension(const char *team);
int liuqin_camera_platform_configured(void);
int liuqin_camera_platform_service(void);

// The system image builder may pin exactly one CoreMediaIO provider.
// Being locally signed, being root, or residing in a privileged path does
// not confer platform status. XNU must independently validate the process.
int liuqin_camera_platform_configured(void){
#ifdef LIUQIN_CAMERA_SERVICE_PIN
    return 1;
#else
    return 0;
#endif
}
int liuqin_camera_platform_service(void){
#ifdef LIUQIN_CAMERA_SERVICE_PIN
    static const uint8_t expected[]={LIUQIN_CAMERA_SERVICE_PIN};
    _Static_assert(sizeof(expected)==CS_CDHASH_LEN,"camera service pin size");
    proc_t p=current_proc();
    if(!p||!cs_valid(p)||!csproc_get_platform_binary(p))return 0;
    const uint64_t flags=proc_getcsflags(p);
    const uint64_t need=CS_VALID|CS_SIGNED|CS_RUNTIME|CS_ENTITLEMENTS_VALIDATED|CS_PLATFORM_BINARY;
    const uint64_t deny=CS_DEBUGGED|CS_INVALID_ALLOWED|CS_GET_TASK_ALLOW|CS_KILLED|CS_PLATFORM_PATH;
    if((flags&need)!=need||(flags&deny))return 0;
    const char *ident=csproc_get_identity(p);
    const uint8_t *digest=cs_get_cdhash(p);
    return ident&&digest&&strcmp(ident,"org.liuqin.camera.extension")==0&&
           memcmp(expected,digest,sizeof(expected))==0;
#else
    return 0;
#endif
}

int liuqin_camera_signed_extension(const char *team){
    proc_t proc=current_proc();
    if(!proc||!team||!cs_valid(proc))return 0;
    const uint64_t flags=proc_getcsflags(proc);
    const uint64_t need=CS_VALID|CS_SIGNED|CS_RUNTIME|CS_ENTITLEMENTS_VALIDATED;
    const uint64_t deny=CS_ADHOC|CS_DEBUGGED|CS_INVALID_ALLOWED|CS_GET_TASK_ALLOW|CS_KILLED;
    if((flags&need)!=need||(flags&deny))return 0;
    const char *issuer=csproc_get_teamid(proc);
    const char *identity=csproc_get_identity(proc);
    return issuer&&identity&&strcmp(issuer,team)==0&&
           strcmp(identity,"org.liuqin.camera.extension")==0;
}
