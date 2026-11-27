#!/usr/bin/env python3
"""QEMU tests of the MPM probe ordering and of the MPM driver change (27 Nov 2026). WSL, user a6l. Nothing touches the phone.

The QEMU "virt" machine gets the same device-tree SHAPE as a6l-psci-osi-domains.dtso + a6l-mpm-system-sleep.dtso: an
MPM node (driver irq-qcom-mpm), an APCS mailbox, the RPM message RAM, an SPMI arbiter whose interrupt goes through MPM
pin 87, a TLMM (pinctrl-sdm660, optionally with wakeup-parent) and a hall gpio-keys on gpio 75. The Qualcomm blocks sit
on a no-map RAM area (registers read as written, 0 at start), so their drivers probe without the hardware.

Limits of the emulation: no RPM, no real SPMI bus, and QEMU's PSCI has no OS-initiated mode (SET_SUSPEND_MODE fails), so
the PSCI power-domain driver can never finish its probe here. QEMU also deletes and recreates /psci in any DTB it is
given, so the PSCI domain nodes of the failing shapes sit in a second "arm,psci-1.0" node, in the phone's child order.

  module          FAILS. Installed kernel 884deae2, MPM = parent power domain of the PSCI system domain (upstream shape),
                  irq-qcom-mpm.ko loaded 5 s after init: the v16-combined boot of 26 Nov. The PSCI domain probe defers
                  (-517), its clean-up frees domains still referenced (kobject_put warning), the boot hangs.
  builtin-parent  FAILS the same way with the relinked kernel (driver built in): building the driver in is not enough.
  builtin         The v17 shape: relinked kernel (CONFIG_QCOM_MPM=y + a6l-mpm-system-pd-consumer.patch), MPM = CONSUMER
                  of the system domain. The PSCI system domain is replaced by a stand-in domain (a6l_test_pd.ko,
                  loaded by init), then a test suspend (pm_test=platform, freeze) must hand the vMPM to the
                  "RPM" once (a6l_power_offs 0 -> 1) and resume.
  builtin-wakeup  the same + wakeup-parent on the TLMM (the follow-up step).
"""
from pathlib import Path
import gzip, hashlib, json, os, re, shutil, subprocess, sys, tempfile

p = Path(__file__).resolve().parent; w = Path('/home/a6l/sleep-wake-20261124'); q = w / 'qemu-mpm'; q.mkdir(exist_ok=True)
# logs and the result file (read by the image build) go to the session directory, not into the source tree
o = Path(os.environ.get('A6L_MPM_TEST_OUT', p.parents[5] / 'firmware/extracted/sleep-wake-20261124')); o.mkdir(parents=True, exist_ok=True)
sha = lambda f: hashlib.sha256(Path(f).read_bytes()).hexdigest()
LLVM = '/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin/'
OBJ = '/home/a6l/idn-vma-20261014/out'              # same export CRCs as the relinked kernel (vmlinux.symvers identical)
cc = '/home/a6l/ndk/android-ndk-r27c/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android35-clang'
subprocess.run([cc, '-static', '-O2', '-Wall', '-Wextra', '-Werror', str(p / 'qemu-mpm-init.c'), '-o', str(q / 'init')], check=True)
t = Path(tempfile.mkdtemp()); shutil.copy(p / 'a6l_test_pd.c', t); (t / 'Kbuild').write_text('obj-m := a6l_test_pd.o\n')
r = subprocess.run(['make', '-C', OBJ, 'M=' + str(t), 'ARCH=arm64', 'LLVM=' + LLVM, 'W=1', 'modules'], capture_output=True, text=True)
assert r.returncode == 0 and 'warning' not in (r.stdout + r.stderr).lower(), (r.stdout + r.stderr)[-2000:]
shutil.copy(t / 'a6l_test_pd.ko', q / 'a6l_test_pd.ko'); shutil.rmtree(t)
MACHINE = ['qemu-system-aarch64', '-machine', 'virt,gic-version=3', '-cpu', 'cortex-a72', '-smp', '8', '-m', '1024', '-nographic',
           '-no-reboot', '-nic', 'none']
subprocess.run(MACHINE[:2] + ['virt,gic-version=3,dumpdtb=' + str(q / 'virt.dtb')] + MACHINE[3:], check=True, capture_output=True)
base = subprocess.run(['dtc', '-q', '-I', 'dtb', '-O', 'dts', str(q / 'virt.dtb')], check=True, capture_output=True, text=True).stdout
gic = re.search(r'^\t(intc@[0-9a-f]+) \{', base, re.M).group(1)
cpus = re.findall(r'^\t\t(cpu@[0-9a-f]+) \{', base, re.M); assert len(cpus) == 8, cpus

COMMON = '''
/ {
	reserved-memory { #address-cells = <2>; #size-cells = <2>; ranges;
		fake@7c000000 { reg = <0x0 0x7c000000 0x0 0x04000000>; no-map; }; };
	apcs: mailbox@7c000000 { compatible = "qcom,sdm660-apcs-hmss-global", "qcom,msm8994-apcs-kpss-global";
		reg = <0x0 0x7c000000 0x0 0x1000>; #mbox-cells = <1>; };
	sram@7c010000 { compatible = "qcom,rpm-msg-ram"; reg = <0x0 0x7c010000 0x0 0x7000>;
		#address-cells = <1>; #size-cells = <1>; ranges = <0 0x0 0x7c010000 0x7000>;
		apss_mpm: sram@1b8 { reg = <0x1b8 0x48>; }; };
	mpm: interrupt-controller-mpm { compatible = "qcom,mpm"; qcom,rpm-msg-ram = <&apss_mpm>;
		interrupt-parent = <&{/GIC}>; interrupts = <0 171 1>; mboxes = <&apcs 1>; interrupt-controller;
		#interrupt-cells = <2>; MPMPD qcom,mpm-pin-count = <96>; qcom,mpm-pin-map = <87 100>; };
	spmi@7ce00000 { compatible = "qcom,spmi-pmic-arb";
		reg = <0x0 0x7ce00000 0x0 0x1000>, <0x0 0x7d200000 0x0 0x1000000>, <0x0 0x7e200000 0x0 0x1000000>,
		      <0x0 0x7cf00000 0x0 0x220000>, <0x0 0x7ce10000 0x0 0x3000>;
		reg-names = "core", "chnls", "obsrvr", "intr", "cnfg";
		interrupts-extended = <&mpm 87 4>; interrupt-names = "periph_irq"; qcom,ee = <0>; qcom,channel = <0>;
		#address-cells = <2>; #size-cells = <0>; interrupt-controller; #interrupt-cells = <4>; };
	tlmm: pinctrl@7c100000 { compatible = "qcom,sdm660-pinctrl";
		reg = <0x0 0x7c100000 0x0 0x400000>, <0x0 0x7c500000 0x0 0x400000>, <0x0 0x7c900000 0x0 0x400000>;
		reg-names = "south", "center", "north"; interrupts = <0 208 4>; gpio-controller; gpio-ranges = <&tlmm 0 0 114>;
		#gpio-cells = <2>; interrupt-controller; #interrupt-cells = <2>; gpio-reserved-ranges = <8 4>;WAKEUP };
	hall-sensor { compatible = "gpio-keys"; label = "hall";
		event-hall { label = "Hall Effect Sensor"; gpios = <&tlmm 75 1>; linux,input-type = <5>; linux,code = <0>;
			wakeup-source; debounce-interval = <15>; }; };
	side-keys { compatible = "gpio-keys"; label = "side keys";      /* gpio 20 has no MPM pin: the hierarchy ends at the TLMM */
		key-a { label = "key on a GPIO without MPM pin"; gpios = <&tlmm 20 1>; linux,code = <115>; debounce-interval = <15>; }; };
};
'''
# upstream shape: MPM = power-domain provider, parent of the PSCI system domain. Child order as on the phone (overlay-added
# nodes come first): system, cluster-pwr, cluster-perf, cpu7 .. cpu0. Retention-type CPU state: for a power-down state the
# kernel disables the GIC CPU interface first and QEMU's CPU_SUSPEND (a WFI) then never wakes the vCPU.
PARENT = '''
/ { psci-a6l { compatible = "arm,psci-1.0"; method = "hvc";
	system_pd: power-domain-system { #power-domain-cells = <0>; power-domains = <&mpm>; domain-idle-states = <&system_pc>; };
	pwr_pd: power-domain-cluster-pwr { #power-domain-cells = <0>; power-domains = <&system_pd>; domain-idle-states = <&pwr_pc>; };
	perf_pd: power-domain-cluster-perf { #power-domain-cells = <0>; power-domains = <&system_pd>; domain-idle-states = <&perf_pc>; };
	CPUPDS
}; };
&{/cpus} {
	idle-states { entry-method = "psci";
		cpu_pc: cpu-sleep-0-1 { compatible = "arm,idle-state"; idle-state-name = "pc"; arm,psci-suspend-param = <0x00000003>;
			entry-latency-us = <100>; exit-latency-us = <200>; min-residency-us = <1000>; }; };
	domain-idle-states {
		pwr_pc: cluster-sleep-pwr-pc { compatible = "domain-idle-state"; arm,psci-suspend-param = <0x01010043>;
			entry-latency-us = <500>; exit-latency-us = <1000>; min-residency-us = <5000>; };
		perf_pc: cluster-sleep-perf-pc { compatible = "domain-idle-state"; arm,psci-suspend-param = <0x01010043>;
			entry-latency-us = <500>; exit-latency-us = <1000>; min-residency-us = <5000>; };
		system_pc: system-sleep-pc { compatible = "domain-idle-state"; arm,psci-suspend-param = <0x02010343>;
			entry-latency-us = <2000>; exit-latency-us = <4506>; min-residency-us = <3600000000>; }; };
};
'''
# v17 shape: MPM = consumer of the system domain; the domain itself is the stand-in (a6l_test_pd.ko)
CONSUMER = '''
/ { system_pd: a6l-test-system-pd { compatible = "a6l,test-pd"; #power-domain-cells = <0>; }; };
'''


def dts(wakeup_parent, consumer):
    s = base + COMMON.replace('/GIC', '/' + gic).replace('WAKEUP', ' wakeup-parent = <&mpm>;' if wakeup_parent else '')
    s = s.replace('MPMPD', 'power-domains = <&system_pd>;' if consumer else '#power-domain-cells = <0>;')
    if consumer:
        return s + CONSUMER
    s += PARENT.replace('CPUPDS', '\n\t'.join('cpu_pd%d: power-domain-cpu%d { #power-domain-cells = <0>; power-domains = <&%s>; };'
                                               % (i, i, 'pwr_pd' if i < 4 else 'perf_pd') for i in range(7, -1, -1)))
    for i, c in enumerate(cpus):
        s += '&{/cpus/%s} { power-domains = <&cpu_pd%d>; power-domain-names = "psci"; cpu-idle-states = <&cpu_pc>; };\n' % (c, i)
    return s


gen = next(x for x in (Path(OBJ) / 'usr/gen_init_cpio', Path('/home/a6l/kernel/out-a6l-phone-v67/usr/gen_init_cpio')) if x.exists())
ko = w / 'modules-v16/irq-qcom-mpm.ko'
(q / 'cpio.list').write_text('\n'.join(['dir /dev 0755 0 0', 'nod /dev/console 0600 0 0 c 5 1', 'dir /proc 0755 0 0', 'dir /sys 0755 0 0',
                                        'file /init %s 0755 0 0' % (q / 'init'), 'file /a6l_test_pd.ko %s 0644 0 0' % (q / 'a6l_test_pd.ko')]
                                       + (['file /irq-qcom-mpm.ko %s 0644 0 0' % ko] if ko.exists() else [])) + '\n')
(q / 'initrd.gz').write_bytes(gzip.compress(subprocess.check_output([str(gen), str(q / 'cpio.list')]), mtime=0))
NEW = str(w / 'kernel-mpm/result/Image'); NEW8 = sha(NEW)[:8]
CASES = {'module': dict(image=OBJ + '/arch/arm64/boot/Image', sha='884deae2', wakeup=False, consumer=False, extra='a6l_insmod=1', expect_fail=True),
         'builtin-parent': dict(image=NEW, sha=NEW8, wakeup=False, consumer=False, extra='', expect_fail=True),
         'builtin': dict(image=NEW, sha=NEW8, wakeup=False, consumer=True, extra='a6l_testpd=1 a6l_pmtest=1', expect_fail=False),
         'builtin-wakeup': dict(image=NEW, sha=NEW8, wakeup=True, consumer=True, extra='a6l_testpd=1 a6l_pmtest=1', expect_fail=False)}
KEY = re.compile(r'MPMTEST_(START|INSMOD|WRITE|DONE|VALUE)|A6L_MPM|A6L_TESTPD|qcom_mpm|mpm|CPUidle PSCI|PM domain|spmi|pmic_arb|sdm660-pinctrl|pinctrl@|'
                 r'gpio-keys|hall|deferred|supplier|Oops|Kernel panic|WARNING|BUG|Unable to handle|PM: suspend|input:|kobject', re.I)
out = {}
for name in sys.argv[1:] or ('builtin', 'builtin-wakeup'):
    c = CASES[name]; assert sha(c['image']).startswith(c['sha'])
    (q / (name + '.dts')).write_text(dts(c['wakeup'], c['consumer']))
    subprocess.run(['dtc', '-q', '-I', 'dts', '-O', 'dtb', '-o', str(q / (name + '.dtb')), str(q / (name + '.dts'))], check=True)
    cmd = MACHINE + ['-dtb', str(q / (name + '.dtb')), '-kernel', c['image'], '-initrd', str(q / 'initrd.gz'), '-append',
                     'console=ttyAMA0 rdinit=/init ignore_loglevel clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=-1 ' + c['extra']]
    log = o / ('qemu-mpm-%s.log' % name)
    with log.open('w') as f:
        try:
            rc = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, timeout=150).returncode
        except subprocess.TimeoutExpired:
            rc = 'timeout'
    text = log.read_text(errors='replace')
    val = dict(re.findall(r'MPMTEST_VALUE (\S+) = (\S+)', text))
    bad = [x for x in ('Oops', 'Kernel panic', 'WARNING:', 'BUG:', 'Unable to handle', 'is not initialized, yet kobject_put') if x in text]
    res = dict(exit=rc, done='MPMTEST_DONE' in text, image=c['sha'], kernel_errors=bad, values=val, expected_to_fail=c['expect_fail'])
    if not c['expect_fail']:
        res['passed'] = (rc == 0 and res['done'] and not bad and 'A6L_MPM: 96 pins' in text and 'notified by its power domain' in text
                         and 'PMIC arbiter version' in text and val.get('power_offs_before') == '0' and val.get('power_offs_after') == '1'
                         and val.get('suspend_success') == '1' and val.get('suspend_fail') == '0' and val.get('deferred_after') == '0'
                         and 'input: hall as' in text and 'input: side keys as' in text)
    out[name] = res
    print('=' * 30, name, res)
    for line in text.splitlines():
        if KEY.search(line): print(line[:210])
j = o / 'qemu-mpm-test.json'; allr = json.loads(j.read_text()) if j.exists() else {}
allr.update(out); j.write_text(json.dumps(allr, indent=2) + '\n')          # cases not run this time keep their last result
assert all(r.get('passed', True) for r in out.values()), 'a case that must pass failed'
