/* SPDX-License-Identifier: GPL-2.0-only */
/* Called only from existing powered A5xx init/IRQ MMIO contexts. */
static void a6l_restore_a5xx(struct msm_gpu *gpu, unsigned int point,
			   const char *stage, int ret)
{
	struct a5xx_gpu *a5xx = to_a5xx_gpu(to_adreno_gpu(gpu));
	struct msm_ringbuffer *ring = gpu->rb[0];
	struct msm_ringbuffer *active_ring;
	u32 rptr, wptr, base_lo, base_hi, cntl, me, head[9], around[8];
	u64 ticket = msm_a6l_restore_take(gpu, point);
	unsigned int i, count;
	if (!ticket)
		return;
	if (!ring || !ring->start || !ring->end || !ring->memptrs ||
	    ring->end - ring->start != MSM_GPU_RINGBUFFER_SZ / sizeof(u32)) {
		pr_info("A6L_GPU_RESTORE epoch=%u stage=%s invalid-ring ret=%d\n",
			(u32)(ticket >> 32), stage, ret);
		return;
	}
	count = MSM_GPU_RINGBUFFER_SZ / sizeof(u32);
	/* Six normal CP registers, no special register window or polling. */
	rptr = gpu_read(gpu, REG_A5XX_CP_RB_RPTR);
	wptr = gpu_read(gpu, REG_A5XX_CP_RB_WPTR);
	base_lo = gpu_read(gpu, REG_A5XX_CP_RB_BASE);
	base_hi = gpu_read(gpu, REG_A5XX_CP_RB_BASE + 1);
	cntl = gpu_read(gpu, REG_A5XX_CP_RB_CNTL);
	me = gpu_read(gpu, REG_A5XX_CP_PFP_ME_CNTL);
	for (i = 0; i < ARRAY_SIZE(head); i++)
		head[i] = READ_ONCE(ring->start[i]);
	for (i = 0; i < ARRAY_SIZE(around); i++)
		around[i] = READ_ONCE(ring->start[(rptr - 4 + i) & (count - 1)]);
	active_ring = READ_ONCE(a5xx->cur_ring);
	pr_info("A6L_GPU_RESTORE epoch=%u point=%u sample=%u stage=%s ret=%d hw_rptr=%x hw_wptr=%x base=%08x%08x cntl=%08x me=%08x iova=%llx cur=%td next=%td shadow=%x whereami=%d current_ring=%d preempt=%d\n",
		(u32)(ticket >> 32), point, (u32)ticket, stage, ret,
		rptr, wptr, base_hi, base_lo, cntl, me, ring->iova,
		READ_ONCE(ring->cur) - ring->start,
		READ_ONCE(ring->next) - ring->start,
		READ_ONCE(ring->memptrs->rptr), READ_ONCE(a5xx->has_whereami),
		active_ring ? active_ring->id : -1, atomic_read(&a5xx->preempt_state));
	pr_info("A6L_GPU_RESTORE epoch=%u point=%u sample=%u head0=%08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
		(u32)(ticket >> 32), point, (u32)ticket,
		head[0], head[1], head[2], head[3], head[4], head[5], head[6], head[7], head[8]);
	pr_info("A6L_GPU_RESTORE epoch=%u point=%u sample=%u around_rptr=%x %08x %08x %08x %08x %08x %08x %08x %08x\n",
		(u32)(ticket >> 32), point, (u32)ticket, (rptr - 4) & (count - 1),
		around[0], around[1], around[2], around[3], around[4], around[5], around[6], around[7]);
}
