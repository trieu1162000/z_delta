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
 * blk_alloc_disk() took (queue_limits *, int) in the 6.9..6.18 range.
 * The wrapper keeps the call sites version-independent for the kernels
 * named in the paper kit.
 */
static inline struct gendisk *zd_blk_alloc_disk(struct queue_limits *lim,
						int node)
{
	return blk_alloc_disk(lim, node);
}

#endif /* _ZDELTA_COMPAT_H */
