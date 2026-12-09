/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _ZDELTA_COMPAT_H
#define _ZDELTA_COMPAT_H

#include <linux/version.h>
#include <linux/ptrace.h>

/*
 * try_to_unmap_one(struct folio *folio, struct vm_area_struct *vma,
 *                  unsigned long address, void *arg)
 * is static, but its address is installed in rmap_walk_control, so a
 * kprobe can resolve it from kallsyms on supported kernels.
 */
#if defined(CONFIG_X86_64)
static inline unsigned long zd_arg0(struct pt_regs *regs)
{
	return regs->di;
}
static inline unsigned long zd_arg1(struct pt_regs *regs)
{
	return regs->si;
}
static inline unsigned long zd_arg2(struct pt_regs *regs)
{
	return regs->dx;
}
#elif defined(CONFIG_ARM64)
static inline unsigned long zd_arg0(struct pt_regs *regs)
{
	return regs->regs[0];
}
static inline unsigned long zd_arg1(struct pt_regs *regs)
{
	return regs->regs[1];
}
static inline unsigned long zd_arg2(struct pt_regs *regs)
{
	return regs->regs[2];
}
#else
#error "z_delta: unsupported architecture for kprobe argument extraction"
#endif

/*
 * blk_alloc_disk() changed shape in the 6.6..6.18 range.  Keep the call
 * site version-independent for Raspberry Pi OS 6.6/6.12 and CloudLab
 * Ubuntu kernels.
 */
static inline struct gendisk *zd_compat_alloc_disk(struct queue_limits *lim,
						   int node)
{
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 9, 0)
	struct gendisk *disk = blk_alloc_disk(node);

	if (!disk)
		return ERR_PTR(-ENOMEM);
	blk_queue_logical_block_size(disk->queue, lim->logical_block_size);
	blk_queue_physical_block_size(disk->queue, lim->physical_block_size);
	blk_queue_io_min(disk->queue, lim->io_min);
	blk_queue_flag_set(QUEUE_FLAG_SYNCHRONOUS, disk->queue);
	blk_queue_flag_set(QUEUE_FLAG_NOWAIT, disk->queue);
	return disk;
#elif LINUX_VERSION_CODE < KERNEL_VERSION(6, 11, 0)
	struct gendisk *disk = blk_alloc_disk(lim, node);

	if (!IS_ERR(disk)) {
		blk_queue_flag_set(QUEUE_FLAG_SYNCHRONOUS, disk->queue);
		blk_queue_flag_set(QUEUE_FLAG_NOWAIT, disk->queue);
	}
	return disk;
#else
	return blk_alloc_disk(lim, node);
#endif
}

#endif /* _ZDELTA_COMPAT_H */
