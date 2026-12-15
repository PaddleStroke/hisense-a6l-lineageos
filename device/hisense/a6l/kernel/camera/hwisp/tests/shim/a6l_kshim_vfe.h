/* SPDX-License-Identifier: GPL-2.0 */
/* Host test shim: the parts of camss-vfe.h / camss.h that camss-vfe-4-8-isp.c touches. */
#ifndef A6L_KSHIM_VFE_H
#define A6L_KSHIM_VFE_H

enum { MSM_VFE_PAD_SINK, MSM_VFE_PAD_SRC };
enum vfe_line_id { VFE_LINE_RDI0, VFE_LINE_RDI1, VFE_LINE_RDI2, VFE_LINE_PIX };
struct v4l2_mbus_framefmt { u32 width, height, code; };
struct vfe_output { unsigned int sequence; };	/* frames completed in this stream (camss-vfe-gen1.c) */
struct vfe_line { struct v4l2_mbus_framefmt fmt[2]; struct vfe_output output; };
struct vfe_device;
struct vfe_hw_ops { void (*reg_update)(struct vfe_device *vfe, enum vfe_line_id line); };
struct vfe_subdev_resources { const struct vfe_hw_ops *hw_ops; };
struct camss { struct device *dev; };
struct vfe_device {
	struct camss *camss;
	u8 id;
	void *base;
	spinlock_t output_lock;
	int power_count;
	const struct vfe_subdev_resources *res;
	struct vfe_line line[4];
	struct vfe48_isp a6l_isp;
};

#endif
