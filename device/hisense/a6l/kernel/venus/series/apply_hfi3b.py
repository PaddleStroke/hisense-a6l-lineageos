#!/usr/bin/env python3
"""A6L hfi3b: apply the HFI 3xx capability fallback + diagnostics to a COPY of drivers/media/platform/qcom/venus.
usage: apply_hfi3b.py <venus dir copy>
Changes vs hfi3 (which printed nothing on the phone):
 - fill per capability TYPE (append missing types, replace max==0) instead of only when an entry has no caps at all;
   hypothesis: the SDM660 firmware sends CAPABILITY_SUPPORTED entries, but without usable FRAME_WIDTH/HEIGHT;
 - dev_info diagnostics: module tag, HFI version, enc/dec codec masks, codecs_count, hex dump of the SYS_INIT_DONE
   property payload, every caps entry before and after the fill;
 - venc_try_fmt_common logs (ratelimited) what it reads: caps entry found?, frame w/h min/max, result."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:60], s.count(old))
    p.write_text(s.replace(old, new))

FN = r'''
/* A6L hfi3b: SDM660 VIDEO.VE.4.4 (HFI 3xx) leaves FRAME_WIDTH/HEIGHT at 0 -> every format clamps to 0x0. */
static void hfi3_dump_caps(struct venus_core *core, const char *when)
{
	unsigned int i, k;

	dev_info(core->dev, "A6L hfi3b %s: hfi_version=%d enc_codecs=%#lx dec_codecs=%#lx codecs_count=%u max_sessions=%u\n",
		 when, core->res->hfi_version, core->enc_codecs, core->dec_codecs, core->codecs_count,
		 core->max_sessions_supported);
	for (i = 0; i < core->codecs_count && i < MAX_CODEC_NUM; i++) {
		const struct hfi_plat_caps *c = &core->caps[i];

		dev_info(core->dev, "A6L hfi3b %s: [%u] codec %#x %s num_caps %u num_pl %u num_fmts %u dyn %d\n",
			 when, i, c->codec, c->domain == VIDC_SESSION_TYPE_ENC ? "enc" : "dec",
			 c->num_caps, c->num_pl, c->num_fmts, c->cap_bufs_mode_dynamic);
		for (k = 0; k < c->num_caps && k < MAX_CAP_ENTRIES; k++)
			dev_info(core->dev, "A6L hfi3b %s:     cap type %#x min %u max %u step %u\n", when,
				 c->caps[k].capability_type, c->caps[k].min, c->caps[k].max, c->caps[k].step_size);
		for (k = 0; k < c->num_fmts && k < MAX_FMT_ENTRIES; k++)
			dev_info(core->dev, "A6L hfi3b %s:     fmt buf %#x fmt %#x\n", when,
				 c->fmts[k].buftype, c->fmts[k].fmt);
	}
}

static void hfi3_fill_missing_caps(struct venus_core *core)
{
	const struct hfi_plat_caps *def;
	unsigned int n = 0, i, j, k, m;

	if (!hfi_plat_v4.capabilities)
		return;
	def = hfi_plat_v4.capabilities(core, &n);
	if (!def || !n)
		return;

	if (!core->codecs_count) {
		if (n > MAX_CODEC_NUM)
			n = MAX_CODEC_NUM;
		memcpy(core->caps, def, sizeof(*def) * n);
		core->enc_codecs = 0;
		core->dec_codecs = 0;
		for (i = 0; i < n; i++) {
			if (def[i].domain == VIDC_SESSION_TYPE_ENC)
				core->enc_codecs |= def[i].codec;
			else
				core->dec_codecs |= def[i].codec;
		}
		core->codecs_count = n;
		dev_warn(core->dev, "A6L hfi3b: no codecs reported, using %u default entries\n", n);
	}

	for (i = 0; i < core->codecs_count && i < MAX_CODEC_NUM; i++) {
		struct hfi_plat_caps *cap = &core->caps[i];
		const struct hfi_plat_caps *dc = NULL;
		unsigned int added = 0, fixed = 0;

		for (j = 0; j < n; j++)
			if (def[j].codec == cap->codec && def[j].domain == cap->domain) {
				dc = &def[j];
				break;
			}
		if (!dc) {
			/* codec unknown to the v4 table (e.g. MPEG4/H263 enc): borrow H.264 of the same domain */
			for (j = 0; j < n; j++)
				if (def[j].codec == HFI_VIDEO_CODEC_H264 && def[j].domain == cap->domain) {
					dc = &def[j];
					break;
				}
		}
		if (!dc)
			continue;

		for (k = 0; k < dc->num_caps; k++) {
			struct hfi_capability v = dc->caps[k];

			if (v.capability_type == HFI_CAPABILITY_MBS_PER_SECOND && core->res->max_load &&
			    v.max > core->res->max_load)
				v.max = core->res->max_load;
			for (m = 0; m < cap->num_caps; m++)
				if (cap->caps[m].capability_type == v.capability_type)
					break;
			if (m < cap->num_caps) {
				if (!cap->caps[m].max) {
					cap->caps[m] = v;
					fixed++;
				}
			} else if (cap->num_caps < MAX_CAP_ENTRIES) {
				cap->caps[cap->num_caps++] = v;
				added++;
			}
		}
		if (!cap->num_pl) {
			memcpy(cap->pl, dc->pl, sizeof(cap->pl));
			cap->num_pl = dc->num_pl;
		}
		if (!cap->num_fmts) {
			memcpy(cap->fmts, dc->fmts, sizeof(cap->fmts));
			cap->num_fmts = dc->num_fmts;
		}
		if (!cap->cap_bufs_mode_dynamic && dc->cap_bufs_mode_dynamic)
			cap->cap_bufs_mode_dynamic = true;
		dev_info(core->dev, "A6L hfi3b: codec %#x %s: %u caps added, %u fixed (defaults of codec %#x)\n",
			 cap->codec, cap->domain == VIDC_SESSION_TYPE_ENC ? "enc" : "dec", added, fixed, dc->codec);
	}
}

'''
sub('hfi_parser.c', 'u32 hfi_parser(struct venus_core *core, struct venus_inst *inst, void *buf,\n',
    FN + 'u32 hfi_parser(struct venus_core *core, struct venus_inst *inst, void *buf,\n')
sub('hfi_parser.c', '\tret = hfi_platform_parser(core, inst);\n\tif (!ret)\n\t\treturn HFI_ERR_NONE;\n',
    '\tdev_info(core->dev, "A6L hfi3b: hfi_parser inst=%p hfi_version=%d size=%u\\n", inst,\n'
    '\t\t core->res->hfi_version, size);\n'
    '\tif (!inst)\n'
    '\t\tprint_hex_dump(KERN_INFO, "A6L hfi3b sysinit: ", DUMP_PREFIX_OFFSET, 16, 4, buf,\n'
    '\t\t\t       min_t(u32, size, 1024), false);\n\n'
    '\tret = hfi_platform_parser(core, inst);\n\tif (!ret)\n\t\treturn HFI_ERR_NONE;\n')
sub('hfi_parser.c', '\tparser_fini(inst, codecs, domain);\n\n',
    '\tparser_fini(inst, codecs, domain);\n\n'
    '\tif (!inst && core->res->hfi_version == HFI_VERSION_3XX) {\n'
    '\t\thfi3_dump_caps(core, "before");\n'
    '\t\thfi3_fill_missing_caps(core);\n'
    '\t\thfi3_dump_caps(core, "after");\n'
    '\t}\n\n')
# early error returns inside the loop: log them (they would skip the fill)
sub('hfi_parser.c', '\t\tif (ret < 0)\n\t\t\treturn HFI_ERR_SYS_INSUFFICIENT_RESOURCES;\n\n\t\twords += ret / sizeof(u32);',
    '\t\tif (ret < 0) {\n\t\t\tdev_err(core->dev, "A6L hfi3b: property %#x parse error %d\\n", *words, ret);\n'
    '\t\t\treturn HFI_ERR_SYS_INSUFFICIENT_RESOURCES;\n\t\t}\n\n\t\twords += ret / sizeof(u32);')
# venc: what try_fmt reads
sub('venc.c', '\tpixmp->width = clamp(pixmp->width, frame_width_min(inst),\n',
    '\tdev_info_ratelimited(inst->core->dev,\n'
    '\t\t"A6L hfi3b venc try_fmt type %u fmt %.4s req %ux%u caps %s codec %#x: w %u..%u h %u..%u\\n",\n'
    '\t\tf->type, (char *)&pixmp->pixelformat, pixmp->width, pixmp->height,\n'
    '\t\tvenus_caps_by_codec(inst->core, inst->hfi_codec, inst->session_type) ? "found" : "MISSING",\n'
    '\t\tinst->hfi_codec, frame_width_min(inst), frame_width_max(inst),\n'
    '\t\tframe_height_min(inst), frame_height_max(inst));\n'
    '\tpixmp->width = clamp(pixmp->width, frame_width_min(inst),\n')
print('hfi3b applied')
