#!/usr/bin/env python3
"""A6L venus "prod5" = prod4 + quiet, NOM-capped clock scaling (pm_helpers.c only).
Round b10 decode throughput: venus_pm_load_scale() runs for EVERY queued bitstream buffer (upstream behaviour), and the
hfi3e bring-up traces in core_clks_set_rate()/load_scale_v1()/load_scale_bw() printed 9 KERN_WARNING lines per frame.
The ROM cmdline has loglevel=6 (warnings reach the consoles: ttyMSM0 115200 and the kept a6lfb boot console) and the
stage kits ran a /dev/kmsg logger with fdatasync per record -> per-frame console/IO cost on the decoder's QBUF path,
plus dmesg spam during every recording/playback.
 - the traces are now behind venus_core.a6l_pm_trace (default 0, KERN_INFO when on); vcodec_control_v3 too;
 - the clock choice is logged once per change (KERN_INFO): "A6L venus: core clock <Hz> (load <MB/s>)";
 - the rate is capped at venus_core.a6l_max_freq (default 404 MHz): the DT CX vote is NOM (required-opps), and the
   441.6/518.4 MHz rows (load > 432000 MB/s, e.g. 1080p60 encode) need TURBO. Table rows used: 133.33/269.33/320/404 MHz.
usage: apply_prod5.py <venus dir copy (prod4 applied)>"""
import sys, re, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

p = d / 'pm_helpers.c'; s = p.read_text()
s, n = re.subn(r'(\t+)pr_warn\("A6L hfi3e (core_clks_set_rate|load_scale_bw|load_scale_v1|vcodec_control_v3)',
               r'\1if (a6l_pm_trace)\n\1\tpr_info("A6L hfi3e \2', s)
assert n == 11, n
p.write_text(s)

sub('pm_helpers.c', 'module_param(a6l_clk_init, bool, 0644);\n',
    'module_param(a6l_clk_init, bool, 0644);\n'
    '/* A6L prod5 */\n'
    'static bool a6l_pm_trace;\nmodule_param(a6l_pm_trace, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_pm_trace, "A6L: trace every clock/bandwidth vote (per queued buffer)");\n'
    'static unsigned long a6l_max_freq = 404000000;\nmodule_param(a6l_max_freq, ulong, 0644);\n'
    'MODULE_PARM_DESC(a6l_max_freq, "A6L: highest core clock (Hz) load scaling may pick; 404 MHz = CX NOM vote");\n'
    'static unsigned long a6l_last_freq;\n')

sub('pm_helpers.c', '''set_freq:

	if (a6l_pm_trace)
		pr_info("A6L hfi3e load_scale_v1:''', '''set_freq:

	/* A6L prod5: the DT votes CX NOM for Venus; rows above a6l_max_freq would need TURBO */
	if (a6l_max_freq && freq > a6l_max_freq) {
		for (i = 0; i < num_rows; i++) {
			if (table[i].freq <= a6l_max_freq) {
				freq = table[i].freq;
				break;
			}
		}
	}
	if (freq != a6l_last_freq) {
		dev_info(dev, "A6L venus: core clock %lu Hz (load %u MB/s)\\n", freq, mbs_per_sec);
		a6l_last_freq = freq;
	}

	if (a6l_pm_trace)
		pr_info("A6L hfi3e load_scale_v1:''')
print('prod5 applied')
