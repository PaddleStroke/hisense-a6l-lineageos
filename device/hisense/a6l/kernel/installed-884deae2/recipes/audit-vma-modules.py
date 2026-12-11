"""Audit actual signed vendor and boot module imports against candidate kernel."""
from pathlib import Path
import hashlib,json,subprocess,gzip,struct,os
p=Path(__file__).resolve().parent;w=Path('/home/a6l/idn-vma-20261014');m=w/'vendor-audit';m.mkdir(exist_ok=False)
base=Path('/home/a6l/rom-v2/kit-r7c-user-20261013/rom-v2/images')
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
def symvers(f):return {l.split()[1]:l.split()[0] for l in f.read_text().splitlines() if l.strip()}
old=symvers(Path('/home/a6l/pm-retention-work/pm-late-noirq-kernel-20261006/out-ln/vmlinux.symvers'))
new=symvers(w/'out/vmlinux.symvers')
assert sha(base/'vendor.erofs')=='339693b67f51a02c2ba15e7e03c7abf88b9810dafe3df6dc5a11a4bfbb0f228d'
subprocess.run(['mount','-t','erofs','-o','loop,ro',str(base/'vendor.erofs'),str(m)],check=True)
r=dict(passed=False,phone_touched=False,modules={})
def inspect(f,key):
 t=subprocess.check_output(['modprobe','--dump-modversions',str(f)],text=True)
 imports={l.split()[1]:l.split()[0].lower() for l in t.splitlines() if l.strip()}
 changed={n:dict(module=crc,baseline=old.get(n),candidate=new.get(n)) for n,crc in imports.items() if n in new and int(new[n],16)!=int(crc,16)}
 baseline_bad={n:dict(module=crc,baseline=old[n]) for n,crc in imports.items() if n in old and int(old[n],16)!=int(crc,16)}
 return dict(sha256=sha(f),imports=len(imports),core_imports=sum(n in new for n in imports),crc_mismatches=changed,baseline_mismatches=baseline_bad,raw_imports=imports)
try:
 for f in sorted((m/'lib/modules').glob('*.ko')):r['modules']['vendor/'+f.name]=inspect(f,f.name)
 # The unchanged first-stage module must also match, not just vendor modules.
 pins=json.loads((base/'rom-v1-pins.json').read_text())['images'];boot=(base/pins['boot']['file']).read_bytes()
 assert hashlib.sha256(boot).hexdigest()=='9f96cd5502625f3ffb64e815e81d020924970a966b868d8a9c9dc846082b8838'
 ks,rs=struct.unpack_from('<I',boot,8)[0],struct.unpack_from('<I',boot,16)[0];page=struct.unpack_from('<I',boot,36)[0]
 off=page+((ks+page-1)//page)*page;cpio=gzip.decompress(boot[off:off+rs]);at=0
 while at<len(cpio):
  assert cpio[at:at+6]==b'070701';fields=[int(cpio[at+6+i*8:at+14+i*8],16) for i in range(13)];size,namesize=fields[6],fields[11]
  name=cpio[at+110:at+110+namesize-1].decode();at=(at+110+namesize+3)&~3;data=cpio[at:at+size];at=(at+size+3)&~3
  if name=='TRAILER!!!':break
  if name.endswith('.ko'):
   f=w/('boot-'+Path(name).name);f.write_bytes(data);r['modules']['boot/'+Path(name).name]=inspect(f,name)
 r['affected_modules']=[n for n,v in r['modules'].items() if v['crc_mismatches']]
 r['baseline_mismatches']={n:v['baseline_mismatches'] for n,v in r['modules'].items() if v['baseline_mismatches']}
 r['passed']=not r['affected_modules'] and not r['baseline_mismatches']
finally:
 subprocess.run(['umount',str(m)],check=True)
 (p/'vma-module-abi-audit.json').write_text(json.dumps(r,indent=2)+'\n')
print(json.dumps({k:v for k,v in r.items() if k!='modules'},indent=2))
