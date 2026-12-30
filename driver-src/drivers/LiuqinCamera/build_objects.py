# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a separate camera archive with the board's native XNU recipes."""
import os
import re
from pathlib import Path
import subprocess
import tempfile


def build_camera_archive(cam, kits, smmu, out, llvm, compile_cpp, compile_c, *, linked=None):
    names = ('Board', 'Sensor', 'Sm8475', 'Capture', 'Ife680', 'Csi680',
             'CameraBuffers', 'CameraIommu', 'ReceiverClocks', 'Pipeline', 'FrameTrial',
             'CameraIdentity', 'Native', 'CameraRegistry', 'CameraBoard', 'CameraReservation', 'CameraUnit')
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
        ctor = '__GLOBAL__sub_I_Native.cpp'
        for name in names:
            obj = folder / (name + '.o')
            compile_cpp(cam / (name + '.cpp'), obj, flags)
            if name == 'Native':
                late = folder / 'Native.late.o'
                tool('objcopy', '--remove-section=__DATA,__mod_init_func',
                     '--globalize-symbol=' + ctor, obj, late)
                if ctor not in symbols(late, '--defined-only'):
                    raise ValueError('Missing Native.cpp deferred constructor')
                obj = late
            sections = tool('objdump', '-h', obj)
            if '__mod_init_func' in sections or '__init_offsets' in sections:
                raise ValueError('Unexpected startup constructor in ' + name)
            objects.append(obj)
        sig = folder / 'CameraSignature.o'
        sig_flags = flags
        pin = os.environ.get('LIUQIN_CAMERA_SERVICE_CDHASH')
        if pin is not None:
            if not re.fullmatch(r'[0-9a-f]{40}', pin) or not int(pin, 16):
                raise ValueError("Invalid OS camera component CDHash")
            sig_flags += ('-DLIUQIN_CAMERA_SERVICE_PIN=' + ','.join(map(str, bytes.fromhex(pin))),)
        compile_c(cam / 'CameraSignature.c', sig, 'bsd/DEVELOPMENT/kern_exec.o.json', sig_flags)
        objects.append(sig)
        for name in ('ArmSmmu4K', 'ArmSmmu4KContext', 'ArmSmmu4KProgram', 'ArmSmmu4KStreams'):
            obj = folder / (name + '.o')
            compile_c(smmu / (name + '.c'), obj, extra=flags)
            objects.append(obj)
        defined, needed = set(), set()
        for obj in objects:
            defined.update(symbols(obj, '--defined-only'))
            needed.update(symbols(obj, '--undefined-only'))
        if ctor not in needed or '_liuqin_camera_signed_extension' not in defined & needed:
            raise ValueError('Camera class or signature binding missing')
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
