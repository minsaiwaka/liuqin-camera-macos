// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CameraDomain.h"
#include "Sm8475.h"
#include "ArmSmmu4KStreams.h"
namespace liuqin_camera {
// qcom,sm8475-camss on liuqin specifies two SID groups with mask 0x60.
constexpr uint16_t cameraSid(unsigned i){
    return uint16_t((i<4?0x800:0xc00)|((i&3)<<5));
}
// Supplied by a board allocator with a verified lease. Slots are indexed
// by SID (0x800,820,840,860,c00,c20,c40,c60), never discovered by writing.
// The shared apps SMMU is not owned by the camera. No global reset or
// changes to fault policy, interrupt routing, or other clients are allowed.
struct CameraLease {
    ArmSmmu4KIo io;
    unsigned bank,asid;
    unsigned slots[8];
    bool handlers; // both global and context fault reporting installed
    bool coherent;
    ReceiverGrant grant;
};
struct CameraAllocator {
    void *context;
    unsigned (*available)(void *);
    // Covers clocks/interconnect, power, physical ownership and ASID.
    // Failed takes unwind all votes. The same lease lasts through drop.
    bool (*take)(void *,const Route&,CameraLease&,unsigned *timerHz);
    // All outstanding writes drained before table changes. Masters stay
    // quiescent until both streams and the bank have been verified.
    bool (*idle)(void *);
    // Serialize with every mutator of this SMMU; check lease on entry.
    bool (*lock)(void *,const CameraLease&);
    void (*unlock)(void *);
    // Clean the exact range for the walker; barrier even on coherent boards.
    bool (*clean)(void *,const uint64_t *,size_t);
    // safe=false quarantines the lease for the rest of this boot.
    bool (*drop)(void *,bool safe);
};
class CameraIommu final {
    CameraAllocator hw;
    Sm8475 clocks;
    CameraLease lease={};
    ArmSmmu4KStream streams[8]={};
    ArmSmmu4KStreamState routes={};
    ArmSmmu4KContextConfig context={};
    bool owned=false,active=false,broken=false;
    static CameraIommu& self(void *x){return *static_cast<CameraIommu*>(x);}
    unsigned available()const;
    bool acquire(const Route&,unsigned *);
    bool check()const;
    bool attach(const ArmSmmu4KConfig&,const ArmSmmu4KResult&,const uint64_t *);
    bool detach();
    bool drop(bool);
public:
    CameraIommu(CameraAllocator a,Registers io):hw(a),clocks(io){}
    CameraIommu(const CameraIommu&)=delete;
    CameraIommu& operator=(const CameraIommu&)=delete;
    CameraDomain domain();
    bool quarantined()const{return broken;}
};
} // namespace liuqin_camera
