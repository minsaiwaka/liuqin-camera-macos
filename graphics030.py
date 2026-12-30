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
if sha(raw)!='4040364d0a05f213c3c1d8682feb51ed432f7d02cf4a9c31fc2bee9e96134e22':raise SystemExit('installer mismatch')
ram=start_image.boot_parts(raw)[2]
archive=subprocess.run(['zstd','-qdc'],input=ram[28410034:],capture_output=True,check=True).stdout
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
assert sha(data)=='14bad64476731ed38643011e64f4bfe477caf25c09a1de266b5fe749d98022ff'
assert data[:8]==b'NGPUADD2' and struct.unpack_from('<Q',data,16)[0]==len(data)
required={
'Info.plist':'fb83b483b819201240dd34c246dc4ecc2d67f83c6d8ce631920377c428a39a64',
'MacOS/TurnipMetal':'d0dcac721a28de1b7d5a93ac43af1da317fce2a0ae9a69725e917ece93c36dc2',
'Resources/compiler.identity':'a638c569c61ccc90ac8850877d20ceaea366960048060c0a7a585f30f899eb5c',
'Resources/libAdrenoCompiler.dylib':'e0c87e251ff5ccd331688137213f72c769e1d8b8479aa3f5f13edb11c1d1958d',
'_CodeSignature/CodeResources':'00456497a39e2b8c5dfbb16455040552d9b7e458ec69fba6e511108f3ca8bf34'}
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

from inputs030 import prepare
prepare(archive,extract,source,data,device.resolve().parent/'pack',device)
