"""Revalidate the checkpoint's signed volume manifests against the fresh raw images."""
import hashlib,json,os,shutil,struct,subprocess,sys
from pathlib import Path

def digest(data):
    return hashlib.sha256(data).hexdigest()

def public_material(job,base):
    data=json.loads((Path(__file__).parent/'system-verification.json').read_text())
    public=bytes.fromhex(data['public'])
    policies=bytes.fromhex(data['policies'])
    assert digest(public)=='f35844daebfb3a620e27634c7b36ece4d6d6d8e32bbbd750ffe5fc9159f077ce'
    assert digest(policies)=='3e170057e0e142ac41552a27530a5bb9f64f3c0321c7a9cad9cdc9db5a4d42b5'
    assert struct.unpack_from('<8sQQQ',policies)==(b'VROOTB01',1,3,len(policies))
    records={}
    for i,name in enumerate(('OS','SystemOS','App')):
        a,n=struct.unpack_from('<QQ',policies,32+16*i)
        assert a==80+i*544 and n==544
        records[name]=policies[a:a+n]
    return public,records,data

def revalidate(tree,core,policies,name,image,uuid):
    job=Path(os.environ['PAD_CHECKPOINT'])
    public,headers,meta=public_material(job,Path(os.environ['RUNNER_TEMP'])/'kernel')
    output=tree/'build'/('verified-root-'+name)
    hashes=(output/'hashes.bin').read_bytes()
    assert digest(hashes)==meta['inputs']['tree/build/verified-root-'+name+'/hashes.bin']
    header=headers[name]
    checked=json.loads((output/'verification.json').read_text())
    assert header[56:88].hex()==checked['image_sha256']
    manifest=output/'manifest.bin'
    key=output/'trusted-key.bin'
    manifest.write_bytes(header+hashes)
    key.write_bytes(public)
    subprocess.run([sys.executable,str(core/'kits/VerifiedRoot/tools/verify_image.py'),
        '--library',str(tree/'build/verified-root-host/verified-root.dylib'),
        '--manifest',str(manifest),'--trusted-key',str(key),'--image',str(image),
        '--volume-uuid',uuid,'--minimum-generation','1','--output',str(output/'verification.json')],check=True)
    result=json.loads((output/'verification.json').read_text())
    assert result['real_c_signature_and_block_verification'] and result['trusted_key_sha256']==digest(public)
    assert result['image_sha256']==checked['image_sha256'] and result['blocks_verified']==checked['blocks_verified']
    dest=policies/name
    (dest/'manifest.header.bin').write_bytes(header)
    for file in ('trusted-key.bin','verification.json'):
        shutil.copyfile(output/file,dest/file)
    print('Revalidated signed checkpoint and every block of',name,flush=True)
