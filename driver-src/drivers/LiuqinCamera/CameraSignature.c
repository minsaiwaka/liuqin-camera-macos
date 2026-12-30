// SPDX-License-Identifier: BSD-2-Clause-Patent
// XNU-internal C interface, built with the BSD kernel flags.
#include <sys/param.h>
#include <sys/proc_internal.h>
#include <sys/vm.h>
#include <sys/codesign.h>
#include <kern/cs_blobs.h>
#include <libkern/libkern.h>

int liuqin_camera_signed_extension(const char *team);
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
