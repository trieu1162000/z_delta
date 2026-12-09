// SPDX-License-Identifier: GPL-2.0-only
/*
 * z_delta: portable COW-lineage delta compression for compressed swap.
 *
 * A zero-patch companion swap block device.  The module observes fork
 * lineage through scheduler tracepoints, captures swap-out virtual
 * addresses with a kprobe on try_to_unmap_one(), snapshots template pages
 * into a private zsmalloc pool, and stores exact references, Zstd XOR
 * deltas, or normal Zstd pages in the same pool.
 */
#define pr_fmt(fmt) "zdelta: " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/blkdev.h>
#include <linux/bio.h>
#include <linux/vmalloc.h>
#include <linux/slab.h>
#include <linux/zsmalloc.h>
#include <linux/zstd.h>
#include <linux/xxhash.h>
#include <linux/kprobes.h>
#include <linux/tracepoint.h>
#include <linux/sched/mm.h>
#include <linux/sched/task.h>
#include <linux/pid.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/percpu.h>
#include <linux/hashtable.h>
#include <linux/rcupdate.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/pgtable.h>
#include <linux/binfmts.h>
#include <linux/highmem.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/build_bug.h>

#include "zdelta_compat.h"

#define ZD_NAME			"zdelta"
#define ZD_DISK_NAME		"zdelta0"
#define ZD_PAGE_SHIFT		12
#define ZD_PAGE_SIZE		PAGE_SIZE
#if PAGE_SIZE != 4096
#error "z_delta requires 4 KiB PAGE_SIZE"
#endif
#define ZD_SECTORS_PER_PAGE	(ZD_PAGE_SIZE >> 9)
#define ZD_MAX_ROOTS		64
#define ZD_TMPL_HASH_BITS	14
#define ZD_MM_HASH_BITS		12
#define ZD_HINT_BITS		13
#define ZD_HINT_SLOTS		(1U << ZD_HINT_BITS)
#define ZD_DEFAULT_MIB		128
#define ZD_DEFAULT_THETA	55
#define ZD_DEFAULT_CACHE	256

#define ZD_SLOT_NORMAL		0
#define ZD_SLOT_DELTA		1
#define ZD_SLOT_EXACT		2
#define ZD_SLOT_RAW		3

struct zd_slot {
	unsigned long handle;
	u32 tmpl;
	u16 clen;
	u8 flags;
};

struct zd_tmpl {
	struct hlist_node node;
	union {
		struct list_head lru;
		struct list_head free_link;
	};
	unsigned long va;
	unsigned long handle;
	u32 epoch;
	atomic_t refs;
	u16 clen;
	u16 root;
	u16 cache_pins;
	u8 state;
	struct page *cache_page;
};

static_assert(sizeof(struct zd_slot) == 16);
static_assert(sizeof(struct zd_tmpl) == 72);

struct zd_mm_entry {
	struct hlist_node node;
	struct mm_struct *mm;
	struct rcu_head rcu;
	u16 root;
	u32 epoch;
	u8 is_root;
	pid_t pid;
};

struct zd_root {
	struct mm_struct *mm;
	u16 id;
	u32 epoch;
	bool used;
	bool active;
	bool is_auto;
	unsigned int live_children;
	u32 parent_anon_mib;
};

struct zd_hint {
	struct folio *folio;
	unsigned long va;
	u16 root;
	u32 epoch;
	u8 from_root;
	u8 valid;
};

struct zd_cpu {
	struct mutex lock;
	zstd_cctx *cctx;
	zstd_dctx *dctx;
	void *cws;
	void *dws;
	size_t cws_size;
	size_t dws_size;
	size_t cbuf_size;
	u8 *cbuf;
	u8 *xbuf;
	u8 *tbuf;
	u8 *dbuf;
	u8 *tmpl_buf;
	u8 *tmpl_cbuf;
};

struct zd_stats {
	atomic64_t orig_bytes;
	atomic64_t compr_bytes;
	atomic64_t put_ns;
	atomic64_t get_ns;
	atomic64_t exact_pages;
	atomic64_t delta_pages;
	atomic64_t normal_pages;
	atomic64_t raw_pages;
	atomic64_t verify_mismatch;
	atomic64_t hints;
	atomic64_t tmpl_created;
	atomic64_t tmpl_compr_bytes;
	atomic64_t tmpl_cache_hits;
	atomic64_t tmpl_cache_misses;
	atomic64_t fallbacks;
	atomic64_t auto_promoted;
	atomic64_t roots_recycled;
	atomic64_t exec_pruned;
};

static struct zd_dev {
	struct gendisk *disk;
	struct zs_pool *pool;
	struct zd_slot *slots;
	u64 *slot_hashes;
	spinlock_t *slot_locks;
	unsigned long nr_slots;
	unsigned int disksize_mib;
} zd_dev;

static int zd_major;

static struct zd_stats zd_stats;
static struct zd_cpu __percpu *zd_cpus;
static zstd_parameters zd_params;
static size_t zd_zbound;
static unsigned int zd_theta_hi = ZD_DEFAULT_THETA;
static unsigned int zd_verify = 1;
static unsigned int zd_cache_pages = ZD_DEFAULT_CACHE;
static unsigned int zd_auto_track = 1;
static unsigned int zd_auto_min_children = 4;
static unsigned int zd_auto_min_anon_mib = 32;

static void zd_root_retire(u16 root, u32 epoch);
static DEFINE_HASHTABLE(zd_mm_ht, ZD_MM_HASH_BITS);
static DEFINE_SPINLOCK(zd_mm_lock);
static struct zd_root zd_roots[ZD_MAX_ROOTS];
static u32 zd_epoch;

static DEFINE_HASHTABLE(zd_tmpl_ht, ZD_TMPL_HASH_BITS);
static DEFINE_SPINLOCK(zd_tmpl_lock);
static struct zd_tmpl *zd_tmpls;
static unsigned int zd_tmpl_nr;
static unsigned int zd_tmpl_max = 65536;
static LIST_HEAD(zd_tmpl_free_list);
static atomic_t zd_tmpl_active = ATOMIC_INIT(0);
static DEFINE_SPINLOCK(zd_root_lock);

static struct zd_hint zd_hints[ZD_HINT_SLOTS];
static DEFINE_SPINLOCK(zd_hint_lock);

static struct page **zd_cache;
static unsigned int zd_cache_nr;
static LIST_HEAD(zd_cache_free);
static LIST_HEAD(zd_cache_lru);
static DEFINE_SPINLOCK(zd_cache_lock);

static struct kobject *zd_kobj;
static struct tracepoint *zd_tp_fork;
static struct tracepoint *zd_tp_exit;
static struct tracepoint *zd_tp_exec;
static struct kprobe zd_kp;
static bool zd_kprobe_ok;

module_param_named(disksize_mib, zd_dev.disksize_mib, uint, 0444);
MODULE_PARM_DESC(disksize_mib, "Block device capacity in MiB");
module_param_named(theta_hi, zd_theta_hi, uint, 0644);
MODULE_PARM_DESC(theta_hi, "Delta prefilter threshold (percent)");
module_param_named(verify, zd_verify, uint, 0644);
MODULE_PARM_DESC(verify, "Verify reconstructed pages with xxhash64");
module_param_named(cache_pages, zd_cache_pages, uint, 0444);
MODULE_PARM_DESC(cache_pages, "Uncompressed template LRU pages");
module_param_named(max_templates, zd_tmpl_max, uint, 0444);
MODULE_PARM_DESC(max_templates, "Maximum template snapshots (default 65536)");
module_param_named(auto_track, zd_auto_track, uint, 0644);
MODULE_PARM_DESC(auto_track, "Automatically promote fork-heavy or large COW parents");
module_param_named(auto_min_children, zd_auto_min_children, uint, 0644);
MODULE_PARM_DESC(auto_min_children, "Auto-promote after this many live children");
module_param_named(auto_min_anon_mib, zd_auto_min_anon_mib, uint, 0644);
MODULE_PARM_DESC(auto_min_anon_mib, "Auto-promote a parent with this much anon memory");

static inline unsigned int zd_hash64(u64 v, unsigned int bits)
{
	return (unsigned int)((v * 0x9E3779B97F4A7C15ULL) >> (64 - bits));
}

static inline unsigned int zd_mm_hash(const struct mm_struct *mm)
{
	return zd_hash64((unsigned long)mm, ZD_MM_HASH_BITS);
}

static inline unsigned int zd_tmpl_hash(u16 root, u32 epoch, unsigned long va)
{
	u64 key = ((u64)root << 48) ^ ((u64)epoch << 16) ^
		  (u64)(va >> ZD_PAGE_SHIFT);

	return zd_hash64(key, ZD_TMPL_HASH_BITS);
}

static inline unsigned int zd_hint_hash(const struct folio *folio)
{
	return zd_hash64((unsigned long)folio >> ZD_PAGE_SHIFT, ZD_HINT_BITS);
}

static struct zd_cpu *zd_cpu_get(void)
{
	return this_cpu_ptr(zd_cpus);
}

/* ------------------------------------------------------------------ */
/* Fork-lineage tracker                                               */
/* ------------------------------------------------------------------ */

static struct zd_mm_entry *zd_mm_lookup(const struct mm_struct *mm)
{
	struct zd_mm_entry *e;

	hash_for_each_possible_rcu(zd_mm_ht, e, node, zd_mm_hash(mm)) {
		if (e->mm == mm)
			return e;
	}
	return NULL;
}

static void zd_mm_free_rcu(struct rcu_head *rcu)
{
	struct zd_mm_entry *e = container_of(rcu, struct zd_mm_entry, rcu);

	mmdrop(e->mm);
	kfree(e);
}

static bool zd_mm_remove_exact(struct mm_struct *mm, u16 root, u32 epoch)
{
	struct zd_mm_entry *e;

	spin_lock(&zd_mm_lock);
	hash_for_each_possible(zd_mm_ht, e, node, zd_mm_hash(mm)) {
		if (e->mm == mm && e->root == root && e->epoch == epoch) {
			hash_del_rcu(&e->node);
			spin_unlock(&zd_mm_lock);
			call_rcu(&e->rcu, zd_mm_free_rcu);
			return true;
		}
	}
	spin_unlock(&zd_mm_lock);
	return false;
}

static void zd_mm_remove(const struct mm_struct *mm)
{
	struct zd_mm_entry *e;

	spin_lock(&zd_mm_lock);
	hash_for_each_possible(zd_mm_ht, e, node, zd_mm_hash(mm)) {
		if (e->mm == mm) {
			hash_del_rcu(&e->node);
			if (e->is_root)
				zd_root_retire(e->root, e->epoch);
			spin_unlock(&zd_mm_lock);
			call_rcu(&e->rcu, zd_mm_free_rcu);
			return;
		}
	}
	spin_unlock(&zd_mm_lock);
}

static bool zd_mm_remove_pid(pid_t pid)
{
	struct zd_mm_entry *e;
	int bkt;

	spin_lock(&zd_mm_lock);
	hash_for_each(zd_mm_ht, bkt, e, node) {
		if (e->pid != pid)
			continue;
		if (!e->is_root && e->root && e->root <= ZD_MAX_ROOTS) {
			struct zd_root *r = &zd_roots[e->root - 1];
			unsigned long flags;

			spin_lock_irqsave(&zd_root_lock, flags);
			if (r->used && r->epoch == e->epoch && r->live_children)
				r->live_children--;
			spin_unlock_irqrestore(&zd_root_lock, flags);
		}
		hash_del_rcu(&e->node);
		if (e->is_root)
			zd_root_retire(e->root, e->epoch);
		spin_unlock(&zd_mm_lock);
		call_rcu(&e->rcu, zd_mm_free_rcu);
		return true;
	}
	spin_unlock(&zd_mm_lock);
	return false;
}

static bool zd_mm_insert(struct mm_struct *mm, u16 root, u32 epoch,
			 bool is_root, pid_t pid)
{
	struct zd_mm_entry *e, *old;

	e = kzalloc(sizeof(*e), GFP_ATOMIC);
	if (!e)
		return false;
	e->mm = mm;
	e->root = root;
	e->epoch = epoch;
	e->is_root = is_root;
	e->pid = pid;
	mmgrab(mm);
	spin_lock(&zd_mm_lock);
	hash_for_each_possible(zd_mm_ht, old, node, zd_mm_hash(mm)) {
		if (old->mm == mm) {
			spin_unlock(&zd_mm_lock);
			mmdrop(mm);
			kfree(e);
			return false;
		}
	}
	hash_add_rcu(zd_mm_ht, &e->node, zd_mm_hash(mm));
	spin_unlock(&zd_mm_lock);
	return true;
}

static bool zd_root_active(u16 root)
{
	struct zd_root *r;

	if (!root || root > ZD_MAX_ROOTS)
		return false;
	r = &zd_roots[root - 1];
	return READ_ONCE(r->used) && READ_ONCE(r->active);
}

static struct zd_root *zd_root_alloc(struct mm_struct *mm, bool active,
				     bool is_auto)
{
	struct zd_root *r = NULL, *victim = NULL;
	struct mm_struct *old_mm = NULL;
	u16 old_id = 0;
	u32 old_epoch = 0;
	unsigned long flags;

	spin_lock_irqsave(&zd_root_lock, flags);
	for (int i = 0; i < ZD_MAX_ROOTS; i++) {
		if (!zd_roots[i].used) {
			r = &zd_roots[i];
			break;
		}
	}
	if (!r) {
		for (int i = 0; i < ZD_MAX_ROOTS; i++) {
			struct zd_root *cand = &zd_roots[i];

			if (!cand->used || cand->active || !cand->is_auto ||
			    cand->live_children)
				continue;
			if (!victim || cand->epoch < victim->epoch)
				victim = cand;
		}
		if (victim) {
			r = victim;
			old_mm = r->mm;
			old_id = r->id;
			old_epoch = r->epoch;
			atomic64_inc(&zd_stats.roots_recycled);
		}
	}
	if (r) {
		r->mm = mm;
		r->id = (u16)(r - zd_roots) + 1;
		r->epoch = ++zd_epoch;
		if (!r->epoch)
			r->epoch = ++zd_epoch;
		r->used = true;
		r->active = active;
		r->is_auto = is_auto;
		r->live_children = 0;
		r->parent_anon_mib = 0;
		mmgrab(mm);
	}
	spin_unlock_irqrestore(&zd_root_lock, flags);

	if (old_mm) {
		zd_mm_remove_exact(old_mm, old_id, old_epoch);
		mmdrop(old_mm);
	}
	return r;
}

static bool zd_root_try_activate(u16 root)
{
	struct zd_root *r;
	unsigned long flags;
	bool active = false;

	if (!root || root > ZD_MAX_ROOTS)
		return false;
	r = &zd_roots[root - 1];
	spin_lock_irqsave(&zd_root_lock, flags);
	if (r->used) {
		if (!r->active && zd_auto_track &&
		    (r->live_children >= zd_auto_min_children ||
		     (r->live_children >= 1 &&
		      r->parent_anon_mib >= zd_auto_min_anon_mib))) {
			WRITE_ONCE(r->active, true);
			atomic64_inc(&zd_stats.auto_promoted);
		}
		active = r->active;
	}
	spin_unlock_irqrestore(&zd_root_lock, flags);
	return active;
}

static void zd_root_retire(u16 root, u32 epoch)
{
	struct zd_root *r;
	unsigned long flags;

	if (!root || root > ZD_MAX_ROOTS)
		return;
	r = &zd_roots[root - 1];
	spin_lock_irqsave(&zd_root_lock, flags);
	if (r->used && r->epoch == epoch) {
		struct mm_struct *mm = r->mm;

		r->used = false;
		r->active = false;
		r->mm = NULL;
		spin_unlock_irqrestore(&zd_root_lock, flags);
		mmdrop(mm);
		return;
	}
	spin_unlock_irqrestore(&zd_root_lock, flags);
}

static struct mm_struct *zd_root_get_mm(u16 root, u32 epoch)
{
	struct zd_mm_entry *e;
	struct mm_struct *mm = NULL;
	int bkt;

	if (!zd_root_active(root))
		return NULL;
	rcu_read_lock();
	hash_for_each_rcu(zd_mm_ht, bkt, e, node) {
		if (e->is_root && e->root == root && e->epoch == epoch) {
			if (mmget_not_zero(e->mm))
				mm = e->mm;
			break;
		}
	}
	rcu_read_unlock();
	return mm;
}

static void zd_fork_probe(void *ignore, struct task_struct *parent,
			  struct task_struct *child)
{
	struct zd_mm_entry *e;
	struct zd_root *r = NULL;
	u16 root = 0;
	u32 epoch = 0;

	if (!parent || !child || !parent->mm || !child->mm ||
	    parent->mm == child->mm)
		return;

	rcu_read_lock();
	e = zd_mm_lookup(parent->mm);
	if (e) {
		root = e->root;
		epoch = e->epoch;
	}
	rcu_read_unlock();

	if (!e && zd_auto_track) {
		u16 root_id;
		u32 root_epoch;

		r = zd_root_alloc(parent->mm, false, true);
		if (!r)
			return;
		root_id = r->id;
		root_epoch = r->epoch;
		if (!zd_mm_insert(parent->mm, root_id, root_epoch, true,
				 parent->pid)) {
			zd_root_retire(root_id, root_epoch);
			return;
		}
		rcu_read_lock();
		e = zd_mm_lookup(parent->mm);
		if (e) {
			root = e->root;
			epoch = e->epoch;
		}
		rcu_read_unlock();
	}
	if (!e)
		return;
	{
		unsigned long flags;
		u32 anon_mib = (u32)(get_mm_counter(parent->mm, MM_ANONPAGES) >>
				     (20 - PAGE_SHIFT));

		spin_lock_irqsave(&zd_root_lock, flags);
		if (root && root <= ZD_MAX_ROOTS) {
			r = &zd_roots[root - 1];
			if (r->used && r->epoch == epoch) {
				r->live_children++;
				if (anon_mib > r->parent_anon_mib)
					r->parent_anon_mib = anon_mib;
			}
		}
		spin_unlock_irqrestore(&zd_root_lock, flags);
	}
	zd_mm_insert(child->mm, root, epoch, false, child->pid);
}

static void zd_exec_probe(void *ignore, struct task_struct *p, pid_t old_pid,
			  struct linux_binprm *bprm)
{
	if (!p || !p->mm)
		return;
	if (zd_mm_remove_pid(p->pid))
		atomic64_inc(&zd_stats.exec_pruned);
}

static void zd_exit_probe(void *ignore, struct task_struct *p, bool group_dead)
{
	struct zd_mm_entry *e;

	if (!p || !p->mm)
		return;
	rcu_read_lock();
	e = zd_mm_lookup(p->mm);
	if (e) {
		if (!e->is_root && e->root && e->root <= ZD_MAX_ROOTS) {
			struct zd_root *r = &zd_roots[e->root - 1];
			unsigned long flags;

			spin_lock_irqsave(&zd_root_lock, flags);
			if (r->used && r->epoch == e->epoch && r->live_children)
				r->live_children--;
			spin_unlock_irqrestore(&zd_root_lock, flags);
		}
		if (group_dead)
			zd_mm_remove(p->mm);
	}
	rcu_read_unlock();
}

static void zd_tp_find(struct tracepoint *tp, void *priv)
{
	if (!strcmp(tp->name, "sched_process_fork"))
		zd_tp_fork = tp;
	else if (!strcmp(tp->name, "sched_process_exit"))
		zd_tp_exit = tp;
	else if (!strcmp(tp->name, "sched_process_exec"))
		zd_tp_exec = tp;
}

static int zd_lineage_init(void)
{
	int ret;

	for_each_kernel_tracepoint(zd_tp_find, NULL);
	if (!zd_tp_fork || !zd_tp_exit || !zd_tp_exec)
		return -ENOENT;
	ret = tracepoint_probe_register(zd_tp_fork, zd_fork_probe, NULL);
	if (ret)
		return ret;
	ret = tracepoint_probe_register(zd_tp_exit, zd_exit_probe, NULL);
	if (ret) {
		tracepoint_probe_unregister(zd_tp_fork, zd_fork_probe, NULL);
		return ret;
	}
	ret = tracepoint_probe_register(zd_tp_exec, zd_exec_probe, NULL);
	if (ret) {
		tracepoint_probe_unregister(zd_tp_fork, zd_fork_probe, NULL);
		tracepoint_probe_unregister(zd_tp_exit, zd_exit_probe, NULL);
		return ret;
	}
	return 0;
}

static void zd_lineage_exit(void)
{
	if (zd_tp_fork)
		tracepoint_probe_unregister(zd_tp_fork, zd_fork_probe, NULL);
	if (zd_tp_exit)
		tracepoint_probe_unregister(zd_tp_exit, zd_exit_probe, NULL);
	if (zd_tp_exec)
		tracepoint_probe_unregister(zd_tp_exec, zd_exec_probe, NULL);
}

/* ------------------------------------------------------------------ */
/* kprobe on try_to_unmap_one                                          */
/* ------------------------------------------------------------------ */

static int zd_kprobe_pre(struct kprobe *p, struct pt_regs *regs)
{
	struct folio *folio = (struct folio *)zd_arg0(regs);
	struct vm_area_struct *vma = (struct vm_area_struct *)zd_arg1(regs);
	unsigned long address = (unsigned long)zd_arg2(regs);
	struct zd_mm_entry *e;
	struct zd_hint *h;
	unsigned long flags;
	unsigned int idx;
	u16 root;
	u32 epoch, from_root;

	if (!folio || !vma || !vma->vm_mm)
		return 0;
	if (folio_order(folio) != 0 || !folio_test_anon(folio))
		return 0;

	rcu_read_lock();
	e = zd_mm_lookup(vma->vm_mm);
	if (!e) {
		rcu_read_unlock();
		return 0;
	}
	root = e->root;
	epoch = e->epoch;
	from_root = e->is_root ? 1 : 0;
	rcu_read_unlock();

	/* The parent may still be shared with its children. */
	if (!from_root && folio_mapcount(folio) != 1)
		return 0;

	if (!zd_root_active(root) && !zd_root_try_activate(root))
		return 0;

	idx = zd_hint_hash(folio);
	spin_lock_irqsave(&zd_hint_lock, flags);
	h = &zd_hints[idx];
	if (h->valid && h->folio == folio && h->from_root && !from_root) {
		spin_unlock_irqrestore(&zd_hint_lock, flags);
		return 0;
	}
	h->folio = folio;
	h->va = address & PAGE_MASK;
	h->root = root;
	h->epoch = epoch;
	h->from_root = from_root;
	h->valid = 1;
	spin_unlock_irqrestore(&zd_hint_lock, flags);
	atomic64_inc(&zd_stats.hints);
	return 0;
}

static int zd_hint_take(struct folio *folio, unsigned long *va, u16 *root,
			u32 *epoch, bool *from_root)
{
	struct zd_hint *h;
	unsigned long flags;
	unsigned int idx = zd_hint_hash(folio);
	int found = 0;

	spin_lock_irqsave(&zd_hint_lock, flags);
	h = &zd_hints[idx];
	if (h->valid && h->folio == folio) {
		*va = h->va;
		*root = h->root;
		*epoch = h->epoch;
		*from_root = h->from_root != 0;
		h->valid = 0;
		h->folio = NULL;
		found = 1;
	}
	spin_unlock_irqrestore(&zd_hint_lock, flags);
	return found;
}

static int zd_probe_init(void)
{
	int ret;

	memset(&zd_kp, 0, sizeof(zd_kp));
	zd_kp.symbol_name = "try_to_unmap_one";
	zd_kp.pre_handler = zd_kprobe_pre;
	ret = register_kprobe(&zd_kp);
	if (ret) {
		pr_warn("try_to_unmap_one kprobe failed: %d\n", ret);
		return ret;
	}
	zd_kprobe_ok = true;
	return 0;
}

static void zd_probe_exit(void)
{
	if (zd_kprobe_ok) {
		unregister_kprobe(&zd_kp);
		zd_kprobe_ok = false;
	}
}

/* ------------------------------------------------------------------ */
/* Template registry and LRU cache                                     */
/* ------------------------------------------------------------------ */

static void zd_cache_release(struct zd_tmpl *t);
static void zd_tmpl_reclaim(struct zd_tmpl *t);

static struct zd_tmpl *zd_tmpl_find(u16 root, u32 epoch, unsigned long va)
{
	struct zd_tmpl *t;

	hash_for_each_possible(zd_tmpl_ht, t, node, zd_tmpl_hash(root, epoch, va)) {
		if (t->root == root && t->epoch == epoch && t->va == va &&
		    t->state && atomic_inc_not_zero(&t->refs))
			return t;
	}
	return NULL;
}

static struct zd_tmpl *zd_tmpl_get_id(u32 id)
{
	struct zd_tmpl *t;

	if (!id || id > READ_ONCE(zd_tmpl_nr))
		return NULL;
	t = &zd_tmpls[id - 1];
	if (!atomic_inc_not_zero(&t->refs))
		return NULL;
	return t;
}

static void zd_tmpl_put(struct zd_tmpl *t)
{
	if (t && atomic_dec_and_test(&t->refs))
		zd_tmpl_reclaim(t);
}

static void zd_tmpl_put_id(u32 id)
{
	if (id && id <= READ_ONCE(zd_tmpl_nr))
		zd_tmpl_put(&zd_tmpls[id - 1]);
}

static struct page *zd_cache_acquire(void)
{
	struct zd_tmpl *victim = NULL;
	struct page *page = NULL;
	unsigned long flags;

	spin_lock_irqsave(&zd_cache_lock, flags);
	if (!list_empty(&zd_cache_free)) {
		page = list_first_entry(&zd_cache_free, struct page, lru);
		list_del_init(&page->lru);
	} else if (!list_empty(&zd_cache_lru)) {
		list_for_each_entry_reverse(victim, &zd_cache_lru, lru) {
			if (victim->cache_pins == 0) {
				page = victim->cache_page;
				victim->cache_page = NULL;
				list_del_init(&victim->lru);
				break;
			}
		}
	}
	spin_unlock_irqrestore(&zd_cache_lock, flags);
	return page;
}

static void zd_cache_install(struct zd_tmpl *t, struct page *page)
{
	unsigned long flags;

	spin_lock_irqsave(&zd_cache_lock, flags);
	t->cache_page = page;
	t->cache_pins = 0;
	list_add(&t->lru, &zd_cache_lru);
	spin_unlock_irqrestore(&zd_cache_lock, flags);
}

static void zd_cache_release(struct zd_tmpl *t)
{
	unsigned long flags;

	spin_lock_irqsave(&zd_cache_lock, flags);
	if (t->cache_page) {
		list_del_init(&t->lru);
		list_add(&t->cache_page->lru, &zd_cache_free);
		t->cache_page = NULL;
	}
	spin_unlock_irqrestore(&zd_cache_lock, flags);
}

static void zd_tmpl_abort(struct zd_tmpl *t, bool new_slot)
{
	unsigned long flags;

	spin_lock_irqsave(&zd_tmpl_lock, flags);
	if (t->handle) {
		zs_free(zd_dev.pool, t->handle);
		t->handle = 0;
	}
	if (t->clen) {
		atomic64_sub(t->clen, &zd_stats.tmpl_compr_bytes);
		t->clen = 0;
	}
	t->state = 0;
	atomic_dec(&zd_tmpl_active);
	if (new_slot && zd_tmpl_nr && &zd_tmpls[zd_tmpl_nr - 1] == t) {
		zd_tmpl_nr--;
	} else {
		list_add(&t->free_link, &zd_tmpl_free_list);
	}
	spin_unlock_irqrestore(&zd_tmpl_lock, flags);
}

static void zd_tmpl_reclaim(struct zd_tmpl *t)
{
	unsigned long flags;

	spin_lock_irqsave(&zd_tmpl_lock, flags);
	if (atomic_read(&t->refs) != 0 || !t->state) {
		spin_unlock_irqrestore(&zd_tmpl_lock, flags);
		return;
	}
	if (!hlist_unhashed(&t->node))
		hash_del(&t->node);
	t->state = 0;
	if (t->handle) {
		zs_free(zd_dev.pool, t->handle);
		t->handle = 0;
	}
	if (t->clen) {
		atomic64_sub(t->clen, &zd_stats.tmpl_compr_bytes);
		t->clen = 0;
	}
	atomic_dec(&zd_tmpl_active);
	spin_unlock_irqrestore(&zd_tmpl_lock, flags);

	zd_cache_release(t);

	spin_lock_irqsave(&zd_tmpl_lock, flags);
	list_add(&t->free_link, &zd_tmpl_free_list);
	spin_unlock_irqrestore(&zd_tmpl_lock, flags);
}

static int zd_compress_page(struct zd_cpu *c, const void *src, void *dst,
			    size_t *out)
{
	size_t n = zstd_compress_cctx(c->cctx, dst, c->cbuf_size, src,
				      ZD_PAGE_SIZE, &zd_params);

	if (zstd_is_error(n))
		return -EIO;
	*out = n;
	return 0;
}

static int zd_decompress_page(struct zd_cpu *c, void *dst, const void *src,
			      size_t len)
{
	size_t n = zstd_decompress_dctx(c->dctx, dst, ZD_PAGE_SIZE, src, len);

	if (zstd_is_error(n) || n != ZD_PAGE_SIZE)
		return -EIO;
	return 0;
}

/*
 * Resolve only resident present PTEs so swap-out bio submission never
 * recurses into do_swap_page() / submit_bio_wait() on current->bio_list.
 */
static struct page *zd_get_present_page(struct mm_struct *mm, unsigned long va)
{
	struct vm_area_struct *vma;
	pgd_t *pgd;
	p4d_t *p4d;
	pud_t *pud;
	pmd_t *pmd, pmdval;
	pte_t *ptep, pte;
	struct page *page = NULL;

	if (!mmap_read_trylock(mm))
		return NULL;
	vma = find_vma(mm, va);
	if (!vma || va < vma->vm_start || vma->vm_file ||
	    (vma->vm_flags & (VM_PFNMAP | VM_IO | VM_HUGETLB)))
		goto out_unlock;

	rcu_read_lock();
	pgd = pgd_offset(mm, va);
	if (pgd_none(*pgd) || pgd_bad(*pgd))
		goto out_rcu;
	p4d = p4d_offset(pgd, va);
	if (p4d_none(*p4d) || p4d_bad(*p4d))
		goto out_rcu;
	pud = pud_offset(p4d, va);
	if (pud_none(*pud) || pud_bad(*pud) || pud_leaf(*pud))
		goto out_rcu;
	pmd = pmd_offset(pud, va);
	pmdval = READ_ONCE(*pmd);
	if (pmd_none(pmdval) || pmd_bad(pmdval) || pmd_leaf(pmdval) ||
	    pmd_trans_huge(pmdval))
		goto out_rcu;
	ptep = pte_offset_kernel(pmd, va);
	pte = ptep_get(ptep);
	if (pte_present(pte) && !pte_special(pte)) {
		unsigned long pfn = pte_pfn(pte);

		if (pfn_valid(pfn) && !is_zero_pfn(pfn)) {
			struct page *cand = pfn_to_page(pfn);

			if (try_get_page(cand)) {
				if (pte_same(ptep_get(ptep), pte))
					page = cand;
				else
					put_page(cand);
			}
		}
	}
out_rcu:
	rcu_read_unlock();
out_unlock:
	mmap_read_unlock(mm);
	return page;
}

static struct zd_tmpl *zd_tmpl_create(struct zd_cpu *c, u16 root, u32 epoch,
				      unsigned long va, struct page *src_page)
{
	struct zd_tmpl *t, *old;
	struct mm_struct *mm;
	struct page *page = NULL;
	void *src;
	size_t clen;
	unsigned long flags;
	bool new_slot = false;
	int ret;

	spin_lock_irqsave(&zd_tmpl_lock, flags);
	t = zd_tmpl_find(root, epoch, va);
	if (t) {
		spin_unlock_irqrestore(&zd_tmpl_lock, flags);
		return t;
	}
	if (!list_empty(&zd_tmpl_free_list)) {
		t = list_first_entry(&zd_tmpl_free_list, struct zd_tmpl, free_link);
		list_del_init(&t->free_link);
	} else if (zd_tmpl_nr < zd_tmpl_max) {
		t = &zd_tmpls[zd_tmpl_nr++];
		new_slot = true;
	} else {
		spin_unlock_irqrestore(&zd_tmpl_lock, flags);
		return NULL;
	}
	memset(t, 0, sizeof(*t));
	t->root = root;
	t->epoch = epoch;
	t->va = va;
	t->state = 1;
	atomic_set(&t->refs, 1);
	INIT_LIST_HEAD(&t->lru);
	atomic_inc(&zd_tmpl_active);
	spin_unlock_irqrestore(&zd_tmpl_lock, flags);

	if (src_page) {
		src = kmap_local_page(src_page);
		memcpy(c->tmpl_buf, src, ZD_PAGE_SIZE);
		kunmap_local(src);
	} else {
		mm = zd_root_get_mm(root, epoch);
		if (!mm)
			goto fail;

		page = zd_get_present_page(mm, va);
		mmput_async(mm);
		if (!page)
			goto fail;

		src = kmap_local_page(page);
		memcpy(c->tmpl_buf, src, ZD_PAGE_SIZE);
		kunmap_local(src);
		put_page(page);
		page = NULL;
	}
	ret = zd_compress_page(c, c->tmpl_buf, c->tmpl_cbuf, &clen);
	if (ret || clen > ZD_PAGE_SIZE)
		goto fail;

	t->handle = zs_malloc(zd_dev.pool, clen,
			      GFP_NOIO | __GFP_NOWARN | __GFP_HIGHMEM |
			      __GFP_MOVABLE, NUMA_NO_NODE);
	if (IS_ERR_VALUE(t->handle)) {
		t->handle = 0;
		goto fail;
	}
	zs_obj_write(zd_dev.pool, t->handle, c->tmpl_cbuf, clen);
	t->clen = clen;
	atomic64_add(t->clen, &zd_stats.tmpl_compr_bytes);

	spin_lock_irqsave(&zd_tmpl_lock, flags);
	old = zd_tmpl_find(root, epoch, va);
	if (old) {
		spin_unlock_irqrestore(&zd_tmpl_lock, flags);
		zd_tmpl_abort(t, new_slot);
		return old;
	}
	hash_add(zd_tmpl_ht, &t->node, zd_tmpl_hash(root, epoch, va));
	spin_unlock_irqrestore(&zd_tmpl_lock, flags);

	/* Hot copy is taken directly from the private create buffer. */
	if (zd_cache_pages) {
		struct page *cp = zd_cache_acquire();

		if (cp) {
			void *tmp = kmap_local_page(cp);

			memcpy(tmp, c->tmpl_buf, ZD_PAGE_SIZE);
			kunmap_local(tmp);
			zd_cache_install(t, cp);
		}
	}

	atomic64_inc(&zd_stats.tmpl_created);
	return t;

fail:
	if (page)
		put_page(page);
	zd_tmpl_abort(t, new_slot);
	return NULL;
}

static struct zd_tmpl *zd_tmpl_get(u16 root, u32 epoch, unsigned long va,
				   bool create, struct zd_cpu *c,
				   struct page *src_page)
{
	struct zd_tmpl *t;

	spin_lock(&zd_tmpl_lock);
	t = zd_tmpl_find(root, epoch, va);
	spin_unlock(&zd_tmpl_lock);
	if (t || !create)
		return t;
	return zd_tmpl_create(c, root, epoch, va, src_page);
}

static void *zd_tmpl_map(struct zd_tmpl *t, struct zd_cpu *c, bool *cached)
{
	struct page *cp = NULL;
	unsigned long flags;
	void *p;

	spin_lock_irqsave(&zd_cache_lock, flags);
	if (t->cache_page) {
		cp = t->cache_page;
		t->cache_pins++;
		list_move(&t->lru, &zd_cache_lru);
	}
	spin_unlock_irqrestore(&zd_cache_lock, flags);

	if (cp) {
		*cached = true;
		atomic64_inc(&zd_stats.tmpl_cache_hits);
		return kmap_local_page(cp);
	}

	*cached = false;
	atomic64_inc(&zd_stats.tmpl_cache_misses);
	spin_lock(&zd_tmpl_lock);
	p = zs_obj_read_begin(zd_dev.pool, t->handle, c->xbuf);
	spin_unlock(&zd_tmpl_lock);
	zd_decompress_page(c, c->tbuf, p, t->clen);
	spin_lock(&zd_tmpl_lock);
	zs_obj_read_end(zd_dev.pool, t->handle, p);
	spin_unlock(&zd_tmpl_lock);
	return c->tbuf;
}

static void zd_tmpl_unmap(struct zd_tmpl *t, void *p, bool cached)
{
	unsigned long flags;

	if (!cached)
		return;
	kunmap_local(p);
	spin_lock_irqsave(&zd_cache_lock, flags);
	if (t->cache_pins)
		t->cache_pins--;
	spin_unlock_irqrestore(&zd_cache_lock, flags);
}

/* ------------------------------------------------------------------ */
/* Block device                                                       */
/* ------------------------------------------------------------------ */

static void zd_slot_clear(unsigned long index)
{
	struct zd_slot *s = &zd_dev.slots[index];
	u32 old_clen = 0, old_tmpl = 0;
	bool had_slot = false;

	spin_lock(&zd_dev.slot_locks[index]);
	if (s->handle || s->flags == ZD_SLOT_EXACT) {
		had_slot = true;
		old_clen = s->clen;
	}
	if ((s->flags == ZD_SLOT_EXACT || s->flags == ZD_SLOT_DELTA) &&
	    s->tmpl)
		old_tmpl = s->tmpl;
	if (s->handle) {
		zs_free(zd_dev.pool, s->handle);
		s->handle = 0;
	}
	s->clen = 0;
	s->tmpl = 0;
	s->flags = ZD_SLOT_NORMAL;
	if (zd_dev.slot_hashes)
		zd_dev.slot_hashes[index] = 0;
	spin_unlock(&zd_dev.slot_locks[index]);
	if (old_tmpl)
		zd_tmpl_put_id(old_tmpl);
	if (had_slot) {
		atomic64_sub(ZD_PAGE_SIZE, &zd_stats.orig_bytes);
		atomic64_sub(old_clen, &zd_stats.compr_bytes);
	}
}

static int zd_store(unsigned long index, struct page *page)
{
	struct zd_cpu *c = zd_cpu_get();
	struct zd_slot *s = &zd_dev.slots[index];
	struct zd_tmpl *t = NULL;
	struct folio *folio = page_folio(page);
	unsigned long va = 0, handle = 0;
	u64 hash = 0, t0;
	u32 clen = 0, tmpl = 0;
	u16 root = 0;
	u32 epoch = 0, flags = ZD_SLOT_NORMAL;
	void *src, *tp;
	bool cached = false, from_root = false;
	size_t dlen = 0, plen = 0;
	unsigned int match = 0;
	int ret;

	if (zd_verify)
		hash = xxh64(page_address(page), ZD_PAGE_SIZE, 0) | 1;

	t0 = ktime_get_ns();
	mutex_lock(&c->lock);
	/* Template creation uses the per-CPU create buffers under c->lock. */
	if (zd_hint_take(folio, &va, &root, &epoch, &from_root))
		t = zd_tmpl_get(root, epoch, va, true, c,
				from_root ? page : NULL);

	src = kmap_local_page(page);
	if (t) {
		tmpl = (u32)(t - zd_tmpls) + 1;
		tp = zd_tmpl_map(t, c, &cached);
		if (!memcmp(src, tp, ZD_PAGE_SIZE)) {
			flags = ZD_SLOT_EXACT;
			clen = 0;
			zd_tmpl_unmap(t, tp, cached);
			kunmap_local(src);
			goto install;
		}
		match = 0;
		for (unsigned int i = 0; i < 64; i++) {
			if (((const u64 *)src)[i * 8] ==
			    ((const u64 *)tp)[i * 8])
				match++;
		}
		match = match * 100 / 64;
		if (match >= zd_theta_hi) {
			for (unsigned int i = 0; i < ZD_PAGE_SIZE / sizeof(u64);
			     i++)
				((u64 *)c->xbuf)[i] =
					((const u64 *)src)[i] ^
					((const u64 *)tp)[i];
			if (!zd_compress_page(c, c->xbuf, c->cbuf, &dlen) &&
			    dlen < ZD_PAGE_SIZE) {
				flags = ZD_SLOT_DELTA;
				clen = dlen;
			}
		}
		zd_tmpl_unmap(t, tp, cached);
	}
	if (flags != ZD_SLOT_DELTA) {
		if (t) {
			zd_tmpl_put(t);
			t = NULL;
		}
		tmpl = 0;
		ret = zd_compress_page(c, src, c->cbuf, &plen);
		if (ret || plen >= ZD_PAGE_SIZE) {
			kunmap_local(src);
			handle = zs_malloc(zd_dev.pool, ZD_PAGE_SIZE,
					   GFP_NOIO | __GFP_NOWARN |
					   __GFP_HIGHMEM | __GFP_MOVABLE,
					   NUMA_NO_NODE);
			if (IS_ERR_VALUE(handle)) {
				mutex_unlock(&c->lock);
				return -ENOMEM;
			}
			src = kmap_local_page(page);
			zs_obj_write(zd_dev.pool, handle, src, ZD_PAGE_SIZE);
			kunmap_local(src);
			clen = ZD_PAGE_SIZE;
			flags = ZD_SLOT_RAW;
			goto install;
		}
		flags = ZD_SLOT_NORMAL;
		clen = plen;
	}
	kunmap_local(src);

	handle = zs_malloc(zd_dev.pool, clen,
			   GFP_NOIO | __GFP_NOWARN | __GFP_HIGHMEM |
			   __GFP_MOVABLE, NUMA_NO_NODE);
	if (IS_ERR_VALUE(handle)) {
		if (t)
			zd_tmpl_put(t);
		mutex_unlock(&c->lock);
		return -ENOMEM;
	}
	zs_obj_write(zd_dev.pool, handle, c->cbuf, clen);

install:
	{
		u32 old_clen = 0, old_tmpl = 0;
		bool had_slot = false;

		spin_lock(&zd_dev.slot_locks[index]);
		if (s->handle || s->flags == ZD_SLOT_EXACT) {
			had_slot = true;
			old_clen = s->clen;
		}
		if ((s->flags == ZD_SLOT_EXACT ||
		     s->flags == ZD_SLOT_DELTA) && s->tmpl)
			old_tmpl = s->tmpl;
		if (s->handle)
			zs_free(zd_dev.pool, s->handle);
		s->handle = handle;
		s->clen = clen;
		s->flags = flags;
		s->tmpl = tmpl;
		if (zd_dev.slot_hashes)
			zd_dev.slot_hashes[index] = hash;
		spin_unlock(&zd_dev.slot_locks[index]);

		if (old_tmpl)
			zd_tmpl_put_id(old_tmpl);
		if (had_slot) {
			atomic64_sub(ZD_PAGE_SIZE, &zd_stats.orig_bytes);
			atomic64_sub(old_clen, &zd_stats.compr_bytes);
		}
	}

	atomic64_add(ZD_PAGE_SIZE, &zd_stats.orig_bytes);
	atomic64_add(clen, &zd_stats.compr_bytes);
	atomic64_add(ktime_get_ns() - t0, &zd_stats.put_ns);
	switch (flags) {
	case ZD_SLOT_EXACT:
		atomic64_inc(&zd_stats.exact_pages);
		break;
	case ZD_SLOT_DELTA:
		atomic64_inc(&zd_stats.delta_pages);
		break;
	case ZD_SLOT_RAW:
		atomic64_inc(&zd_stats.raw_pages);
		break;
	default:
		atomic64_inc(&zd_stats.normal_pages);
	}
	mutex_unlock(&c->lock);
	return 0;
}

static int zd_load(unsigned long index, struct page *page)
{
	struct zd_cpu *c = zd_cpu_get();
	struct zd_slot slot;
	struct zd_tmpl *t = NULL;
	void *dst, *src;
	u64 hash = 0, slot_hash = 0, t0;
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&zd_dev.slot_locks[index], flags);
	slot = zd_dev.slots[index];
	if (zd_dev.slot_hashes)
		slot_hash = zd_dev.slot_hashes[index];
	if ((slot.flags == ZD_SLOT_EXACT || slot.flags == ZD_SLOT_DELTA) &&
	    slot.tmpl)
		t = zd_tmpl_get_id(slot.tmpl);
	spin_unlock_irqrestore(&zd_dev.slot_locks[index], flags);

	t0 = ktime_get_ns();
	mutex_lock(&c->lock);
	dst = kmap_local_page(page);
	if (!slot.handle && slot.flags != ZD_SLOT_EXACT) {
		memset(dst, 0, ZD_PAGE_SIZE);
		goto out;
	}
	if (slot.flags == ZD_SLOT_EXACT) {
		bool cached = false;

		if (!t) {
			ret = -EIO;
			goto out;
		}
		src = zd_tmpl_map(t, c, &cached);
		memcpy(dst, src, ZD_PAGE_SIZE);
		zd_tmpl_unmap(t, src, cached);
	} else {
		bool read_closed = false;

		spin_lock(&zd_tmpl_lock);
		src = zs_obj_read_begin(zd_dev.pool, slot.handle, c->xbuf);
		spin_unlock(&zd_tmpl_lock);
		if (slot.flags == ZD_SLOT_DELTA) {
			u8 *tmp = c->dbuf;

			if (!t)
				ret = -EIO;
			else
				ret = zd_decompress_page(c, tmp, src, slot.clen);
			/* End the zspage read before mapping the template. */
			spin_lock(&zd_tmpl_lock);
			zs_obj_read_end(zd_dev.pool, slot.handle, src);
			spin_unlock(&zd_tmpl_lock);
			src = NULL;
			read_closed = true;
			if (!ret) {
				bool cached = false;
				void *tp = zd_tmpl_map(t, c, &cached);

				for (unsigned int i = 0;
				     i < ZD_PAGE_SIZE / sizeof(u64); i++)
					((u64 *)dst)[i] =
						((u64 *)tmp)[i] ^
						((const u64 *)tp)[i];
				zd_tmpl_unmap(t, tp, cached);
			}
		} else if (slot.flags == ZD_SLOT_RAW) {
			memcpy(dst, src, ZD_PAGE_SIZE);
		} else {
			ret = zd_decompress_page(c, dst, src, slot.clen);
		}
		if (!read_closed) {
			spin_lock(&zd_tmpl_lock);
			zs_obj_read_end(zd_dev.pool, slot.handle, src);
			spin_unlock(&zd_tmpl_lock);
		}
	}
out:
	if (t)
		zd_tmpl_put(t);
	kunmap_local(dst);
	if (!ret && zd_verify && slot_hash) {
		hash = xxh64(page_address(page), ZD_PAGE_SIZE, 0) | 1;
		if (hash != slot_hash)
			atomic64_inc(&zd_stats.verify_mismatch);
	}
	atomic64_add(ktime_get_ns() - t0, &zd_stats.get_ns);
	mutex_unlock(&c->lock);
	return ret;
}

static void zd_submit_bio(struct bio *bio)
{
	struct zd_dev *z = bio->bi_bdev->bd_disk->private_data;
	struct bvec_iter iter;
	struct bio_vec bvec;

	if (op_is_discard(bio->bi_opf) ||
	    bio_op(bio) == REQ_OP_WRITE_ZEROES) {
		bio_for_each_segment(bvec, bio, iter) {
			unsigned long idx = iter.bi_sector >> 3;

			if (idx < z->nr_slots)
				zd_slot_clear(idx);
		}
		bio_endio(bio);
		return;
	}

	bio_for_each_segment(bvec, bio, iter) {
		unsigned long idx = iter.bi_sector >> 3;
		void *addr = kmap_local_page(bvec.bv_page);
		int ret = 0;

		if (idx >= z->nr_slots) {
			if (bio_op(bio) == REQ_OP_READ)
				memset(addr, 0, ZD_PAGE_SIZE);
			ret = -EIO;
		} else if (bio_op(bio) == REQ_OP_READ) {
			ret = zd_load(idx, bvec.bv_page);
		} else if (bio_op(bio) == REQ_OP_WRITE) {
			ret = zd_store(idx, bvec.bv_page);
		} else {
			ret = -EOPNOTSUPP;
		}
		kunmap_local(addr);
		if (ret) {
			bio->bi_status = errno_to_blk_status(ret);
			break;
		}
	}
	bio_endio(bio);
}

static void zd_slot_free_notify(struct block_device *bdev, unsigned long index)
{
	struct zd_dev *z = bdev->bd_disk->private_data;

	if (index < z->nr_slots)
		zd_slot_clear(index);
}

static const struct block_device_operations zd_fops = {
	.owner = THIS_MODULE,
	.submit_bio = zd_submit_bio,
	.swap_slot_free_notify = zd_slot_free_notify,
};

static int zd_disk_init(void)
{
	struct queue_limits lim = {
		.logical_block_size = ZD_PAGE_SIZE,
		.physical_block_size = ZD_PAGE_SIZE,
		.io_min = ZD_PAGE_SIZE,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
		.features = BLK_FEAT_SYNCHRONOUS | BLK_FEAT_NOWAIT,
#endif
	};
	struct gendisk *disk;
	int ret;

	if (!zd_dev.disksize_mib)
		zd_dev.disksize_mib = ZD_DEFAULT_MIB;
	zd_dev.nr_slots = (unsigned long)zd_dev.disksize_mib << 8;
	zd_dev.slots = kvcalloc(zd_dev.nr_slots, sizeof(*zd_dev.slots),
				GFP_KERNEL);
	zd_dev.slot_locks = kvcalloc(zd_dev.nr_slots, sizeof(*zd_dev.slot_locks),
				     GFP_KERNEL);
	if (zd_verify)
		zd_dev.slot_hashes = kvcalloc(zd_dev.nr_slots,
					      sizeof(*zd_dev.slot_hashes),
					      GFP_KERNEL);
	if (!zd_dev.slots || !zd_dev.slot_locks ||
	    (zd_verify && !zd_dev.slot_hashes))
		return -ENOMEM;
	for (unsigned long i = 0; i < zd_dev.nr_slots; i++)
		spin_lock_init(&zd_dev.slot_locks[i]);

	disk = zd_compat_alloc_disk(&lim, NUMA_NO_NODE);
	if (IS_ERR(disk))
		return PTR_ERR(disk);
	zd_major = register_blkdev(0, ZD_NAME);
	if (zd_major < 0) {
		put_disk(disk);
		return zd_major;
	}
	disk->major = zd_major;
	disk->first_minor = 0;
	disk->minors = 1;
	disk->flags |= GENHD_FL_NO_PART;
	disk->fops = &zd_fops;
	disk->private_data = &zd_dev;
	strscpy(disk->disk_name, ZD_DISK_NAME, DISK_NAME_LEN);
	set_capacity(disk, (sector_t)zd_dev.disksize_mib << 11);
	zd_dev.disk = disk;
	ret = device_add_disk(NULL, disk, NULL);
	if (ret) {
		unregister_blkdev(zd_major, ZD_NAME);
		put_disk(disk);
		zd_dev.disk = NULL;
		return ret;
	}
	return 0;
}

static void zd_disk_exit(void)
{
	if (!zd_dev.disk)
		return;
	del_gendisk(zd_dev.disk);
	put_disk(zd_dev.disk);
	zd_dev.disk = NULL;
	unregister_blkdev(zd_major, ZD_NAME);
	for (unsigned long i = 0; i < zd_dev.nr_slots; i++) {
		if (zd_dev.slots[i].handle)
			zs_free(zd_dev.pool, zd_dev.slots[i].handle);
	}
	kvfree(zd_dev.slots);
	kvfree(zd_dev.slot_locks);
	kvfree(zd_dev.slot_hashes);
	zd_dev.slots = NULL;
	zd_dev.slot_locks = NULL;
	zd_dev.slot_hashes = NULL;
}

/* ------------------------------------------------------------------ */
/* sysfs                                                              */
/* ------------------------------------------------------------------ */

static ssize_t register_root_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t len)
{
	struct task_struct *task;
	struct mm_struct *mm;
	struct pid *pidp;
	int pid, ret, slot = -1;
	u32 epoch;

	ret = kstrtoint(buf, 10, &pid);
	if (ret || pid <= 0)
		return -EINVAL;

	pidp = find_get_pid(pid);
	if (!pidp)
		return -ESRCH;
	task = get_pid_task(pidp, PIDTYPE_PID);
	put_pid(pidp);
	if (!task)
		return -ESRCH;
	mm = get_task_mm(task);
	put_task_struct(task);
	if (!mm)
		return -EINVAL;

	{
		struct zd_root *r = zd_root_alloc(mm, true, false);

		if (!r) {
			mmput(mm);
			return -ENOSPC;
		}
		slot = r->id;
		epoch = r->epoch;
		mmput(mm);
		if (!zd_mm_insert(r->mm, slot, epoch, true, pid)) {
			zd_root_retire(slot, epoch);
			return -EEXIST;
		}
		pr_info("registered root %d pid %d epoch %u\n", slot, pid, epoch);
	}
	return len;
}

static ssize_t stat_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	u64 mem = zd_dev.pool ? (u64)zs_get_total_pages(zd_dev.pool) << PAGE_SHIFT : 0;
	u64 cache = (u64)zd_cache_nr << PAGE_SHIFT;
	u64 slot_meta = (u64)zd_dev.nr_slots *
			 (sizeof(struct zd_slot) + sizeof(spinlock_t));
	u64 verify_meta = zd_dev.slot_hashes ?
		(u64)zd_dev.nr_slots * sizeof(u64) : 0;

	if (zd_dev.slot_hashes)
		slot_meta += (u64)zd_dev.nr_slots * sizeof(u64);

	return sysfs_emit(buf,
		"orig_data_bytes %llu\n"
		"compr_data_bytes %llu\n"
		"mem_used_bytes %llu\n"
		"tmpl_cache_bytes %llu\n"
		"tmpl_count %u\n"
		"tmpl_active %u\n"
		"tmpl_compr_bytes %llu\n"
		"tmpl_cache_hits %llu\n"
		"tmpl_cache_misses %llu\n"
		"exact_pages %llu\n"
		"delta_pages %llu\n"
		"normal_pages %llu\n"
		"raw_pages %llu\n"
		"hints %llu\n"
		"put_ns_total %llu\n"
		"get_ns_total %llu\n"
		"verify_mismatch_count %llu\n"
		"auto_track %u\n"
		"auto_promoted_roots %llu\n"
		"roots_recycled %llu\n"
		"exec_pruned %llu\n"
		"max_templates %u\n"
		"template_meta_bytes %llu\n"
		"slot_meta_bytes %llu\n"
		"verify_meta_bytes %llu\n",
		(u64)atomic64_read(&zd_stats.orig_bytes),
		(u64)atomic64_read(&zd_stats.compr_bytes),
		mem, cache, zd_tmpl_nr,
		(unsigned int)atomic_read(&zd_tmpl_active),
		(u64)atomic64_read(&zd_stats.tmpl_compr_bytes),
		(u64)atomic64_read(&zd_stats.tmpl_cache_hits),
		(u64)atomic64_read(&zd_stats.tmpl_cache_misses),
		(u64)atomic64_read(&zd_stats.exact_pages),
		(u64)atomic64_read(&zd_stats.delta_pages),
		(u64)atomic64_read(&zd_stats.normal_pages),
		(u64)atomic64_read(&zd_stats.raw_pages),
		(u64)atomic64_read(&zd_stats.hints),
		(u64)atomic64_read(&zd_stats.put_ns),
		(u64)atomic64_read(&zd_stats.get_ns),
		(u64)atomic64_read(&zd_stats.verify_mismatch),
		zd_auto_track,
		(u64)atomic64_read(&zd_stats.auto_promoted),
		(u64)atomic64_read(&zd_stats.roots_recycled),
		(u64)atomic64_read(&zd_stats.exec_pruned),
		zd_tmpl_max,
		(u64)zd_tmpl_max * sizeof(struct zd_tmpl),
		slot_meta, verify_meta);
}

static struct kobj_attribute register_root_attr =
	__ATTR_WO(register_root);
static struct kobj_attribute stat_attr = __ATTR_RO(stat);
static struct kobj_attribute stats_attr = __ATTR(stats, 0444, stat_show, NULL);

/* ------------------------------------------------------------------ */
/* init/exit                                                          */
/* ------------------------------------------------------------------ */

static int zd_cpu_init(void)
{
	int cpu;

	zd_cpus = alloc_percpu(struct zd_cpu);
	if (!zd_cpus)
		return -ENOMEM;

	for_each_possible_cpu(cpu) {
		struct zd_cpu *c = per_cpu_ptr(zd_cpus, cpu);

		mutex_init(&c->lock);
		c->cws_size = zstd_cctx_workspace_bound(&zd_params.cParams);
		c->dws_size = zstd_dctx_workspace_bound();
		c->cws = kvzalloc(c->cws_size, GFP_KERNEL);
		c->dws = kvzalloc(c->dws_size, GFP_KERNEL);
		c->cbuf_size = zd_zbound;
		c->cbuf = kmalloc(c->cbuf_size, GFP_KERNEL);
		c->xbuf = kmalloc(ZD_PAGE_SIZE, GFP_KERNEL);
		c->tbuf = kmalloc(ZD_PAGE_SIZE, GFP_KERNEL);
		c->dbuf = kmalloc(ZD_PAGE_SIZE, GFP_KERNEL);
		c->tmpl_buf = kmalloc(ZD_PAGE_SIZE, GFP_KERNEL);
		c->tmpl_cbuf = kmalloc(c->cbuf_size, GFP_KERNEL);
		if (!c->cws || !c->dws || !c->cbuf || !c->xbuf || !c->tbuf ||
		    !c->dbuf || !c->tmpl_buf || !c->tmpl_cbuf)
			return -ENOMEM;
		c->cctx = zstd_init_cctx(c->cws, c->cws_size);
		c->dctx = zstd_init_dctx(c->dws, c->dws_size);
		if (!c->cctx || !c->dctx)
			return -ENOMEM;
	}
	return 0;
}

static void zd_cpu_exit(void)
{
	int cpu;

	if (zd_cpus) {
		for_each_possible_cpu(cpu) {
			struct zd_cpu *c = per_cpu_ptr(zd_cpus, cpu);

			kfree(c->cbuf);
			kfree(c->xbuf);
			kfree(c->tbuf);
			kfree(c->dbuf);
			kfree(c->tmpl_buf);
			kfree(c->tmpl_cbuf);
			kvfree(c->cws);
			kvfree(c->dws);
		}
		free_percpu(zd_cpus);
		zd_cpus = NULL;
	}
}

static int zd_cache_init(void)
{
	unsigned int n = min_t(unsigned int, zd_cache_pages, 4096);

	zd_cache = kvcalloc(n, sizeof(*zd_cache), GFP_KERNEL);
	if (!zd_cache)
		return -ENOMEM;
	for (unsigned int i = 0; i < n; i++) {
		struct page *p = alloc_page(GFP_KERNEL);

		if (!p) {
			zd_cache_nr = i;
			return -ENOMEM;
		}
		zd_cache[i] = p;
		list_add(&p->lru, &zd_cache_free);
	}
	zd_cache_nr = n;
	return 0;
}

static void zd_cache_exit(void)
{
	if (!zd_cache)
		return;
	for (unsigned int i = 0; i < zd_cache_nr; i++)
		__free_page(zd_cache[i]);
	kvfree(zd_cache);
	zd_cache = NULL;
	zd_cache_nr = 0;
}

static int __init zd_init(void)
{
	int ret;

	zd_params = zstd_get_params(3, ZD_PAGE_SIZE);
	zd_zbound = zstd_compress_bound(ZD_PAGE_SIZE);
	if (!zd_zbound)
		return -EINVAL;

	if (!zd_tmpl_max)
		zd_tmpl_max = 65536;
	zd_tmpls = vzalloc(array_size(zd_tmpl_max, sizeof(*zd_tmpls)));
	if (!zd_tmpls)
		return -ENOMEM;

	zd_dev.pool = zs_create_pool(ZD_NAME);
	if (!zd_dev.pool) {
		vfree(zd_tmpls);
		zd_tmpls = NULL;
		return -ENOMEM;
	}

	ret = zd_cpu_init();
	if (ret) {
		pr_err("cpu init failed %d\n", ret);
		goto err_cpu;
	}
	ret = zd_cache_init();
	if (ret) {
		pr_err("cache init failed %d\n", ret);
		goto err_cpu;
	}
	ret = zd_disk_init();
	if (ret) {
		pr_err("disk init failed %d\n", ret);
		goto err_cache;
	}
	ret = zd_lineage_init();
	if (ret) {
		pr_err("lineage init failed %d\n", ret);
		goto err_disk;
	}
	ret = zd_probe_init();
	if (ret) {
		pr_err("probe init failed %d\n", ret);
		goto err_lineage;
	}

	zd_kobj = kobject_create_and_add(ZD_NAME, kernel_kobj);
	if (!zd_kobj) {
		ret = -ENOMEM;
		goto err_probe;
	}
	if (sysfs_create_file(zd_kobj, &register_root_attr.attr) ||
	    sysfs_create_file(zd_kobj, &stat_attr.attr) ||
	    sysfs_create_file(zd_kobj, &stats_attr.attr)) {
		ret = -ENOMEM;
		goto err_kobj;
	}

	pr_info("loaded: %s, %u MiB, theta %u, verify %u\n",
		ZD_DISK_NAME, zd_dev.disksize_mib, zd_theta_hi, zd_verify);
	return 0;

err_kobj:
	kobject_put(zd_kobj);
	zd_kobj = NULL;
err_probe:
	zd_probe_exit();
err_lineage:
	zd_lineage_exit();
err_disk:
	zd_disk_exit();
err_cache:
	zd_cache_exit();
err_cpu:
	zd_cpu_exit();
	zs_destroy_pool(zd_dev.pool);
	zd_dev.pool = NULL;
	vfree(zd_tmpls);
	zd_tmpls = NULL;
	return ret;
}

static void __exit zd_exit(void)
{
	if (zd_kobj) {
		sysfs_remove_file(zd_kobj, &register_root_attr.attr);
		sysfs_remove_file(zd_kobj, &stat_attr.attr);
		sysfs_remove_file(zd_kobj, &stats_attr.attr);
		kobject_put(zd_kobj);
		zd_kobj = NULL;
	}
	zd_probe_exit();
	zd_lineage_exit();
	zd_disk_exit();
	rcu_barrier();
	{
		struct zd_mm_entry *e;
		struct hlist_node *tmp;
		int bkt;

		hash_for_each_safe(zd_mm_ht, bkt, tmp, e, node) {
			hash_del(&e->node);
			mmdrop(e->mm);
			kfree(e);
		}
	}
	for (int i = 0; i < ZD_MAX_ROOTS; i++) {
		if (zd_roots[i].used) {
			mmdrop(zd_roots[i].mm);
			zd_roots[i].used = false;
		}
	}
	for (unsigned int i = 0; i < zd_tmpl_nr; i++) {
		if (zd_tmpls[i].handle)
			zs_free(zd_dev.pool, zd_tmpls[i].handle);
		zd_cache_release(&zd_tmpls[i]);
	}
	zd_cache_exit();
	zd_cpu_exit();
	if (zd_dev.pool)
		zs_destroy_pool(zd_dev.pool);
	vfree(zd_tmpls);
	zd_tmpls = NULL;
	pr_info("unloaded\n");
}

module_init(zd_init);
module_exit(zd_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("z_delta contributors");
MODULE_DESCRIPTION("Portable COW-lineage delta compression for compressed swap");
MODULE_VERSION("0.1");
