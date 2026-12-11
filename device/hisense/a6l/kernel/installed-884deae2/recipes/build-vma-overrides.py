"""Rebuild exact retained GPU and Wi-Fi deltas in isolated kernel output."""
from pathlib import Path
import fcntl,hashlib,json,os,subprocess
p=Path(__file__).resolve().parent;ext=p.parent;w=Path('/home/a6l/idn-vma-20261014');o=w/'out';s=Path('/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source');tool=Path('/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin')
assert json.loads((p/'vma-custom-build-receipt.json').read_text())['passed']
lock=Path('/home/a6l/pm-retention-work/kernel-source-exclusive.lock').open('a+');fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
g=ext/'pm-logging-20261005/gpu-cp-reset-fix-20261006';pins=json.loads((g/'source-pins.json').read_text())
mapping={}
for f in (g/'source').iterdir():
 assert sha(f)==pins['source/'+f.name]
 rel='drivers/gpu/drm/msm/'+('adreno/' if f.name in ['a5xx_gpu.c','adreno_device.c','adreno_gpu.c'] else '')+f.name
 mapping[rel]=f.read_bytes()
rel='drivers/net/wireless/ath/ath10k/mac.c';mapping[rel]=(s/rel).read_bytes()
original={}
for rel in mapping:
 f=s/rel
 if f.exists():
  st=f.stat();original[rel]=(f.read_bytes(),st.st_mode,st.st_atime_ns,st.st_mtime_ns)
 else:original[rel]=None
env=os.environ.copy();env['PATH']=str(tool)+':'+env['PATH'];env.update(KBUILD_BUILD_USER='a6l',KBUILD_BUILD_HOST='a6l-build',KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC',KBUILD_BUILD_VERSION='3')
cmd=['make','-C',str(s),'O='+str(o),'ARCH=arm64','LLVM=1','LOCALVERSION=+','-j8','modules']
r=dict(passed=False,phone_touched=False,source_overlay_sha256={},command=cmd)
before=sha(o/'arch/arm64/boot/Image')
try:
 for rel,data in mapping.items():(s/rel).write_bytes(data)
 patch=ext/'wifi-20261008/0005-ath10k-wcn3990-disassoc-quirks.patch'
 subprocess.run(['patch','--fuzz=0','--no-backup-if-mismatch','-p1'],cwd=s,input=patch.read_bytes().replace(b'\r\n',b'\n'),check=True,stdout=subprocess.DEVNULL)
 r['source_overlay_sha256']={rel:sha(s/rel) for rel in mapping}
 with (p/'vma-overrides-build.log').open('w') as log:result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT)
 r['exit']=result.returncode;r['passed']=result.returncode==0
 assert r['passed']
finally:
 for rel,entry in original.items():
  f=s/rel
  if entry is None:f.unlink(missing_ok=True)
  else:
   data,mode,atime,mtime=entry;f.write_bytes(data);os.chmod(f,mode);os.utime(f,ns=(atime,mtime))
 r['sources_restored']=all(not(s/rel).exists() if val is None else (s/rel).read_bytes()==val[0] and (s/rel).stat().st_mtime_ns==val[3] for rel,val in original.items())
 r['image_unchanged']=sha(o/'arch/arm64/boot/Image')==before
 (p/'vma-overrides-build-receipt.json').write_text(json.dumps(r,indent=2)+'\n')
print(json.dumps(r));assert r['passed'] and r['sources_restored'] and r['image_unchanged']
