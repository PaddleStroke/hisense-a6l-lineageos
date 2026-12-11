"""Select only the 135 installed modules and verify every import and dependency."""
from pathlib import Path
import hashlib,json,subprocess,sys
p=Path(__file__).resolve().parent;ext=p.parent;w=Path('/home/a6l/idn-vma-20261014');o=w/'out';dest=w/'modules';dest.mkdir(exist_ok=True)
assert json.loads((p/'vma-custom-build-receipt.json').read_text())['passed']
assert json.loads((p/'vma-overrides-build-receipt.json').read_text())['passed']
actual=json.loads((p/'vma-module-abi-audit.json').read_text())['modules']
oldorigins=json.loads((p/'vma-module-local-origins.json').read_text())
tool=Path('/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin')
sys.path.insert(0,str(ext/'pm-logging-20261005/gpu-cp-reset-fix-20261006'))
from common import exports
sha=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
provenance={l.split()[0]:l.split()[1] for l in (ext/'kernel-r5-20260930/modules-provenance.txt').read_text().splitlines()}
groups=json.loads((p/'vma-custom-build-receipt.json').read_text())['groups']
selected={}
for k in actual:
 n=Path(k).name;origin=provenance.get(n)
 if origin and origin.startswith('intree:'):selected[k]=o/origin.split(':',1)[1]
 if k=='boot/sdhci-msm.ko':selected[k]=o/'drivers/mmc/host/sdhci-msm.ko'
group_names={
 'vib':['a6l_gpio_vib'],'simplefb':['a6l_simplefb'],'tmd':['tmd3702'],'stk':['stk3338_a6l'],
 'camfix2':['v4l2-cci','imx576_a6l','s5k3t1','gt9769','hi846','i2c-qcom-cci'],
 'epd':['panel-a6l-epd-dsi'],'ipa':['ipa2_lite'],'mbhc':['snd-soc-msm8916-analog'],
 'ft8719':['panel-ft8719-tianma-1080x2340'],'tps':['tps65185'],'tfa':['snd-soc-tfa98xx'],
 'voice':['q6cvp','q6cvs','q6mvm','q6voice-common','q6voice','q6voice-dai'],
 'cpr3':['a6l_cpr3'],'osm':['a6l_cpufreq_osm'],'lpi':['pinctrl-lpass-lpi','pinctrl-sdm660-lpass-lpi'],
 'sm8250':['snd-soc-sm8250'],'fastcharge':['qcom_smbx'],'xt_quota2':['xt_quota2'],'uid_sys_stats':['uid_sys_stats'],
 'camss':['qcom-camss'],'venus':['venus-core','venus-enc','venus-dec'],'touch':['edt-ft5x06'],'bms':['pmi8998_fg'],'wdt':['qcom-wdt']}
for group,names in group_names.items():
 d=Path(groups[group]['directory'])
 for n in names:
  matches=list(d.rglob(n+'.ko'));assert len(matches)==1,(group,n,matches)
  selected['vendor/'+n+'.ko']=matches[0]
selected['vendor/q6routing-upstream.ko']=Path(groups['q6ru']['directory'])/'q6routing.ko'
selected['vendor/v4l2-mem2mem.ko']=o/'drivers/media/v4l2-core/v4l2-mem2mem.ko'
selected['vendor/videobuf2-dma-contig.ko']=o/'drivers/media/common/videobuf2/videobuf2-dma-contig.ko'
assert set(selected)==set(actual),(set(actual)-set(selected),set(selected)-set(actual))
sym={l.split()[1]:int(l.split()[0],16) for l in (o/'vmlinux.symvers').read_text().splitlines() if l.strip()};conflicts={}
# Inspect the modules selected for this image, not unused stock alternatives
# in the full kernel Module.symvers (notably the unpatched Venus implementation).
for f in selected.values():
 for name,crc in exports(f).items():
  if name in sym and sym[name]!=crc:conflicts.setdefault(name,[]).append((sym[name],crc,str(f)))
  sym[name]=crc
assert not conflicts,conflicts
r=dict(passed=False,phone_touched=False,module_count=len(selected),export_conflicts=conflicts,modules={})
for key,source in selected.items():
 assert source.is_file(),source
 target=dest/Path(key).name
 subprocess.run([str(tool/'llvm-strip'),'--strip-debug','-o',str(target),str(source)],check=True)
 t=subprocess.check_output(['modprobe','--dump-modversions',str(target)],text=True)
 imports={l.split()[1]:int(l.split()[0],16) for l in t.splitlines() if l.strip()}
 bad={n:dict(module=hex(crc),expected=hex(sym[n]) if n in sym else None) for n,crc in imports.items() if sym.get(n)!=crc}
 vermagic=subprocess.check_output(['modinfo','-F','vermagic',str(target)],text=True).strip();deps=subprocess.check_output(['modinfo','-F','depends',str(target)],text=True).strip()
 oldfile=ext.parents[1]/oldorigins[key][0].replace('\\','/')
 assert oldfile.is_file() and sha(oldfile)==actual[key]['sha256'],(key,oldfile)
 olddeps=subprocess.check_output(['modinfo','-F','depends',str(oldfile)],text=True).strip()
 modname=subprocess.check_output(['modinfo','-F','name',str(target)],text=True).strip();oldname=subprocess.check_output(['modinfo','-F','name',str(oldfile)],text=True).strip()
 good=not bad and vermagic=='7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64' and set(deps.split(','))==set(olddeps.split(',')) and modname==oldname
 r['modules'][key]=dict(source=str(source),sha256=sha(target),bytes=target.stat().st_size,imports=len(imports),crc_mismatches=bad,depends=deps,previous_depends=olddeps,module_name=modname,previous_name=oldname,vermagic=vermagic,passed=good)
assert len({Path(k).name for k in selected})==len(selected)
r['passed']=all(v['passed'] for v in r['modules'].values());(p/'vma-final-module-audit.json').write_text(json.dumps(r,indent=2)+'\n')
print(json.dumps(dict(passed=r['passed'],module_count=len(selected),failed={k:v for k,v in r['modules'].items() if not v['passed']})));assert r['passed']
