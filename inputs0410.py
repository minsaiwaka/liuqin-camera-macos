"""Pin common release assets. Device firmware, kernel and device tree are built locally."""
from pathlib import Path
import hashlib, json, struct, sys

def sha(data):
    return hashlib.sha256(data).hexdigest()

def prepare(archive, extract, source, addon, root, device):
    import seed
    from uuid import UUID
    assert __debug__ and source['version']=='0.4.10'
    assert sha(addon)=='d9d51b123e49a1e86b4f0df198fe32ec76afeee0463a4ac7fb580f36ac162137'
    root.mkdir(exist_ok=True)
    (root/'release-addon.bin').write_bytes(addon)
    directory=root/'seed'
    directory.mkdir(exist_ok=True)
    for filename, digest in {
        'seed.dbr':'4fc37fe66331af2e539df9055c608875fc16348222718fbca5daf047ce1d0208',
        'sizes.bin':'784a40bdea1a5730490c247a24d2ebe92a7244b84de065044a5879d0f1a901e8',
        'sizes.json':'64f2125ff69297a335245172493dcb150813bbe54edda62ee25970213efc2679'
    }.items():
        blob=extract(archive,'pack/seed/'+filename)
        assert sha(blob)==digest
        (directory/filename).write_bytes(blob)
    data,size,identity=seed.for_size(directory,200)
    assert size==200<<30 and identity
    for blob in (data,(directory/'seed.dbr').read_bytes()):
        uuids={str(UUID(bytes=p[240:256])).upper() for p in seed.pages_of(blob)[1].values() if p[32:36]==b'APSB'}
        assert len(uuids)==1 and ('CONFIG_XNU_OWNER_DATA_VOLUME_UUID="'+next(iter(uuids))+'"') in (device/'configs/liuqin_macos_defconfig').read_text()
    manifest=extract(archive,'pack/manifest.bin')
    assert sha(manifest)==source['system']['manifest_sha256']=='d93a00b589d64b7e0757aa40288aaa927a5364382ec5a0dd08faa3629d9a7d8b'
    (root/'release-manifest.bin').write_bytes(manifest)
    print('Stock addon, Data UUID, 200 GiB seed and system layout checked.', flush=True)

def metadata(work,root):
    # The tablet streams the images. Only the manifest and layout are needed on the Mac.
    manifest=(root/'release-manifest.bin').read_bytes()
    assert len(manifest)==4096 and sha(manifest)=='d93a00b589d64b7e0757aa40288aaa927a5364382ec5a0dd08faa3629d9a7d8b'
    assert sha(manifest[:4064])==manifest[4064:].hex()
    magic,version,count,total=struct.unpack_from('<8sIIQ',manifest)
    assert (magic,version,count,total)==(b'SHNGROOT',2,6,17603493888)
    windows,objects=[],[]
    for i in range(count):
        n,off,size,block,flags,digest=struct.unpack_from('<32sQQII32s',manifest,24+i*128)
        name=('OS','SystemOS','App')[i%3]
        key=name if i<3 else name+'.vroot'
        assert n.rstrip(b'\0')==key.encode() and (block,flags)==((512,1) if i<3 else (4096,3))
        if i<3:
            measured=json.loads((work/'runtime'/(name+'.measured.json')).read_text())
            assert measured==[size,digest.hex()],name
        else:
            hashes=(work/'tree/build'/('verified-root-'+name)/'hashes.bin').read_bytes()
            assert len(hashes)==size and sha(hashes)==digest.hex(),name
        (windows if i<3 else objects).append(dict(name=key,offset=off,size=size,sha256=digest.hex()))
    folder=work/'userdata'
    folder.mkdir(exist_ok=True)
    (folder/'userdata-manifest.bin').write_bytes(manifest)
    (folder/'userdata-root.json').write_text(json.dumps(dict(windows=windows,objects=objects,image_bytes=total,manifest_sha256=sha(manifest))))
    print('Three raw images and all three newly built block tables agree with the release.')

def replace(path, before, after):
    text=path.read_text()
    assert text.count(before)==1,before
    path.write_text(text.replace(before,after))

def configure(device):
    scripts=device/'scripts'
    mac=scripts/'build-mac.sh'
    pre=scripts/'prepare-macos-install.py'
    replace(mac,'UNIXNU_IPSW_JOBS=8 python3','UNIXNU_IPSW_JOBS=24 python3')
    replace(mac,'[ -f "$P/blank.dbr" ] || sudo','[ -f "$P/seed/sizes.json" ] || sudo')
    replace(mac,'--data-ramdisk "$seed" "${args[@]}"','--gpu-addon "$PROJ/pack/release-addon.bin" --data-ramdisk "$seed" "${args[@]}"')
    replace(mac,'  python3 scripts/prepare-macos-install.py','  UNIXNU_DATA_RAMDISK="$PROJ/pack/seed/seed.dbr" python3 scripts/prepare-macos-install.py')
    replace(pre,"with raw.open('wb') as output:", """import hashlib
            h=hashlib.sha256()
            with raw.open('wb') as output:""")
    replace(pre,'                    output.write(block)',"""                    output.write(block)
                    h.update(block)
            assert raw.stat().st_size==size
            (runtime/(name+'.measured.json')).write_text(json.dumps([size,h.hexdigest()]))""")
    replace(mac,'  python3 scripts/build-userdata-macos.py --page-size 16k','  python3 "$PROJ/overlay/inputs0410.py" metadata "$WORK" "$PROJ/pack"')
    replace(mac,'  package "$P/seed/seed.dbr" 0000000000000002',
            '  package "$P/seed/seed.dbr" 0000000000000002\n  python3 "$PROJ/overlay/inputs0410.py" check "$WORK" "$PROJ/UniXNU"')

if __name__=='__main__':
    assert __debug__
    if sys.argv[1]=='configure':
        configure(Path(sys.argv[2]))
    elif sys.argv[1]=='metadata':
        metadata(*map(Path,sys.argv[2:]))
    elif sys.argv[1]=='check':
        work,core=map(Path,sys.argv[2:])
        sys.path.insert(0,str(core/'scripts'))
        from unixnu.kernel import require_adreno_abi
        require_adreno_abi(work/'kernel/kernel.macho',sha((work/'tree/drivers/Adreno740/NativeAdrenoABI.h').read_bytes()))
    else:
        raise ValueError('unknown mode')
