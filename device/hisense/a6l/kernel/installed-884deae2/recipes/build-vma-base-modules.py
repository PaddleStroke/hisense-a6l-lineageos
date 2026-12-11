"""Build in-tree modules in the isolated VMA kernel output only."""
from pathlib import Path
import fcntl,hashlib,json,os,subprocess,time
p=Path(__file__).resolve().parent;w=Path('/home/a6l/idn-vma-20261014');o=w/'out';s=Path('/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source')
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
b=json.loads((p/'vma-kernel-build-receipt.json').read_text());assert b['passed'] and b['source_restored'] and b['baseline_unchanged']
assert json.loads((p/'vma-qemu-candidate.json').read_text())['passed']
before=sha(o/'arch/arm64/boot/Image');assert before==b['image_sha256']
lock=Path('/home/a6l/pm-retention-work/kernel-source-exclusive.lock').open('a+');fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
env=os.environ.copy();env['PATH']='/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin:'+env['PATH']
env.update(KBUILD_BUILD_USER='a6l',KBUILD_BUILD_HOST='a6l-build',KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC',KBUILD_BUILD_VERSION='3')
cmd=['make','-C',str(s),'O='+str(o),'ARCH=arm64','LLVM=1','LOCALVERSION=+','-j12','modules']
r=dict(passed=False,phone_touched=False,started_utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),command=cmd)
with (p/'vma-base-modules-build.log').open('w') as log:
 result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT)
r.update(exit=result.returncode,image_unchanged=sha(o/'arch/arm64/boot/Image')==before,config_unchanged=sha(o/'.config')==b['config_sha256'],module_symvers_sha256=sha(o/'Module.symvers') if (o/'Module.symvers').exists() else None,finished_utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()))
r['passed']=r['exit']==0 and r['image_unchanged'] and r['config_unchanged'];(p/'vma-base-modules-build-receipt.json').write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r));assert r['passed']
