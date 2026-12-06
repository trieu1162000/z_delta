// Kernel store prototype: template table + compressed page/delta store.
//
// In-kernel template-table and store path (swap-path hook is separate work).
// Exercises: add template -> put(page, template) -> get(key) -> verify
// with Zstd page/delta choice, hash table, and byte accounting.
#include <linux/fs.h>
#include <linux/hash.h>
#include <linux/hashtable.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/zstd.h>

#define PAGE 4096
#define MAX_TEMPLATES 2048
#define MAX_PAGES 8192
#define ZD_HASH_BITS 12
#define ZD_MAGIC 0x5a44

struct zd_add {
	__u32 idx;
	__u8 data[PAGE];
};

struct zd_put {
	__u64 key;
	__u32 tmpl;
	__u32 type;
	__u32 len;
	__u32 pad;
	__u64 put_ns;
	__u8 data[PAGE];
};

struct zd_get {
	__u64 key;
	__u32 type;
	__u32 len;
	__u32 bad;
	__u32 pad;
	__u64 get_ns;
	__u8 data[PAGE];
};

struct zd_stats {
	__u64 templates;
	__u64 pages;
	__u64 stored_bytes;
	__u64 delta_pages;
	__u64 normal_pages;
	__u64 bad;
};

#define ZD_IOC_ADD _IOW(ZD_MAGIC, 1, struct zd_add)
#define ZD_IOC_PUT _IOWR(ZD_MAGIC, 2, struct zd_put)
#define ZD_IOC_GET _IOWR(ZD_MAGIC, 3, struct zd_get)
#define ZD_IOC_STATS _IOR(ZD_MAGIC, 4, struct zd_stats)

struct zd_tmpl {
	u8 *data;
};

struct zd_entry {
	u64 key;
	u32 tmpl;
	u32 len;
	u64 hash;
	u8 type;
	u8 *blob;
	struct hlist_node node;
};

static struct {
	struct mutex lock;
	zstd_parameters params;
	zstd_cctx *cctx;
	zstd_dctx *dctx;
	void *cws, *dws, *cbuf, *dbuf, *xbuf;
	size_t cws_size, dws_size, zbound;
	struct zd_tmpl tmpl[MAX_TEMPLATES];
	u32 ntmpl;
	DECLARE_HASHTABLE(ht, ZD_HASH_BITS);
	struct zd_stats st;
} zd;

static u64 fnv1a(const u8 *p, size_t n)
{
	u64 h = 1469598103934665603ull;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 1099511628211ull;
	}
	return h;
}

static struct zd_entry *find_entry(u64 key)
{
	struct zd_entry *e;

	hash_for_each_possible(zd.ht, e, node, key) {
		if (e->key == key)
			return e;
	}
	return NULL;
}

static void free_entry(struct zd_entry *e)
{
	hash_del(&e->node);
	kfree(e->blob);
	kfree(e);
}

static long zd_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct zd_add *a;
	struct zd_put *p;
	struct zd_get *g;
	struct zd_stats st;
	struct zd_entry *e;
	u64 t0;
	size_t pz, dz = 0, n;
	u32 type = 0;
	u8 *newblob;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;

	switch (cmd) {
	case ZD_IOC_ADD:
		a = memdup_user(uarg, sizeof(*a));
		if (IS_ERR(a))
			return PTR_ERR(a);
		if (a->idx >= MAX_TEMPLATES) {
			kfree(a);
			return -EINVAL;
		}
		mutex_lock(&zd.lock);
		if (!zd.tmpl[a->idx].data) {
			zd.tmpl[a->idx].data = kvmalloc(PAGE, GFP_KERNEL);
			if (!zd.tmpl[a->idx].data) {
				mutex_unlock(&zd.lock);
				kfree(a);
				return -ENOMEM;
			}
			zd.ntmpl++;
		}
		memcpy(zd.tmpl[a->idx].data, a->data, PAGE);
		zd.st.templates = zd.ntmpl;
		mutex_unlock(&zd.lock);
		kfree(a);
		return 0;

	case ZD_IOC_PUT:
		p = memdup_user(uarg, sizeof(*p));
		if (IS_ERR(p))
			return PTR_ERR(p);
		mutex_lock(&zd.lock);
		if (p->tmpl >= MAX_TEMPLATES || !zd.tmpl[p->tmpl].data) {
			mutex_unlock(&zd.lock);
			kfree(p);
			return -EINVAL;
		}
		if (zd.st.pages >= MAX_PAGES && !find_entry(p->key)) {
			mutex_unlock(&zd.lock);
			kfree(p);
			return -ENOSPC;
		}
		t0 = ktime_get_ns();
		pz = zstd_compress_cctx(zd.cctx, zd.cbuf, zd.zbound,
					p->data, PAGE, &zd.params);
		if (zstd_is_error(pz) || pz > PAGE) {
			mutex_unlock(&zd.lock);
			kfree(p);
			return -EIO;
		}
		for (int i = 0; i < PAGE; i++)
			((u8 *)zd.xbuf)[i] = p->data[i] ^ zd.tmpl[p->tmpl].data[i];
		dz = zstd_compress_cctx(zd.cctx, zd.cbuf, zd.zbound,
					zd.xbuf, PAGE, &zd.params);
		if (!zstd_is_error(dz) && dz < pz) {
			type = 1;
			n = dz;
		} else {
			type = 0;
			n = pz;
			/* cbuf currently holds delta; recompress page */
			pz = zstd_compress_cctx(zd.cctx, zd.cbuf, zd.zbound,
						p->data, PAGE, &zd.params);
			if (zstd_is_error(pz) || pz > PAGE) {
				mutex_unlock(&zd.lock);
				kfree(p);
				return -EIO;
			}
			n = pz;
		}
		newblob = kmalloc(n, GFP_KERNEL);
		if (!newblob) {
			mutex_unlock(&zd.lock);
			kfree(p);
			return -ENOMEM;
		}
		memcpy(newblob, zd.cbuf, n);
		e = find_entry(p->key);
		if (e) {
			zd.st.stored_bytes -= e->len;
			if (e->type)
				zd.st.delta_pages--;
			else
				zd.st.normal_pages--;
			kfree(e->blob);
		} else {
			e = kzalloc(sizeof(*e), GFP_KERNEL);
			if (!e) {
				kfree(newblob);
				mutex_unlock(&zd.lock);
				kfree(p);
				return -ENOMEM;
			}
			e->key = p->key;
			hash_add(zd.ht, &e->node, p->key);
			zd.st.pages++;
		}
		e->blob = newblob;
		e->len = n;
		e->type = type;
		e->tmpl = p->tmpl;
		e->hash = fnv1a(p->data, PAGE);
		zd.st.stored_bytes += n;
		if (type)
			zd.st.delta_pages++;
		else
			zd.st.normal_pages++;
		p->put_ns = ktime_get_ns() - t0;
		p->type = type;
		p->len = n;
		mutex_unlock(&zd.lock);
		if (copy_to_user(uarg, p, sizeof(*p))) {
			kfree(p);
			return -EFAULT;
		}
		kfree(p);
		return 0;

	case ZD_IOC_GET:
		g = memdup_user(uarg, sizeof(*g));
		if (IS_ERR(g))
			return PTR_ERR(g);
		mutex_lock(&zd.lock);
		e = find_entry(g->key);
		if (!e) {
			mutex_unlock(&zd.lock);
			kfree(g);
			return -ENOENT;
		}
		t0 = ktime_get_ns();
		n = zstd_decompress_dctx(zd.dctx, zd.dbuf, PAGE, e->blob, e->len);
		if (zstd_is_error(n) || n != PAGE) {
			zd.st.bad++;
			mutex_unlock(&zd.lock);
			kfree(g);
			return -EIO;
		}
		if (e->type) {
			for (int i = 0; i < PAGE; i++)
				((u8 *)zd.dbuf)[i] ^= zd.tmpl[e->tmpl].data[i];
		}
		g->get_ns = ktime_get_ns() - t0;
		g->type = e->type;
		g->len = e->len;
		g->bad = (fnv1a(zd.dbuf, PAGE) != e->hash);
		if (g->bad)
			zd.st.bad++;
		memcpy(g->data, zd.dbuf, PAGE);
		mutex_unlock(&zd.lock);
		if (copy_to_user(uarg, g, sizeof(*g))) {
			kfree(g);
			return -EFAULT;
		}
		kfree(g);
		return 0;

	case ZD_IOC_STATS:
		mutex_lock(&zd.lock);
		st = zd.st;
		mutex_unlock(&zd.lock);
		if (copy_to_user(uarg, &st, sizeof(st)))
			return -EFAULT;
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations zd_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = zd_ioctl,
};

static struct miscdevice zd_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "zdelta_store",
	.fops = &zd_fops,
	.mode = 0600,
};

static int __init zd_init(void)
{
	int ret;

	mutex_init(&zd.lock);
	hash_init(zd.ht);
	zd.params = zstd_get_params(3, PAGE);
	zd.cws_size = zstd_cctx_workspace_bound(&zd.params.cParams);
	zd.dws_size = zstd_dctx_workspace_bound();
	zd.zbound = zstd_compress_bound(PAGE);
	zd.cws = kvmalloc(zd.cws_size, GFP_KERNEL);
	zd.dws = kvmalloc(zd.dws_size, GFP_KERNEL);
	zd.cbuf = kvmalloc(zd.zbound, GFP_KERNEL);
	zd.dbuf = kvmalloc(PAGE, GFP_KERNEL);
	zd.xbuf = kvmalloc(PAGE, GFP_KERNEL);
	if (!zd.cws || !zd.dws || !zd.cbuf || !zd.dbuf || !zd.xbuf) {
		ret = -ENOMEM;
		goto err;
	}
	zd.cctx = zstd_init_cctx(zd.cws, zd.cws_size);
	zd.dctx = zstd_init_dctx(zd.dws, zd.dws_size);
	if (!zd.cctx || !zd.dctx) {
		ret = -EINVAL;
		goto err;
	}
	ret = misc_register(&zd_misc);
	if (ret)
		goto err;
	pr_info("zdelta_store: loaded (max_templates=%d max_pages=%d)\n",
		MAX_TEMPLATES, MAX_PAGES);
	return 0;
err:
	kvfree(zd.cws);
	kvfree(zd.dws);
	kvfree(zd.cbuf);
	kvfree(zd.dbuf);
	kvfree(zd.xbuf);
	return ret;
}

static void __exit zd_exit(void)
{
	int bkt;
	struct zd_entry *e;
	struct hlist_node *tmp;

	misc_deregister(&zd_misc);
	mutex_lock(&zd.lock);
	hash_for_each_safe(zd.ht, bkt, tmp, e, node)
		free_entry(e);
	for (int i = 0; i < MAX_TEMPLATES; i++)
		kvfree(zd.tmpl[i].data);
	mutex_unlock(&zd.lock);
	kvfree(zd.cws);
	kvfree(zd.dws);
	kvfree(zd.cbuf);
	kvfree(zd.dbuf);
	kvfree(zd.xbuf);
	pr_info("zdelta_store: unloaded\n");
}

module_init(zd_init);
module_exit(zd_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("z_delta");
MODULE_DESCRIPTION("Kernel template table and compressed page/delta store");
