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
if sha(raw)!='531cb16737861824fe02a4f0f3cde16262b00d485dfb15f45ff81fb0f36e5012':raise SystemExit('installer mismatch')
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
assert source['memory']==8
data=payload.Fat(v).read('EFI/UniXNU/Payloads/kernel.macho.gpuaddon')
assert sha(data)=='480c1712a730205f401b107e4b78d56674a973c0724e3ea873a6a900c9632ebb'
assert data[:8]==b'NGPUADD2' and struct.unpack_from('<Q',data,16)[0]==len(data)
required={'Info.plist': 'fb83b483b819201240dd34c246dc4ecc2d67f83c6d8ce631920377c428a39a64', 'MacOS/TurnipMetal': '5136b053979c6ab86074cad6994520618a196434369811519fbe03d78d48d8da', 'Resources/compiler.identity': 'abfce3281a3afe0767c7061651e4ff8488d01d1f934426ec32a897c66ed2372c', 'Resources/libAdrenoCompiler.dylib': 'aa541088240715bea133d83943051b3b3b2bb77f6a2d0cc19d7f2c8efe5415e7', '_CodeSignature/CodeResources': 'eb8f5cf1ffe9ecde262f6f35ef58a70c694f8babfd3b27b530dfe6e0da6eb434'}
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

from inputs0528 import prepare
prepare(archive,extract,source,data,device.resolve().parent/'pack',device)
