"""Verify the pinned device release and isolate common components for the same OS and Adreno 730."""
import hashlib,json,struct,subprocess,sys,zlib
from pathlib import Path
device,image,kernel,destination=map(Path,sys.argv[1:])
sys.path[:0]=[str(device/'scripts'),str(device/'installer/tablet')]
import start_image, payload
def sha(b):return hashlib.sha256(b).hexdigest()
def extract(cpio,member):
    at=0
    while at<len(cpio):
        assert cpio[at:at+6]==b'070701'
        f=[int(cpio[i:i+8],16) for i in range(at+6,at+110,8)]
        name=cpio[at+110:at+109+f[11]].decode()
        off=(at+110+f[11]+3)&~3
        if name==member:return cpio[off:off+f[6]]
        at=(off+f[6]+3)&~3
    raise ValueError(member)

assert __debug__
raw=image.read_bytes()
if sha(raw)!='74a086e05a1f790602938bd17d91ecd68b1da326cb90826bd5319b8ea8cb5026':raise SystemExit('installer mismatch')
ram=start_image.boot_parts(raw)[2]
archive=subprocess.run(['zstd','-qdc'],input=ram,capture_output=True,check=True).stdout
source=json.loads(extract(archive,'pack/pack.json'))
patch=extract(archive,'pack/payload.zst')
assert sha(patch)==source['files']['payload.zst']
if not kernel.exists():
    import runpy,apple
    meta=source['kernelcache']
    key=apple.Remote(source['system']['url'],meta['start'],meta['size'])
    try: archive_entry=key.read(meta['size'])
    finally: key.close()
    plain=zlib.decompress(archive_entry,-15) if meta['method']==8 else archive_entry
    cache=runpy.run_path(str(device/'scripts/make-installer-pack.py'))['kernelcache_of'](plain)
    assert len(cache)==meta['plain'] and sha(cache)==meta['sha256']
    kernel.parent.mkdir(parents=True,exist_ok=True)
    kernel.write_bytes(cache)
assert sha(kernel.read_bytes())==source['kernelcache']['sha256']
v=subprocess.run(['zstd','-qdc','--long=31',f'--patch-from={kernel}'],input=patch,capture_output=True,check=True).stdout
assert sha(v)==source['payload_sha256']
import tempfile
with tempfile.TemporaryDirectory() as tmp:
    base=Path(tmp)/'base.bin'
    base.write_bytes(v)
    del v
    mempatch=extract(archive,'pack/memory-8/payload.zst')
    assert sha(mempatch)==source['files']['memory-8/payload.zst']
    v=subprocess.run(['zstd','-qdc','--long=31',f'--patch-from={base}'],input=mempatch,capture_output=True,check=True).stdout
    assert sha(v)==source['variants']['8']['payload_sha256']
data=payload.Fat(v).read('EFI/UniXNU/Payloads/kernel.macho.gpuaddon')
assert sha(data)=='d9d51b123e49a1e86b4f0df198fe32ec76afeee0463a4ac7fb580f36ac162137'
assert data[:8]==b'NGPUADD2' and struct.unpack_from('<Q',data,16)[0]==len(data)
required={'Info.plist': 'fb83b483b819201240dd34c246dc4ecc2d67f83c6d8ce631920377c428a39a64', 'MacOS/TurnipMetal': '54a7556a59c1d2d3bfb9b581aca4c70b85a586ca513614536366e2ca601977f3', 'Resources/compiler.identity': '3fc0becf5d16a21a5384ca66247dc6da48a6fb8e6f2f8e7ae521f4ca20a2c0f0', 'Resources/libAdrenoCompiler.dylib': 'b352ecbdf53a677201b162ff4ec4dcc1aa050942c2e29787420add57c9bc1404', '_CodeSignature/CodeResources': 'ee51aa3e8becfebfa8e1bdef689555dc5caeefe424eb91b5bffd4af1e7758900'}
for rel,digest in required.items():
    key=('GPUBundles/TurnipMetal.bundle/Contents/'+rel).encode()+b'\0'
    assert data.count(key)==1
    pos=data.index(key)
    n,mode,size,z=struct.unpack_from('<IIQQ',data,pos-24)
    assert n==len(key) and mode in (0o755,0o644)
    at=(pos+n+7)&~7
    item=zlib.decompress(data[at:at+z])
    assert len(item)==size and sha(item)==digest
    path=destination/'Contents'/rel
    path.parent.mkdir(exist_ok=True,parents=True)
    path.write_bytes(item)
    path.chmod(mode)
    print(rel,len(item),digest[:16])

from inputs0410 import prepare
prepare(archive,extract,source,data,device.resolve().parent/'pack',device)
