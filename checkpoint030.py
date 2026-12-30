"""Build a compact, kernel checkpoint for local recovery. No Apple disk images or device identifiers."""
import os, hashlib, json, subprocess, sys
from pathlib import Path
from inputs030 import replace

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
    replace(mac,'  python3 "$PROJ/overlay/inputs030.py" check','  if [ "${LIUQIN_PHASE:-}" = kernel ]; then return 0; fi\n  python3 "$PROJ/overlay/inputs030.py" check')
    compile(cli.read_text(),str(cli),'exec')

def checkpoint(action,w,out,base):
    assert __debug__
    assert sha(base)=='d1003b5143ffd88439b4d45b6017f587171cfe6855660bed05370a2ea5db9fe9'
    out.mkdir(exist_ok=True)
    files=[Path('overlay/tianma-030.patch'),Path('device/build/liuqin-device-8gb/board.toml'),w/'.config',w/'userdata/userdata-manifest.bin',
           w/'tree/drivers/Adreno740/NativeAdrenoABI.h']
    for window in ('OS','SystemOS','App'):
        files.extend(w/'tree/build'/('verified-root-'+window)/name for name in ('trusted-key.bin','hashes.bin'))
    inputs={str(f.relative_to(w)) if f.is_relative_to(w) else f.name:sha(f) for f in files}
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
        assert k.read_bytes().count(b'liuqin-pen') >= 1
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
