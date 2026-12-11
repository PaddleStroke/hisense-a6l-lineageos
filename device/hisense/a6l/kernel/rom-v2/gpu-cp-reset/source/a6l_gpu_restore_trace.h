/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef A6L_GPU_RESTORE_TRACE_H
#define A6L_GPU_RESTORE_TRACE_H
#include <linux/types.h>
struct msm_gpu;
enum a6l_restore_point {
	A6L_RESET_BEFORE, A6L_RESET_AFTER, A6L_RB_READY,
	A6L_ME_BEFORE, A6L_ME_WORDS, A6L_ME_FLUSH, A6L_ME_RESULT,
	A6L_IRQ_FAULT, A6L_RESTORE_POINTS
};
void msm_a6l_restore_begin(struct msm_gpu *gpu, bool a512);
void msm_a6l_restore_event(struct msm_gpu *gpu, const char *stage, int ret);
bool msm_a6l_restore_submit(struct msm_gpu *gpu);
u64 msm_a6l_restore_take(struct msm_gpu *gpu, unsigned int point);
#endif
