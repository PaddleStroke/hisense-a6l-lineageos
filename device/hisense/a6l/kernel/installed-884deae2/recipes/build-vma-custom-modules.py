"""Rebuild retained port module sources against the isolated VMA kernel."""
from pathlib import Path
import fcntl,hashlib,json,os,shutil,subprocess,time
p=Path(__file__).resolve().parent;ext=p.parent;w=Path('/home/a6l/idn-vma-20261014');o=w/'out';s=Path('/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source');custom=w/'custom';custom.mkdir(exist_ok=True)
tool=Path('/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin');old=Path('/home/a6l/kernel/out-a6l-rom-r5/oot')
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
assert json.loads((p/'vma-base-modules-build-receipt.json').read_text())['passed']
lock=Path('/home/a6l/pm-retention-work/kernel-source-exclusive.lock').open('a+');fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
env=os.environ.copy();env['PATH']=str(tool)+':'+env['PATH'];env.update(KBUILD_BUILD_USER='a6l',KBUILD_BUILD_HOST='a6l-build',KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC',KBUILD_BUILD_VERSION='3')
r=json.loads((p/'vma-custom-build-receipt.json').read_text()) if (p/'vma-custom-build-receipt.json').exists() else dict(passed=False,phone_touched=False,groups={},source_changes_in_kernel_tree=False)
def save(): (p/'vma-custom-build-receipt.json').write_text(json.dumps(r,indent=2)+'\n')
def copy(src,dst):
 assert src.is_dir(),str(src)
 if dst.exists():return
 def ignore(d,names):return [n for n in names if n.endswith(('.o','.ko','.cmd','.mod','.mod.c','.o.d','.log')) or n.startswith('.') or n in ('Module.symvers','modules.order')]
 shutil.copytree(src,dst,ignore=ignore,symlinks=False)
def build(name,source,rel='.',kbuild=None,edit=None):
 d=custom/name;copy(source,d);m=d/rel
 if kbuild is not None:(m/'Kbuild').write_text(kbuild)
 if edit is not None:edit(d)
 inputs={str(f.relative_to(d)):sha(f) for f in d.rglob('*') if f.is_file() and f.suffix in ('.c','.h','.inc') and not f.name.endswith('.mod.c')}
 if r['groups'].get(name,{}).get('passed') and inputs==r['groups'][name]['source_sha256']:
  print('ALREADY BUILT',name,flush=True);return
 cmd=['make','-C',str(s),'O='+str(o),'ARCH=arm64','LLVM=1','LOCALVERSION=+','-j8','M='+str(m)]
 extras=[str(custom/n/'Module.symvers') for n in ['cpr3'] if (custom/n/'Module.symvers').exists() and name=='osm']
 if extras:cmd+=['KBUILD_EXTRA_SYMBOLS='+' '.join(extras)]
 cmd+=['modules'];entry=dict(source=str(source),directory=str(m),source_sha256=inputs,passed=False,command=cmd);r['groups'][name]=entry;save()
 with (p/('vma-custom-'+name+'.log')).open('w') as log:result=subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT)
 entry['exit']=result.returncode;entry['passed']=result.returncode==0;save();assert entry['passed'],name
 print('BUILT',name,flush=True)
def put(src,dst):assert src.is_file(),str(src);shutil.copyfile(src,dst)
def tfa_overlay(d):
 upper=Path('/home/a6l/speaker-sleep-build-20261012/k/upper/out-a6l-rom-r5/oot/tfa')
 for f in upper.rglob('*'):
  if f.is_file() and f.suffix in ('.c','.h') and not f.name.endswith('.mod.c'):
   target=d/f.relative_to(upper);target.parent.mkdir(parents=True,exist_ok=True);put(f,target)
def patch(d,f,strip):
 patchfile=d/'retained.patch';patchfile.write_bytes(f.read_bytes().replace(b'\r\n',b'\n'))
 marker=d/'retained.patch.applied'
 if not marker.exists():subprocess.run(['patch','--fuzz=0','-p'+str(strip),'--no-backup-if-mismatch','-i',str(patchfile)],cwd=d,check=True,stdout=subprocess.DEVNULL);marker.write_text(sha(f))
try:
 for name in ['vib','simplefb','tmd','stk']:build(name,old/name)
 build('camfix2',old/'camfix2',edit=lambda d:put(ext/'camera-controls-20261003/hi846-timing-candidate/hi846.c',d/'hi846.c'))
 build('epd',Path('/home/a6l/scratch/bh2k/new/r5/epd'))
 build('ipa',Path('/home/a6l/scratch/bh2k/new/r5/ipa'))
 build('mbhc',Path('/home/a6l/scratch/bh2k/new/r5/mbhc'))
 build('ft8719',old/'ft8719',edit=lambda d:patch(d,ext/'reboot-hang-20261006/fix-C-panel-restart-state-CANDIDATE/panel-ft8719-restart-keep-awake.patch',6))
 build('tps',Path('/home/a6l/eink-tps-20261013'),kbuild='obj-m += tps65185.o\n')
 build('tfa',old/'tfa',edit=tfa_overlay)
 build('voice',Path('/home/a6l/scratch/voice-controls-20261003-063728/candidate'),rel='sound/soc/qcom/qdsp6',kbuild='obj-m += q6cvp.o q6cvs.o q6mvm.o q6voice-common.o q6voice.o q6voice-dai.o\nccflags-y += -I$(src)/include\n')
 build('q6ru',old/'q6ru',rel='qdsp6')
 build('cpr3',Path('/home/a6l/cpufreq-work-20261007/src/cpr3'))
 build('osm',Path('/home/a6l/cpufreq-work-20261007/src/osm'))
 build('lpi',Path('/home/a6l/kernel/lpi-resume-20261008/patched'))
 build('sm8250',Path('/home/a6l/kernel/sm8250-bews-20261008/patched'))
 build('fastcharge',Path('/home/a6l/scratch/fastcharge-rom-221757/r5'))
 for name in ['xt_quota2','uid_sys_stats']:build(name,Path('/home/a6l/kernel/android-gaps-build/r5')/name)
 build('camss',Path('/home/a6l/hwisp-r6-20261006/m4/build/drivers/media/platform/qcom/camss'))
 build('venus',Path('/home/a6l/venus-impl-work-20261006/kmod/venus'))
 # Single in-tree driver copies need no private relative headers.
 for name,source,filename in [
  ('touch',ext/'wake-touch-20261011/src','edt-ft5x06.c'),
  ('bms',Path('/home/a6l/bms-work-20261009/k/upper/a6l-rom-r5-src/drivers/power/supply'),'pmi8998_fg.c')]:
  d=custom/(name+'-input');d.mkdir(exist_ok=True);put(source/filename,d/filename)
  build(name,d,kbuild='obj-m += '+filename[:-2]+'.o\n')
 d=custom/'wdt-input';d.mkdir(exist_ok=True);put(s/'drivers/watchdog/qcom-wdt.c',d/'qcom-wdt.c')
 build('wdt',d,kbuild='obj-m += qcom-wdt.o\n',edit=lambda d:patch(d,ext/'reboot-hang-20261006/fix-B-watchdog-stop-on-reboot/qcom-wdt-stop-on-reboot.patch',3))
 r['passed']=True
finally:save()
