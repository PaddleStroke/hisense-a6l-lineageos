from pathlib import Path
import os, subprocess, tempfile, sys
p=Path(sys.argv[1]).resolve(); switcher=Path(sys.argv[2]).resolve()

def method(source, name):
    a=source.index('static irqreturn_t '+name+'(');b=source.index('{',a);depth=0
    for end in range(b,len(source)):
        depth+=(source[end]=='{')-(source[end]=='}')
        if not depth:return source[a:end+1]
    raise AssertionError('unclosed function')

with tempfile.TemporaryDirectory(prefix='a6l-power-diag-test-') as directory:
 w=Path(directory);inc=w/'include/android';inc.mkdir(parents=True)
 (inc/'log.h').write_text('''#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6
static inline int __android_log_write(int p, const char *t, const char *v) {(void)p;(void)t;(void)v;return 0;}
''')
 binary=w/'dualux'
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-pthread','-DA6L_ANDROID_LOG','-I'+str(w/'include'),str(p/'diag-switcher/native/a6l_dualux.c'),str(p/'diag-switcher/native/dualux_logic.c'),'-o',str(binary),'-lm'],check=True)
 tests=switcher
 subprocess.run(['python3',str(tests/'experiments/wake-touch-counters/e2e_touch_diag.py'),str(binary)],check=True,timeout=30)
 root=w/'root';props=w/'props';props.mkdir()
 for n,v in {'sys/class/backlight/backlight/max_brightness':'4095','sys/class/backlight/backlight/brightness':'2000','sys/class/backlight/backlight/bl_power':'0','sys/class/drm/card0-DSI-1/modes':'1080x2340','sys/class/drm/card0-DSI-1/dpms':'On','sys/bus/i2c/devices/1-0038/a6l_stats':'a6l=1 chg=1 chg_applied=1 chg_writes=2 chg_errors=0','sys/bus/platform/drivers/pm8941-pwrkey/test-power/a6l_wake_stats':'a6l=1 irqs=3 debounced=1 errors=0\nirq=2 boot_us=200 mono_us=100 debounce_end_us=110 outcome=1 raw=-1 last=0 input_down=0 synthetic=0\nirq=3 boot_us=250 mono_us=150 debounce_end_us=110 outcome=0 raw=0 last=0 input_down=0 synthetic=1'}.items():
  f=root/n;f.parent.mkdir(parents=True,exist_ok=True);f.write_text(v+'\n')
 r=subprocess.run([str(binary),'--sysroot',str(root),'--prop-dir',str(props),'--key-dev','none','--power-dev','none','--front-dev','none','--no-uinput','--exit-after','3'],capture_output=True,text=True,timeout=10)
 assert r.returncode==0
 assert 'wake power counters sample=1 generation=1 a6l=1 irqs=3' in r.stdout,r.stdout
 assert 'wake power counters sample=1 generation=1 irq=2' in r.stdout,r.stdout
 assert 'wake power counters sample=1 generation=1 irq=3' in r.stdout,r.stdout
 assert 'chg=1 chg_applied=1 chg_writes=2 chg_errors=0' in r.stdout
 print('WAKE_DIAG_PASS multiline_ring_preserved charger_readback_logged')
 pre=r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int irqreturn_t;
#define IRQ_HANDLED 1
#define PON_RT_STS 16
#define dev_dbg(...) ((void)0)
struct input_dev { int state, n, events[8]; };
struct pm8941_data {unsigned int status_bit;};
struct pm8941_pwrkey {void *dev,*regmap;unsigned int baseaddr,code,sw_debounce_time_us;int64_t sw_debounce_end_time;bool last_status;struct pm8941_data *data;struct input_dev *input;};
static int64_t clock_us;static unsigned int reg_value;static int reg_error,seen,outcome_seen,synthetic_seen;
static int64_t ktime_get(void){return clock_us;}
static int ktime_before(int64_t a,int64_t b){return a<b;}
static int64_t ktime_add_us(int64_t a,unsigned int b){return a+b;}
static int regmap_read(void *map,unsigned int addr,unsigned int *v){(void)map;(void)addr;*v=reg_value;return reg_error;}
static void input_report_key(struct input_dev *d,unsigned int code,int state){(void)code;state=!!state;if(state!=d->state){d->state=state;d->events[d->n++]=state;}}
static void input_sync(struct input_dev *d){(void)d;}
static void a6l_key_record(struct pm8941_pwrkey *key,int outcome,int raw,bool synthetic){(void)key;(void)raw;seen++;outcome_seen=outcome;synthetic_seen=synthetic;}
'''
 base=method((p/'src/pm8941-pwrkey.baseline.c').read_text(),'pm8941_pwrkey_irq').replace('pm8941_pwrkey_irq(','baseline_irq(')
 diag=method((p/'src/pm8941-pwrkey.c').read_text(),'pm8941_pwrkey_irq').replace('pm8941_pwrkey_irq(','diag_irq(')
 main=r'''
int main(void){
 struct pm8941_data data={1};unsigned checks=0;
 for(unsigned i=0;i<5000;i++){
  struct input_dev a={.state=(i>>2)&1},b=a;
  struct pm8941_pwrkey x={.code=116,.data=&data,.input=&a,.sw_debounce_time_us=(i%3)?15625:0,.sw_debounce_end_time=100000,.last_status=(i>>1)&1},y=x;y.input=&b;
  clock_us=(i%4==0)?99000:120000;reg_value=i%8;reg_error=(i%7==0)?-5:0;
  int r1=baseline_irq(1,&x);seen=0;int r2=diag_irq(1,&y);
  if(r1!=r2||memcmp(&a,&b,sizeof(a))||x.last_status!=y.last_status||x.sw_debounce_end_time!=y.sw_debounce_end_time||seen!=1)abort();
  int expected=(x.sw_debounce_time_us&&clock_us<100000)?1:reg_error;
  if(outcome_seen!=expected)abort();
  if(expected==0&&synthetic_seen!=(!(i>>1&1)&&!(reg_value&1)))abort();
  checks++;
 }
 printf("PWRKEY_DIAG_EQUIVALENCE_PASS scenarios=%u debounce_errors_short_press_and_stale_input_state\n",checks);return 0;
}
'''
 (w/'irq.c').write_text(pre+base+'\n'+diag+'\n'+main)
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Wno-unused-parameter','-Werror','-fsanitize=address,undefined','-g',str(w/'irq.c'),'-o',str(w/'irq')],check=True)
 subprocess.run([str(w/'irq')],check=True)
 subprocess.run(['cc','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',str(tests/'native/tests/test_dualux_logic.c'),str(p/'diag-switcher/native/dualux_logic.c'),'-o',str(w/'logic'),'-lm'],check=True)
 subprocess.run([str(w/'logic')],check=True)
print('WAKE_DIAGNOSTICS_HOST_PASS')
