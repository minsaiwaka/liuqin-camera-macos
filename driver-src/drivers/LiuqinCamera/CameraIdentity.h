// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Pipeline.h"
namespace liuqin_camera {
// Board-owned immutable identity from the production signing configuration.
// No defaults, boot arguments or identity supplied by the opening client.
struct CameraIdentity {
    const char *team;
    const char *group;
    bool systemService=false;
    static CameraIdentity platform(){return {nullptr,nullptr,true};}
    bool configured()const;
    bool accepts(task_t)const;
    CameraAccess access(unsigned verifiedRoutes) &;
};
}
