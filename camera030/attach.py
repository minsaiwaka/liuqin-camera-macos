# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Integrate the two liuqin sensors before creating the variant and XNU tree."""
import hashlib, json, runpy, shutil, subprocess, sys, tempfile
from pathlib import Path

HERE=Path(__file__).resolve().parent
FIXTURE='scripts/usb-uvc-26C5035r.json'
EXPECTED='731da1fd563191568033d5540f77043d832e46ec721580d133163db0a70c83a5'

def digest(p):
    with p.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()

def prepare(device, fixture):
    if digest(fixture)!=EXPECTED:
        raise ValueError('Unexpected UVC ABI definition')
    targets=('drivers/LiuqinCamera','scripts/build-sheng-uvc.py',FIXTURE,
             'package/LiuqinCamera.h','package/LiuqinCameraStream.h')
    with tempfile.TemporaryDirectory(dir=device.parent) as tmp:
        base=Path(tmp)
        src=base/'source'
        shutil.copytree(HERE,src,ignore=shutil.ignore_patterns('__pycache__'))
        shutil.copyfile(fixture,src/FIXTURE)
        patch=runpy.run_path(str(src/'integrate.py'))
        out=patch['make'](device,base/'board')
        for name in (*targets,*patch['BASE'],'porting.toml'):
            dest=device/name
            if not dest.resolve().is_relative_to(device) or dest.is_symlink():
                raise ValueError(name)
            if (out/name).is_dir():
                shutil.copytree(out/name,dest)
            else:
                shutil.copyfile(out/name,dest)
    print('Installed liuqin UVC source for IMX596 and S5KJN1')

def linked(tree, payload):
    out=tree/'build/native-legacy-display'
    report=json.loads((out/'build-report.json').read_text())
    objects=report['camera_objects']
    if (len(objects)!=19 or digest(out/'libNativeLegacyDisplay.late.a')!=report['archive_sha256']
        or digest(out/'board/camera/libLiuqinCamera.a')!=report['camera_sha256']):
        raise ValueError('Camera archive mismatch')
    for name,sha in objects.items():
        if not name.startswith('LQCamera_') or digest(out/'board/camera'/name)!=sha:
            raise ValueError('Invalid camera object '+name)
    raw=payload.read_bytes()
    for marker in (b'liuqin UVC: identified mask=',b'liuqin-virtual-uvc',
                   b'LIUQIN-S5KJN1-REAR', b'LIUQIN-IMX596-FRONT'):
        if marker not in raw:
            raise ValueError('Missing camera path in prelinked kernel: '+marker.decode())
    return dict(objects=objects, archive=report['camera_sha256'],board=report['archive_sha256'],
                fixture=EXPECTED)

if __name__=='__main__':
    prepare(Path(sys.argv[1]).resolve(),Path(sys.argv[2]))
