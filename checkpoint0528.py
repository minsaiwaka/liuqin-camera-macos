"""Build a compact, kernel checkpoint for local recovery. No Apple disk images or device identifiers."""
import os, hashlib, json, subprocess, sys
from pathlib import Path
from inputs0528 import replace

def sha(p):
    with p.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()

def configure():
    cli=Path('UniXNU/scripts/unixnu/cli.py')
    mac=Path('device/scripts/build-mac.sh')
    pre=Path('device/scripts/prepare-macos-install.py')
    replace(pre,'        finally:\n            raw.unlink', '''            sys.path.insert(0,str(ROOT.parent/'overlay'))
            from volume_resume import revalidate
            revalidate(ctx.tree,ROOT,policies,name,raw,volume)
        finally:
            raw.unlink''')
    # Use UniXNU's file reader without attaching a virtual disk on the runner.
    # Native compression comes from the selected macOS SDK. Keep every hash,
    # signature and block comparison, independent of the input reader.
    udif=cli.with_name('udif.py')
    replace(udif,'''                        decoder = decoder or lzfse()
                        data = subprocess.run([decoder, '-decode'], input=data, capture_output=True, check=True).stdout''','''                        if decoder is None:
                            import ctypes, os
                            decoder = ctypes.CDLL(os.environ['LIUQIN_DECODER']).decode_lzfse
                            decoder.argtypes = (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t)
                            decoder.restype = ctypes.c_size_t
                        target = ctypes.create_string_buffer(length + 1)
                        if decoder(target, length + 1, data, len(data)) != length:
                            raise Error('unexpected LZFSE output length')
                        data = target.raw[:length]''')
    compile(udif.read_text(),str(udif),'exec')
    replace(pre,'        size = image_size(image)', '''        from unixnu import udif
        try:
            reader = udif.Image(image)
        except udif.Error:
            reader = None
        size = reader.size if reader is not None else image_size(image)
        print(name, size, 'UDIF' if reader is not None else 'disk', flush=True)''')
    replace(pre,'for block in disk_blocks(image, size):', 'for block in (reader.blocks() if reader is not None else disk_blocks(image, size)):')
    replace(pre,'    cmd_defconfig(Context(config_args))', '''    stage = os.environ.get('LIUQIN_STAGE', 'pack' if os.environ.get('LIUQIN_PHASE') == 'kernel' else '')
    assert stage in ('deps','OS','SystemOS','App','pack')
    if stage == 'deps':
        cmd_defconfig(Context(config_args))''')
    replace(pre,"    prepare(ctx, ['kernel'])", '''    if stage == 'deps':
        prepare(ctx, ['kernel'])
    else:
        assert ctx.tree.is_dir() and ctx.config_path.is_file()''')
    replace(pre,"    policies = ctx.work / 'policies'", '''    if stage == 'deps':
        return
    policies = ctx.work / 'policies' '''.rstrip())
    replace(pre,'    if complete:', """    if stage == 'pack' and not complete:
        raise SystemExit('Incomplete root policy set at kernel handoff')
    if complete:""")
    replace(pre,"        image = source.disk_image(window['component'])", '''        if name != stage:
            continue
        print('Expanding', name, flush=True)
        image = source.disk_image(window['component'])''')
    replace(mac,'  python3 "$PROJ/overlay/inputs0528.py" metadata', '''  if [ "$LIUQIN_STAGE" != App ]; then return 0; fi
  python3 "$PROJ/overlay/inputs0528.py" metadata''')
    compile(pre.read_text(),str(pre),'exec')
    replace(cli,'    if builds_kernel:\n        with toolchain.environment(ctx):',"""    phase = __import__('os').environ.get('LIUQIN_PHASE')
    if builds_kernel and phase == 'finish':
        kernel.require_adreno_abi(ctx.work / 'kernel/kernel.macho', kernel.adreno_abi_sha256(ctx))
        log('checkpoint: validated kernel hash and device ABI')
    elif builds_kernel:
        with toolchain.environment(ctx):""")
    replace(cli, '        kernel.prelink(ctx, adreno_abi)',"""        kernel.prelink(ctx, adreno_abi)
        if phase == 'kernel':
            kernel.require_adreno_abi(ctx.work / 'kernel/kernel.macho', kernel.adreno_abi_sha256(ctx))
            log('checkpoint: kernel and prelink complete')
            raise SystemExit(0)""")
    replace(mac,'  after=$(shasum','  if [ "${LIUQIN_PHASE:-}" = kernel ]; then return 0; fi\n  after=$(shasum')
    replace(mac,'  python3 "$PROJ/overlay/inputs0528.py" check','  if [ "${LIUQIN_PHASE:-}" = kernel ]; then return 0; fi\n  python3 "$PROJ/overlay/inputs0528.py" check')
    compile(cli.read_text(),str(cli),'exec')

def checkpoint(action,w,out,base):
    assert __debug__
    assert sha(base)=='d1003b5143ffd88439b4d45b6017f587171cfe6855660bed05370a2ea5db9fe9'
    out.mkdir(exist_ok=True)
    files=[Path('overlay/liuqin-0528.patch'),Path('device/build/liuqin-device-8gb/board.toml'),w/'.config',w/'userdata/userdata-manifest.bin',
           w/'tree/drivers/Adreno740/NativeAdrenoABI.h']
    for window in ('OS','SystemOS','App'):
        files.extend(w/'tree/build'/('verified-root-'+window)/name for name in ('trusted-key.bin','hashes.bin'))
    inputs={str(f.relative_to(w)) if f.is_relative_to(w) else f.name:sha(f) for f in files}
    inputs['bulk_patch']=sha(Path('overlay/liuqin-root-system-bulk.patch'))
    inputs['volume_patch']=sha(Path('UniXNU/profiles/os/macos-27.3-26C5035r/patches/xnu-12377/macos-owner-volume-group.patch'))
    assert inputs['volume_patch']=='8e0cbeb1a9d993c7a0f57964fb81d3bb1efc15d78476197b02b747c1515fdc31'
    k=w/'kernel/kernel.macho'
    rec=k.with_suffix('.json')
    pol=w/'tree/build/sheng-source-storage/root-policies.bin'
    delta=out/'kernel.delta.zst'
    root=out/'root-policies.bin'
    meta=out/'checkpoint.json'
    if action=='save':
        r=json.loads(rec.read_text())
        assert r['candidate_sha256']==sha(k) and r['adreno_abi_sha256']==sha(files[4])
        pinned=json.loads((Path(__file__).parent/'system-verification.json').read_text())
        assert pol.read_bytes()==bytes.fromhex(pinned['policies'])
        assert k.read_bytes().count(bytes.fromhex(pinned['public']))==1
        candidate=k.read_bytes()
        for required in (b'Xiaomi Pad 6 Pro Front Camera',b'Xiaomi Pad 6 Pro Rear Camera',
                         b'LIUQIN-IMX596-FRONT',b'LIUQIN-S5KJN1-REAR',b'liuqin_pen',
                         b'liuqin pen: wake scan command not acknowledged'):
            assert required in candidate,required
        del candidate
        inputs['bulk_patch']=sha(Path('overlay/liuqin-root-system-bulk.patch'))
        root.write_bytes(pol.read_bytes())
        subprocess.run(['zstd','-q','-6','-T2','--long=30',f'--patch-from={base}',k,'-o',delta],check=True)
        m=dict(inputs=inputs,record={a:r[a] for a in ('candidate_sha256','adreno_abi_sha256')},delta=sha(delta),policies=sha(root))
        meta.write_text(json.dumps(m,sort_keys=True))
    m=json.loads(meta.read_text())
    assert m['inputs']==inputs and sha(root)==m['policies'] and sha(delta)==m['delta']
    assert m['record']['adreno_abi_sha256']==sha(files[4])
    k.parent.mkdir(exist_ok=True)
    tmp=k.with_suffix('.recovered')
    subprocess.run(['zstd','-q','-d','--long=30',f'--patch-from={base}',delta,'-o',tmp],check=True)
    assert sha(tmp)==m['record']['candidate_sha256']
    if action=='load' and not k.exists():
        pol.parent.mkdir(parents=True,exist_ok=True)
        pol.write_bytes(root.read_bytes())
        tmp.replace(k)
        rec.write_text(json.dumps(m['record']))
    else:
        tmp.unlink()
    assert sha(k)==m['record']['candidate_sha256'] and sha(pol)==m['policies']
    print('Verified checkpoint',sha(meta),flush=True)

if __name__=='__main__':
    if sys.argv[1]=='configure':
        configure()
    elif sys.argv[1] in ('save','load'):
        checkpoint(sys.argv[1],Path(os.environ['PAD_WORK']),Path('checkpoint'),Path(os.environ['RUNNER_TEMP'])/'kernel')
    else:
        raise SystemExit('unknown action')
