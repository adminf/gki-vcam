/* vcam_deploy.c —— 自研载荷部署官（内置进内核，开机由 UMH 拉起 vcamd）
 *   不放任何厂商黑盒：只部署我们自己的 vcamd / vcamctl
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/dcache.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <linux/namei.h>
#include <linux/version.h>
#include <linux/kmod.h>
#include <linux/string.h>
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
#include <linux/mnt_idmapping.h>
#endif

MODULE_IMPORT_NS(ANDROID_GKI_VFS_EXPORT_ONLY);

#define VCAM_DIR   "/data/camera/self"
#define VCAM_LOG   "/data/local/tmp/vcam_kernel.log"

extern const char _blob_vcamd_start[],  _blob_vcamd_end[];
extern const char _blob_vcamctl_start[], _blob_vcamctl_end[];

struct vblob { const char *name; const char *s, *e; umode_t mode; };
static const struct vblob blobs[] = {
	{ "vcamd",   _blob_vcamd_start,   _blob_vcamd_end,   0755 },
	{ "vcamctl", _blob_vcamctl_start, _blob_vcamctl_end, 0755 },
};

static int kdir_exist(const char *p)
{
	struct path x;
	if (kern_path(p, LOOKUP_DIRECTORY, &x))
		return 0;
	path_put(&x);
	return 1;
}

static int kmkdir(const char *path)
{
	char *dir, *base;
	struct path parent;
	struct dentry *d;
	int ret;

	if (kdir_exist(path))
		return 0;
	dir = kstrdup(path, GFP_KERNEL);
	if (!dir)
		return -ENOMEM;
	base = strrchr(dir, '/');
	if (!base || base == dir) { kfree(dir); return -EINVAL; }
	*base++ = 0;
	ret = kmkdir(dir);
	if (ret && ret != -EEXIST) { kfree(dir); return ret; }
	ret = kern_path(dir, LOOKUP_DIRECTORY, &parent);
	if (ret) { kfree(dir); return ret; }
	d = lookup_one_len(base, parent.dentry, strlen(base));
	if (IS_ERR(d)) { path_put(&parent); kfree(dir); return PTR_ERR(d); }
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
	ret = vfs_mkdir(&nop_mnt_idmap, d, 0777);
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
	ret = vfs_mkdir(&init_user_ns, d_inode(parent.dentry), d, 0777);
#else
	ret = vfs_mkdir(d_inode(parent.dentry), d, 0777);
#endif
	dput(d);
	path_put(&parent);
	kfree(dir);
	return (ret == -EEXIST) ? 0 : ret;
}

static int kf_write(const char *path, const char *buf, size_t n, umode_t mode)
{
	struct file *f = filp_open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
	loff_t pos = 0;
	ssize_t r;
	struct inode *ino;

	if (IS_ERR(f))
		return PTR_ERR(f);
	r = kernel_write(f, buf, n, &pos);
	ino = d_backing_inode(f->f_path.dentry);
	if (ino && r >= 0) {
		ino->i_mode = S_IFREG | mode;
		mark_inode_dirty(ino);
	}
	filp_close(f, NULL);
	return r < 0 ? (int)r : 0;
}

static int deploy(void)
{
	int i, ok = 0;
	char path[128];

	if (kmkdir("/data/camera") || kmkdir(VCAM_DIR))
		pr_warn("[vcam_deploy] mkdir(%s) 失败（/data 未挂？）\n", VCAM_DIR);

	for (i = 0; i < ARRAY_SIZE(blobs); i++) {
		size_t len = blobs[i].e - blobs[i].s;
		if (!len)
			continue;
		scnprintf(path, sizeof(path), "%s/%s", VCAM_DIR, blobs[i].name);
		if (kf_write(path, blobs[i].s, len, blobs[i].mode) == 0) {
			ok++;
			pr_info("[vcam_deploy] %-10s %6zu B -> %s\n", blobs[i].name, len, path);
		}
	}
	pr_info("[vcam_deploy] blobs extracted (%d/%zu)\n", ok, ARRAY_SIZE(blobs));
	return ok;
}

static int run_vcamd(void)
{
	char *argv[] = {
		"/system/bin/sh", "-c",
		"export LD_LIBRARY_PATH=/system/lib64:/vendor/lib64; "
		"/data/camera/self/vcamd --dir /data/camera/self --w 1280 --h 720 --fps 30 "
		">> /data/local/tmp/vcamd.log 2>&1 &",
		NULL
	};
	char *envp[] = { "HOME=/", "PATH=/system/bin:/system/xbin", NULL };
	return call_usermodehelper(argv[0], argv, envp, UMH_WAIT_EXEC);
}

static void work_fn(struct work_struct *w)
{
	int i;
	for (i = 0; i < 90; i++) {
		if (kdir_exist("/data/system"))
			break;
		msleep(1000);
	}
	deploy();
	run_vcamd();
	pr_info("[vcam_deploy] 完成，vcamd 已拉起\n");
}

static struct work_struct g_work;

static int __init vcam_deploy_init(void)
{
	INIT_WORK(&g_work, work_fn);
	schedule_work(&g_work);
	pr_info("[vcam_deploy] 内置驱动加载\n");
	return 0;
}
static void __exit vcam_deploy_exit(void) { cancel_work_sync(&g_work); }

module_init(vcam_deploy_init);
module_exit(vcam_deploy_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("self vcam payload deployer (vcamd/vcamctl only)");