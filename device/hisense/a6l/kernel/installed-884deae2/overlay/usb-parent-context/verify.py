#!/usr/bin/env python3
import hashlib,json,pathlib,subprocess
p=pathlib.Path(__file__).resolve().parent
def function(s,signature):
 a=s.index(signature);brace=s.index('{',a);depth=0
 for i in range(brace,len(s)):
  if s[i]=='{':depth+=1
  elif s[i]=='}':
   depth-=1
   if depth==0:return s[a:i+1]+'\n'
 raise ValueError(signature)
results=[]
for baseline,sanitize in [(True,False),(False,False),(False,True)]:
 variant='baseline' if baseline else ('candidate-asan' if sanitize else 'candidate')
 source=p/('baseline-dwc3-qcom-legacy.c' if baseline else 'dwc3-qcom-legacy.c');s=source.read_text()
 bodies=''.join(function(s,n) for n in ['static inline void dwc3_qcom_setbits(','static inline void dwc3_qcom_clrbits(','static void dwc3_qcom_vbus_override_enable(','static void dwc3_qcom_select_utmi_clk(','static int dwc3_qcom_resume(','static int __maybe_unused dwc3_qcom_pm_resume('])
 (p/(variant+'-extracted.inc')).write_text(bodies)
 c=p/(variant+'-test.c');c.write_text('#include "fixture-support.h"\n'+bodies+(p/'fixture-main.inc').read_text())
 exe=p/(variant+'-test');cmd=['cc','-std=gnu11','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-function']
 if sanitize:cmd+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
 cmd+=[str(c),'-o',str(exe)];subprocess.run(cmd,check=True)
 r=subprocess.run([str(exe)]+(['baseline'] if baseline else []),text=True,capture_output=True)
 (p/(variant+'-test.log')).write_text(r.stdout+r.stderr)
 results.append({'variant':variant,'command':cmd,'rc':r.returncode,'output':r.stdout+r.stderr})
 if r.returncode:raise SystemExit(r.stdout+r.stderr)
(p/'fixture-receipt.json').write_text(json.dumps({'passed':True,'tests':results,'limitations':['Actual function/helper bodies extracted from pinned source; read/write, clock, properties and delays mocked.','Lost register context is an injected hypothesis, not a physical measurement.','No hardware, kernel compilation, concurrent extcon or genpd firmware behavior proven.']},indent=2)+'\n')
