"""Offline isolated kernel compatibility build; no phone or packaging operations."""
from pathlib import Path
import fcntl, hashlib, json, os, shutil, subprocess, time
p=Path(__file__).resolve().parent
w=Path('/home/a6l/idn-vma-20261014');w.mkdir(exist_ok=False)
src=Path('/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source')
prior=Path('/home/a6l/pm-retention-work/pm-late-noirq-kernel-20261006/out-ln')
out=w/'out'; tool=Path('/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin')
root=p.parents[2]; pm=root/'firmware/extracted/pm-logging-20261005'
sha=lambda f:hashlib.sha256(Path(f).read_bytes()).hexdigest()
assert sha(prior/'arch/arm64/boot/Image')=='1bb823c8c05bb715f4c86ccc7f35809622f295ff531a3ccf93995106fdcb21b9'
assert sha(prior/'.config')=='832da3c0f5a50a0b7dad9e3f8fe1a232e01f7929f4ec9f25566042e8b4f56d45'
assert sha(prior/'vmlinux.symvers')=='83d17fed87b7f8c9ee6f3c91b3f703eb7511696af80747d1e5fa24be6a9fd6cb'
assert min(shutil.disk_usage('/home/a6l').free,shutil.disk_usage('/mnt/c').free)>30*1024**3
lock1=Path('/home/a6l/pm-retention-work/kernel-source-exclusive.lock').open('a+');fcntl.flock(lock1,fcntl.LOCK_EX|fcntl.LOCK_NB)
lock2=Path('/home/a6l/pm-retention-work/pm-debug-kernel-20261004/incremental-build.lock').open('a+');fcntl.flock(lock2,fcntl.LOCK_EX|fcntl.LOCK_NB)
files={
 'drivers/base/power/main.c':pm/'pm-late-noirq-prefix-20261006/source/drivers/base/power/main.c',
 'kernel/power/suspend.c':pm/'pm-late-noirq-prefix-20261006/source/kernel/power/suspend.c',
 'include/linux/a6l_pm_prefix.h':pm/'pm-late-noirq-prefix-20261006/source/include/linux/a6l_pm_prefix.h',
 'drivers/usb/dwc3/gadget.c':pm/'usb-ep0-start-only-v2/source/drivers/usb/dwc3/gadget.c',
 'drivers/usb/dwc3/dwc3-qcom-legacy.c':pm/'usb-parent-context-candidate/dwc3-qcom-legacy.c'}
receipt=json.loads((pm/'pm-late-noirq-prefix-20261006/kernel-build/build-receipt.json').read_text())
expected=receipt['candidate_source_sha256'].copy()
prev=json.loads((pm/'pm-ordinary-prefix-kernel-build-20261005/build-receipt.json').read_text())
expected.update({k:v for k,v in prev['candidate_source_sha256'].items() if k not in expected})
assert {r:sha(q) for r,q in files.items()}==expected
original={}
for rel in files:
 q=src/rel
 if q.exists():
  st=q.stat();original[rel]=(q.read_bytes(),st.st_mode,st.st_atime_ns,st.st_mtime_ns)
 else:original[rel]=None
r=dict(passed=False,phone_operations=False,started_utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),source=str(src),output=str(out),baseline_image=sha(prior/'arch/arm64/boot/Image'),source_overlay=expected)
def save(): (p/'vma-kernel-build-receipt.json').write_text(json.dumps(r,indent=2)+'\n')
env=os.environ.copy();env['PATH']=str(tool)+':'+env['PATH']
env.update(KBUILD_BUILD_USER='a6l',KBUILD_BUILD_HOST='a6l-build',KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC',KBUILD_BUILD_VERSION='3')
cmd=['make','-C',str(src),'ARCH=arm64','LLVM=1','LOCALVERSION=+','O='+str(out),'-j12']
try:
 subprocess.run(['cp','-a','--reflink=auto',str(prior),str(out)],check=True)
 (out/'Makefile').write_text('# Isolated VMA compatibility clone\nexport KBUILD_OUTPUT = '+str(out)+'\ninclude '+str(src/'Makefile')+'\n')
 for rel,f in files.items(): (src/rel).write_bytes(f.read_bytes())
 old=(out/'.config').read_text();assert old.count('# CONFIG_ANON_VMA_NAME is not set')==1
 (out/'.config').write_text(old.replace('# CONFIG_ANON_VMA_NAME is not set','CONFIG_ANON_VMA_NAME=y'))
 with (p/'vma-kernel-build.log').open('w') as log:
  subprocess.run(cmd+['olddefconfig'],env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
  delta=[x for x in (out/'.config').read_text().splitlines() if x not in old.splitlines()]
  removed=[x for x in old.splitlines() if x not in (out/'.config').read_text().splitlines()]
  assert delta==['CONFIG_ANON_VMA_NAME=y'] and removed==['# CONFIG_ANON_VMA_NAME is not set'],(delta,removed)
  r.update(config_added=delta,config_removed=removed,phase='building');save()
  subprocess.run(cmd+['Image'],env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
 def symvers(f):return {l.split()[1]:l.split()[0] for l in f.read_text().splitlines() if l.strip()}
 a,b=symvers(prior/'vmlinux.symvers'),symvers(out/'vmlinux.symvers')
 changes={k:dict(before=a.get(k),after=b.get(k)) for k in a.keys()|b.keys() if a.get(k)!=b.get(k)}
 (p/'vma-export-crc-diff.json').write_text(json.dumps(changes,indent=2)+'\n')
 assert (out/'include/config/kernel.release').read_text().strip()=='7.2.3-a6l-probe+'
 assert sha(out/'certs/signing_key.x509')==sha(prior/'certs/signing_key.x509')
 r.update(passed=True,phase='built_abi_audit_pending',image_sha256=sha(out/'arch/arm64/boot/Image'),config_sha256=sha(out/'.config'),export_crc_changes=len(changes),vmlinux_symvers_sha256=sha(out/'vmlinux.symvers'),signing_certificate_unchanged=True)
except Exception as e:
 r['error']=repr(e);raise
finally:
 for rel,entry in original.items():
  q=src/rel
  if entry is None:q.unlink(missing_ok=True)
  else:
   data,mode,atime,mtime=entry;q.write_bytes(data);os.chmod(q,mode);os.utime(q,ns=(atime,mtime))
 r['source_restored']=all(not(src/rel).exists() if val is None else (src/rel).read_bytes()==val[0] and (src/rel).stat().st_mtime_ns==val[3] for rel,val in original.items())
 r['baseline_unchanged']=sha(prior/'arch/arm64/boot/Image')==r['baseline_image'] and sha(prior/'.config')=='832da3c0f5a50a0b7dad9e3f8fe1a232e01f7929f4ec9f25566042e8b4f56d45'
 r['finished_utc']=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime());save();print(json.dumps(r))
