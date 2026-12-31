# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a separate camera archive with the board's native XNU recipes."""
import os
import re, runpy
from pathlib import Path
import subprocess
import tempfile


def build_camera_archive(cam, kits, smmu, out, llvm, compile_cpp, compile_c, *, linked, abi_env):
    names = ('Board', 'Sensor', 'Sm8475', 'Capture', 'Ife680', 'Csi680',
             'CameraBuffers', 'CameraIommu', 'ReceiverClocks', 'CameraReservation', 'CameraPlatform', 'UvcSource')
    flags = ('-I', str(cam), '-I', str(kits), '-I', str(smmu))
    # Wi-Fi and GPU already use ArmSmmu4K. Never force-load duplicate
    # public symbols or interpose a different implementation on those users.
    if linked is not None:
        api = set()
        for suffix in ('', 'Context', 'Program', 'Streams'):
            h = (smmu / ('ArmSmmu4K' + suffix + '.h')).read_text()
            api.update(re.findall(r'\bArmSmmu4KStatus\s+(ArmSmmu4K\w+)\s*\(', h))
        if not {'ArmSmmu4KCheckFaultedStreams','ArmSmmu4KBuild','ArmSmmu4KProgramDisabledContext'} <= api:
            raise ValueError('Unexpected SMMU headers')
        flags += tuple('-D'+n+'=LQCam'+n for n in sorted(api))
    archive = out / 'libLiuqinCamera.a'
    out.mkdir(exist_ok=True, parents=True)

    def tool(name, *args):
        return subprocess.check_output([str(llvm / ('llvm-' + name)), *map(str, args)],
                                       timeout=120, text=True)

    def symbols(obj, mode):
        return set(tool('nm', '-j', '--extern-only', mode, obj).splitlines())

    with tempfile.TemporaryDirectory(dir=out, prefix='liuqin-camera-') as tmp:
        folder = Path(tmp)
        objects = []
        ctor = '__GLOBAL__sub_I_ShengVirtualUvc.cpp'
        for name in names:
            obj = folder / (name + '.o')
            compile_cpp(cam / (name + '.cpp'), obj, flags)
            sections = tool('objdump', '-h', obj)
            if '__mod_init_func' in sections or '__init_offsets' in sections:
                raise ValueError('Unexpected startup constructor in ' + name)
            objects.append(obj)
        device,root,sha,triple,sdk,slide,syms,vtable,disc,require=abi_env
        uvc=runpy.run_path(str(device/'scripts/build-sheng-uvc.py'))
        transport=uvc['build_virtual_uvc'](device,root,cam,sha,compile_cpp,triple,sdk,llvm,slide,syms,vtable,disc,require)
        objects.extend(transport)
        for name in ('ArmSmmu4K', 'ArmSmmu4KContext', 'ArmSmmu4KProgram', 'ArmSmmu4KStreams'):
            obj = folder / (name + '.o')
            compile_c(smmu / (name + '.c'), obj, extra=flags)
            objects.append(obj)
        defined, needed = set(), set()
        for obj in objects:
            defined.update(symbols(obj, '--defined-only'))
            needed.update(symbols(obj, '--undefined-only'))
        required={'_liuqin_uvc_frame','_liuqin_uvc_probed','_liuqin_uvc_start','_liuqin_uvc_stop','_sheng_uvc_start'}
        if ctor not in defined or not required <= (needed & defined) or '__mod_init_func' in tool('objdump','-h',transport[0]):
            raise ValueError('Missing UVC link or constructor not deferred')
        missing = [s for s in needed - defined if any(k in s for k in
                   ('liuqin_camera', 'LiuqinCamera', 'liuqinCamera', 'ArmSmmu4K'))]
        if missing:
            raise ValueError('Undefined camera symbols: ' + ', '.join(sorted(missing)))
        if linked is not None and any(s.startswith('_ArmSmmu4K') for s in defined | needed):
            raise ValueError('Camera refers to a non-private SMMU symbol')
        target = folder / archive.name
        tool('ar', 'rcs', target, *objects)
        if tool('ar', 't', target).splitlines() != [o.name for o in objects]:
            raise ValueError('Wrong camera archive membership')
        os.replace(target, archive)
        if linked is not None:
            # The display archive is force-loaded. Add its members individually
            # instead of nesting a static library or registering constructors.
            for obj in objects:
                member = out / ('LQCamera_' + obj.name)
                os.replace(obj, member)
                linked.append(member)
    return archive


def check_board_link(llvm, probe, members):
    """Reject an unreferenced, stale, non-arm64e or mixed driver before archiving."""
    import struct
    def nm(path, mode):
        return set(subprocess.check_output([str(llvm/'llvm-nm'),'-j','--extern-only',mode,str(path)],
                                           text=True,timeout=60).splitlines())
    if len(members)!=19 or len(set(p.name for p in members))!=19:
        raise ValueError('Expected 19 distinct camera objects')
    for obj in [probe,*members]:
        with obj.open('rb') as data:
            magic, cpu, subtype, kind = struct.unpack('<4I',data.read(16))
        if (magic,cpu,subtype&0xFFFFFF,kind)!=(0xfeedfacf,0x0100000c,2,1):
            raise ValueError('Bad camera ABI: '+obj.name)
    entry = '_liuqin_camera_board_start'
    if entry not in nm(probe,'--undefined-only'):
        raise ValueError('Missing board entry reference')
    platform = next(p for p in members if p.name=='LQCamera_CameraPlatform.o')
    required = {entry, '_liuqin_uvc_probed','_liuqin_camera_usb_rails','_liuqin_camera_bank_reserved'}
    if not required.issubset(nm(platform,'--defined-only')):
        raise ValueError('Incomplete camera board entry')

def check_members(llvm, archive, members):
    contents = subprocess.check_output([str(llvm/'llvm-ar'),'t',str(archive)], text=True, timeout=60).splitlines()
    names = {o.name for o in members}
    if len(names)!=19 or any(contents.count(o)!=1 for o in names | {'LegacyDisplayProbe.o'}):
        raise ValueError('Camera board linkage incomplete')
    if [x for x in contents if x.startswith('LQCamera_') and x not in names] or 'libLiuqinCamera.a' in contents:
        raise ValueError('Unexpected camera input')
    # Check the archived bytes, not just filenames or timestamps.
    for m in members:
        if subprocess.check_output([str(llvm/'llvm-ar'),'p',str(archive),m.name],timeout=60)!=m.read_bytes():
            raise ValueError('Wrong archive member '+m.name)
