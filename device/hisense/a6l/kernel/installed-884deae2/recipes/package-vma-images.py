"""Package exact user boot/vendor with VMA kernel and matching modules only."""
from pathlib import Path
import gzip,hashlib,json,os,shutil,stat,struct,subprocess,uuid,zlib
p=Path(__file__).resolve().parent;w=Path('/home/a6l/idn-vma-20261014');o=w/'out';tree=Path('/home/a6l/android/a6l-lineage24');host=tree/'out-user/host/linux-x86/bin';base=Path('/home/a6l/rom-v2/kit-r7c-user-20261013/rom-v2/images')
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
ka=json.loads((p/'vma-kernel-build-receipt.json').read_text());ma=json.loads((p/'vma-final-module-audit.json').read_text());assert ka['passed'] and ma['passed']
assert json.loads((p/'vma-qemu-modules.json').read_text())['passed']
pins=json.loads((base/'rom-v1-pins.json').read_text())['images'];oldboot=(base/pins['boot']['file']).read_bytes();assert hashlib.sha256(oldboot).hexdigest()=='9f96cd5502625f3ffb64e815e81d020924970a966b868d8a9c9dc846082b8838'
assert sha(o/'arch/arm64/boot/Image')==ka['image_sha256']
parts=w/'boot-parts';args=subprocess.check_output(['python3',str(tree/'system/tools/mkbootimg/unpack_bootimg.py'),'--boot_img',str(base/pins['boot']['file']),'--out',str(parts),'--format','mkbootimg','-0']).split(b'\0');assert args.pop()==b'';args=[x.decode() for x in args]
def pack(argv,path):
 subprocess.run(['python3',str(tree/'system/tools/mkbootimg/mkbootimg.py'),*argv,'--output',str(path)],check=True)
 # mkbootimg clears the unused second-stage address when no second blob exists.
 # Preserve this original legacy header value; it does not enter the image ID.
 data=bytearray(path.read_bytes());assert struct.unpack_from('<I',oldboot,24)[0]==struct.unpack_from('<I',data,24)[0]==0
 assert struct.unpack_from('<I',data,28)[0]==0;data[28:32]=oldboot[28:32];path.write_bytes(data)
pack(args,w/'boot-roundtrip.img');roundtrip=(w/'boot-roundtrip.img').read_bytes();assert roundtrip+bytes(len(oldboot)-len(roundtrip))==oldboot,'baseline boot roundtrip failed'
kernelpath=Path(args[args.index('--kernel')+1]);ramdiskpath=Path(args[args.index('--ramdisk')+1]);originalkernel=kernelpath.read_bytes();obj=zlib.decompressobj(16+zlib.MAX_WBITS);image=obj.decompress(originalkernel);dtb=obj.unused_data;assert obj.eof and hashlib.sha256(image).hexdigest()==ka['baseline_image'] and dtb[:4]==bytes.fromhex('d00dfeed')
newkernel=gzip.compress((o/'arch/arm64/boot/Image').read_bytes(),mtime=0)+dtb;(w/'kernel.gz-dtb').write_bytes(newkernel)
cpio=gzip.decompress(ramdiskpath.read_bytes());at=0;newcpio=bytearray();replaced=[]
while at<len(cpio):
 start=at;assert cpio[at:at+6]==b'070701';hdr=bytearray(cpio[at:at+110]);fields=[int(cpio[at+6+i*8:at+14+i*8],16) for i in range(13)];size,namesize=fields[6],fields[11]
 name=cpio[at+110:at+110+namesize-1].decode();data_at=(at+110+namesize+3)&~3;end=(data_at+size+3)&~3;data=cpio[data_at:data_at+size]
 if name.endswith('.ko'):
  assert name=='lib/modules/sdhci-msm.ko',name
  data=(w/'modules/sdhci-msm.ko').read_bytes();assert hashlib.sha256(data).hexdigest()==ma['modules']['boot/sdhci-msm.ko']['sha256'];hdr[54:62]=f'{len(data):08x}'.encode();replaced.append(name)
  newcpio+=hdr+cpio[start+110:data_at]+data+bytes((-len(data))%4)
 else:newcpio+=cpio[start:end]
 at=end
 if name=='TRAILER!!!':newcpio+=cpio[at:];break
assert replaced==['lib/modules/sdhci-msm.ko'];(w/'ramdisk.gz').write_bytes(gzip.compress(bytes(newcpio),mtime=0))
newargs=args.copy();newargs[newargs.index('--kernel')+1]=str(w/'kernel.gz-dtb');newargs[newargs.index('--ramdisk')+1]=str(w/'ramdisk.gz');pack(newargs,w/'boot-body.img');body=(w/'boot-body.img').read_bytes();assert len(body)<len(oldboot);(w/'boot.img').write_bytes(body+bytes(len(oldboot)-len(body)))
# Header fields outside kernel/ramdisk sizes and legacy image ID are unchanged.
page=struct.unpack_from('<I',oldboot,36)[0];ha,hb=bytearray(oldboot[:page]),bytearray(body[:page])
for a,b in [(8,12),(16,20),(576,608)]:ha[a:b]=hb[a:b]=bytes(b-a)
assert ha==hb,'unexpected boot header change'
layout=w/'vendor-repack';layout.mkdir(exist_ok=False);lower=layout/'lower';merged=layout/'merged';upper=layout/'upper';work=layout/'work';auditroot=layout/'audit'
for d in [lower,merged,upper,work,auditroot]:d.mkdir()
mounted=[]
def mount(args,d):subprocess.run(['mount',*args,str(d)],check=True);mounted.append(d)
def metadata(src,dst):
 s=src.lstat();os.chmod(dst,stat.S_IMODE(s.st_mode));os.chown(dst,s.st_uid,s.st_gid)
 for n in os.listxattr(src):os.setxattr(dst,n,os.getxattr(src,n))
 os.utime(dst,ns=(s.st_atime_ns,s.st_mtime_ns))
def inventory(root):
 result={}
 for q in [root,*sorted(root.rglob('*'))]:
  s=q.lstat();name=str(q.relative_to(root));v=dict(mode=s.st_mode,uid=s.st_uid,gid=s.st_gid,xattrs={n:os.getxattr(q,n,follow_symlinks=False).hex() for n in sorted(os.listxattr(q,follow_symlinks=False)) if not n.startswith(('trusted.overlay.','user.overlay.'))})
  if stat.S_ISREG(s.st_mode):v.update(bytes=s.st_size,sha256=sha(q))
  elif stat.S_ISLNK(s.st_mode):v['target']=os.readlink(q)
  result[name]=v
 return result
r=dict(passed=False,phone_touched=False,system_changed=False,dtbo_changed=False,property_values_changed=False,policy_changed=False,app_modified=False,data_wipe=False)
try:
 original=base/'vendor.erofs';assert sha(original)=='339693b67f51a02c2ba15e7e03c7abf88b9810dafe3df6dc5a11a4bfbb0f228d'
 sb=original.read_bytes()[1024:1152];assert sb[:4]==bytes.fromhex('e2e1f5e0');timestamp=struct.unpack_from('<Q',sb,24)[0];fsuuid=str(uuid.UUID(bytes=sb[48:64]))
 mount(['-t','erofs','-o','loop,ro',str(original)],lower);metadata(lower,upper);mount(['-t','overlay','overlay','-o',f'lowerdir={lower},upperdir={upper},workdir={work},index=off'],merged)
 expected=[]
 for key,v in ma['modules'].items():
  if not key.startswith('vendor/'):continue
  name='lib/modules/'+Path(key).name;assert sha(lower/name)==json.loads((p/'vma-module-abi-audit.json').read_text())['modules'][key]['sha256']
  shutil.copyfile(w/'modules'/Path(key).name,merged/name);metadata(lower/name,merged/name);expected.append(name)
 with (p/'vma-vendor-repack.log').open('w') as log:subprocess.run([str(host/'mkfs.erofs'),'-zlz4hc,9','-C65536','-b4096','-T'+str(timestamp),'--mkfs-time','--preserve-mtime','-U'+fsuuid,'--ovlfs-strip=1',str(w/'vendor.erofs'),str(merged)],stdout=log,stderr=subprocess.STDOUT,check=True)
 mount(['-t','erofs','-o','loop,ro',str(w/'vendor.erofs')],auditroot);before,after=inventory(lower),inventory(auditroot)
 assert set(before)==set(after)
 changed=sorted(n for n in before if before[n]!=after[n]);assert changed==sorted(expected),(set(changed)-set(expected),set(expected)-set(changed))
 for n in changed:assert {k:v for k,v in before[n].items() if k not in ('sha256','bytes')}=={k:v for k,v in after[n].items() if k not in ('sha256','bytes')}
 r.update(passed=True,boot_sha256=sha(w/'boot.img'),boot_bytes=(w/'boot.img').stat().st_size,vendor_sha256=sha(w/'vendor.erofs'),vendor_bytes=(w/'vendor.erofs').stat().st_size,kernel_sha256=ka['image_sha256'],dtb_unchanged=True,cmdline_header_unchanged=True,baseline_boot_roundtrip_exact=True,ramdisk_changed_files=replaced,vendor_changed_files=changed,metadata_and_all_other_files_unchanged=True,file_records_checked=len(before))
finally:
 for d in reversed(mounted):subprocess.run(['umount',str(d)],check=True)
 (p/'vma-image-audit.json').write_text(json.dumps(r,indent=2)+'\n')
print(json.dumps({k:v for k,v in r.items() if k!='vendor_changed_files'}));assert r['passed']
