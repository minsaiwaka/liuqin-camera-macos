# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Liuqin 0.3.0 board sources, isolated from the user's working checkout."""
from pathlib import Path
import hashlib, shutil, json, os
HERE = Path(__file__).resolve().parent
PROBE = 'package/LegacyDisplayProbe.cpp'
GOP = 'scripts/build-liuqin-gop-display-27.py'
USB = 'drivers/QcomDwc3/QcomDwc3.cpp'
BASE = {USB:'90055101b569713ce19d933c486d1d95f6216ac31182ca1a38eefe51610ecbfd',PROBE:'10c9e641fd65574a44e196b6830905d3e0ba0afb942d662bb41220c0dabfcacb',
        GOP:'d4263d2361e404f1aef3e539901083a0d2e632164053065a8af122fab797d4aa'}
def digest(data):
    return hashlib.sha256(data).hexdigest()
def change(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError('0.3.0 源码不匹配  '+old[:58])
    return src.replace(old,new)
BOOT = '''extern "C" void liuqin_camera_board_start(void);
'''
LINK = '''
# Liuqin Camera. The board archive is force-loaded. Append the objects
# individually, keeping the APPS SMMU entry points private to the camera.
import runpy
_camera = DEVICE / 'drivers/LiuqinCamera'
_smmu = ROOT / 'kits/ArmSmmu4K'
_cbuild = runpy.run_path(str(_camera/'build_objects.py'))
_cobjs = []
_clib = _cbuild['build_camera_archive'](_camera,KITS,_smmu,board_dir/'camera',llvm,
                                         compile_cpp,compile_c,linked=_cobjs,
                                         abi_env=(DEVICE,ROOT,abi['kernelcache_sha256'],TRIPLE,sdk,slide,
                                                  object_symbols,object_vtable,discriminator,require))
_cbuild['check_board_link'](llvm,OUT/'LegacyDisplayProbe.o',_cobjs)
input_objects.extend(_cobjs)
_csources = [p for p in sorted(_camera.iterdir()) if p.suffix in ('.cpp','.c','.h','.inc','.py')]
_csources += [DEVICE/'scripts'/s for s in ('build-sheng-uvc.py','usb-uvc-26C5035r.json')]
_csources += [_smmu/('ArmSmmu4K'+s+e) for s in ('','Context','Program','Streams') for e in ('.h','.c')]
_csources += [KITS/s for s in ('LiuqinCamera.h','LiuqinCameraStream.h','QcomRpmh.h','AppsSmmuLock.h')]
'''
def make(src, dst):
    if dst.exists() or dst.is_symlink() or dst.resolve().is_relative_to(src.resolve()):
        raise ValueError('需要独立的新输出目录')
    originals = {}
    for name, expected in BASE.items():
        path = src/name
        b = path.read_bytes().replace(b'\r\n', b'\n')
        if path.is_symlink() or digest(b) != expected:
            raise RuntimeError('原文件有其他改动，保留原工程  '+name)
        originals[name] = b.decode()
    board = change(originals[PROBE], 'extern "C" kmod_info_t g_kernel_kmod_info;', BOOT+'extern "C" kmod_info_t g_kernel_kmod_info;')
    board = change(board,'    sheng_board_clock_probe();','''    sheng_board_clock_probe();
    // Start the handoff independently of USB. Nothing captures on boot.
    (void)liuqin_camera_board_start();''')
    builder = change(originals[GOP], "archive = OUT / 'libNativeLegacyDisplay.late.a'", LINK+"\narchive = OUT / 'libNativeLegacyDisplay.late.a'")
    builder = change(builder,'    *wifi_sources,','    *wifi_sources,\n    *_csources,')
    builder = change(builder,'    archive_sha256=sha(archive),',"""    archive_sha256=sha(archive),
    camera_sha256=sha(_clib),
    camera_objects={o.name: sha(o) for o in _cobjs},""")
    builder = change(builder,'sources = [\n    ROOT / \'drivers/GopFramebuffer/NativeLegacyDisplay.cpp\',',
        """_cbuild['check_members'](llvm,archive,_cobjs)
sources = [
    ROOT / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp',""")
    compile(builder,GOP,'exec')
    # Observe the successful USB requests before they are cleared. No new
    # USB requests, altered voltages, interrupt enables or sleep delays.
    usb = change(originals[USB], '#include "AppsSmmuLock.h"', """#include "AppsSmmuLock.h"
#include "../LiuqinCamera/Sm8475VoteIo.h"
extern "C" void liuqin_camera_usb_rails(const liuqin_camera::UsbProof *);
extern "C" bool liuqin_camera_bank_reserved(unsigned);""")
    usb = change(usb,'        auto send = [&](uint32_t address, uint32_t value) {',"""        liuqin_camera::UsbProof proof{};
        unsigned transaction=0;
        auto send = [&](uint32_t address, uint32_t value) {
            using Ack=liuqin_camera::RscAck;
            const auto read=[&](unsigned off){return rsc.va[off/4];};
            const bool clear=!(read(Ack::base+layout.irq_status)&Ack::bit);""")
    usb = change(usb,'            const unsigned m = qcom_rpmh_finish',"""            if (transaction<6 || transaction==12)
                proof.record(address,value,clear&&guard.ready()&&n&&
                    Ack::received(layout,read,address,value));
            ++transaction;
            const unsigned m = qcom_rpmh_finish""")
    usb = change(usb,'        // SN2 carries',"""        if (guard.ready())liuqin_camera_usb_rails(ok&&proof.valid()?&proof:nullptr);
        // SN2 carries""")
    usb = change(usb,'        if ((used[b / 64] >> (b % 64)) & 1) continue;',
        '        if (((used[b / 64] >> (b % 64)) & 1) || liuqin_camera_bank_reserved(b)) continue;')
    def skip(folder, files):
        return {s for s in files if s in ('.git','__pycache__','.DS_Store') or
                (Path(folder)==src and s in ('build','out','.cache'))}
    shutil.copytree(src,dst,ignore=skip,symlinks=True)
    for name, src_text in ((PROBE,board),(GOP,builder),(USB,usb)):
        target = dst/name
        if not target.resolve().is_relative_to(dst.resolve()): raise ValueError(name)
        target.write_bytes(src_text.encode())
    for sub in ('drivers/LiuqinCamera','scripts/build-sheng-uvc.py','scripts/usb-uvc-26C5035r.json','package/LiuqinCamera.h','package/LiuqinCameraStream.h'):
        target = dst/sub
        if not target.resolve().is_relative_to(dst.resolve()) or target.exists() or target.is_symlink():
            raise ValueError('有同名摄像头文件  '+sub)
        if (HERE/sub).is_dir():
            shutil.copytree(HERE/sub,target,ignore=shutil.ignore_patterns('__pycache__','.DS_Store'))
        else:
            shutil.copyfile(HERE/sub,target)
    for req in ('package/QcomRpmh.h','package/AppsSmmuLock.h','board.toml','unixnu.lock'):
        if not (dst/req).is_file():raise ValueError('缺少 '+req)
    record=dst/'porting.toml'
    require_path=record.resolve().is_relative_to(dst.resolve()) and not record.is_symlink()
    if not require_path:raise ValueError(record)
    before,part=record.read_text().split('id = "packaging"',1)
    for k,v in (
        ('paths',[USB,'drivers/LiuqinCamera/**','scripts/build-sheng-uvc.py','scripts/usb-uvc-26C5035r.json','package/LegacyDisplayProbe.cpp']),
        ('findings',['CCI reads each sensor ID on TCXO and Titan before any streaming lease. The selected UVC port acquires IFE, clock and DMA resources when opened.','Local 8 GB Tianma camera build adds the 19 arm64e camera objects, the standard UVC transport and the SM8475 USB supply acknowledgements, camera votes and DMA allocator to the force-loaded board archive.']),
        ('limits',['Board power and IOMMU reservations, physical frames, sleep and application access need hardware verification.'])):
        part=part.replace(k+' = [',k+' = ['+', '.join(json.dumps(i) for i in v)+', ',1)
    record.write_text(before+'id = "packaging"'+part)
    return dst
