/* dev_cfg_main.c —— 改机驱动（模块主体）
 *   .devid.conf → HMAC-SHA256 派生 bootId → cmdline / 属性区 / Settings 改写
 *   与 APK 侧 DeviceConfigWriter 的 schema 一一对应（见 devid.h）
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/dcache.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <crypto/hash.h>

#include "devid.h"
#include "kall.h"

MODULE_IMPORT_NS(ANDROID_GKI_VFS_EXPORT_ONLY);

extern int prop_patch(const char *key, const char *val);

struct devid_ctx g_devid;
static struct proc_dir_entry *g_proc;
static struct delayed_work g_work;
static int g_retry;

/* ---------------- 内核态文件读写 ---------------- */
static int kf_read(const char *path, char *buf, size_t n)
{
	struct file *f = filp_open(path, O_RDONLY, 0);
	loff_t pos = 0;
	ssize_t r;

	if (IS_ERR(f))
		return PTR_ERR(f);
	r = kernel_read(f, buf, n - 1, &pos);
	filp_close(f, NULL);
	if (r < 0)
		return r;
	buf[r] = 0;
	return (int)r;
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

/* ---------------- .devid.conf 解析 ---------------- */
static char *trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = 0;
	return s;
}

static void setf(char *dst, size_t cap, const char *v)
{
	strscpy(dst, v, cap);
}

static void parse_ini(char *buf)
{
	char *line;
	int section = 0;

	while ((line = strsep(&buf, "\n")) != NULL) {
		char *eq, *k, *v;

		line = trim(line);
		if (!*line || *line == '#' || *line == ';')
			continue;

		if (*line == '[') {
			if (!strncmp(line, "[profile]", 9))
				section = 1;
			else if (!strncmp(line, "[seed]", 6))
				section = 2;
			else if (!strncmp(line, "[flags]", 7))
				section = 3;
			else
				section = 0;
			continue;
		}

		eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		k = trim(line);
		v = trim(eq + 1);

		if (section == 1) {
			struct devid_profile *p = &g_devid.p;

			if (!strcmp(k, "brand")) setf(p->brand, sizeof(p->brand), v);
			else if (!strcmp(k, "manufacturer")) setf(p->manufacturer, sizeof(p->manufacturer), v);
			else if (!strcmp(k, "model")) setf(p->model, sizeof(p->model), v);
			else if (!strcmp(k, "device")) setf(p->device, sizeof(p->device), v);
			else if (!strcmp(k, "product")) setf(p->product, sizeof(p->product), v);
			else if (!strcmp(k, "hardware")) setf(p->hardware, sizeof(p->hardware), v);
			else if (!strcmp(k, "build_fingerprint")) setf(p->build_fingerprint, sizeof(p->build_fingerprint), v);
			else if (!strcmp(k, "build_id")) setf(p->build_id, sizeof(p->build_id), v);
			else if (!strcmp(k, "android_version")) setf(p->android_version, sizeof(p->android_version), v);
			else if (!strcmp(k, "security_patch")) setf(p->security_patch, sizeof(p->security_patch), v);
			else if (!strcmp(k, "board")) setf(p->board, sizeof(p->board), v);
			else if (!strcmp(k, "build_display")) setf(p->build_display, sizeof(p->build_display), v);
			else if (!strcmp(k, "build_desc")) setf(p->build_desc, sizeof(p->build_desc), v);
			else if (!strcmp(k, "incremental")) setf(p->incremental, sizeof(p->incremental), v);
			else if (!strcmp(k, "build_date")) setf(p->build_date, sizeof(p->build_date), v);
			else if (!strcmp(k, "build_date_utc")) setf(p->build_date_utc, sizeof(p->build_date_utc), v);
			else if (!strcmp(k, "build_host")) setf(p->build_host, sizeof(p->build_host), v);
			else if (!strcmp(k, "build_user")) setf(p->build_user, sizeof(p->build_user), v);
			else if (!strcmp(k, "build_flavor")) setf(p->build_flavor, sizeof(p->build_flavor), v);
			else if (!strcmp(k, "imei_tac")) setf(p->imei_tac, sizeof(p->imei_tac), v);
			else if (!strcmp(k, "imei1")) setf(p->imei1, sizeof(p->imei1), v);
			else if (!strcmp(k, "imei2")) setf(p->imei2, sizeof(p->imei2), v);
			else if (!strcmp(k, "meid")) setf(p->meid, sizeof(p->meid), v);
			else if (!strcmp(k, "display_name")) setf(p->display_name, sizeof(p->display_name), v);
		} else if (section == 2) {
			if (!strcmp(k, "value")) {
				size_t l = strlen(v);

				if (l > sizeof(g_devid.seed))
					l = sizeof(g_devid.seed);
				memcpy(g_devid.seed, v, l);
				g_devid.seed_len = l;
			}
		} else if (section == 3) {
			int b = (v[0] == '1' || v[0] == 'y' || v[0] == 'Y' ||
				 v[0] == 't' || v[0] == 'T');

			if (!strcmp(k, "spoof_soc_serial")) g_devid.f.spoof_soc_serial = b;
			else if (!strcmp(k, "spoof_storage_serial")) g_devid.f.spoof_storage_serial = b;
			else if (!strcmp(k, "spoof_boot_id")) g_devid.f.spoof_boot_id = b;
			else if (!strcmp(k, "spoof_mac")) g_devid.f.spoof_mac = b;
			else if (!strcmp(k, "spoof_imei")) g_devid.f.spoof_imei = b;
		}
	}
}

/* ---------------- HMAC-SHA256 派生 bootId ---------------- */
static int derive_boot_id(void)
{
	struct crypto_shash *tfm;
	struct shash_desc *desc;
	u8 out[32];
	int i, ret;

	if (!g_devid.seed_len)
		return -EINVAL;

	tfm = crypto_alloc_shash("hmac(sha256)", 0, 0);
	if (IS_ERR(tfm)) {
		pr_err("[dev_cfg] crypto_alloc_shash: %ld\n", PTR_ERR(tfm));
		return PTR_ERR(tfm);
	}

	ret = crypto_shash_setkey(tfm, g_devid.seed, g_devid.seed_len);
	if (ret)
		goto out;

	desc = kzalloc(sizeof(*desc) + crypto_shash_descsize(tfm), GFP_KERNEL);
	if (!desc) {
		ret = -ENOMEM;
		goto out;
	}
	desc->tfm = tfm;
	ret = crypto_shash_digest(desc, "bootid", 6, out);
	kfree(desc);
	if (ret)
		goto out;

	for (i = 0; i < 16; i++)
		snprintf(g_devid.boot_id + i * 2, 3, "%02x", out[i]);
	pr_info("[dev_cfg] derived bootid=%s\n", g_devid.boot_id);
	ret = 0;
out:
	crypto_free_shash(tfm);
	return ret;
}

/* ---------------- cmdline 改写 ---------------- */
static void cmdline_set(const char *key, const char *val)
{
	char *cmdline = SYM_T("saved_command_line", char *);
	char want[192];
	char *p;
	size_t klen = strlen(key);

	if (!cmdline || !val || !*val)
		return;
	scnprintf(want, sizeof(want), "%s=%s", key, val);

	p = strstr(cmdline, key);
	if (p && (p == cmdline || p[-1] == ' ')) {
		char *end = strchr(p, ' ');
		size_t oldlen = end ? (size_t)(end - p) : strlen(p);

		pr_info("[dev_cfg] cmdline patch: old len=%zu\n", oldlen);
		if (strlen(want) <= oldlen) {
			memset(p, ' ', oldlen);
			memcpy(p, want, strlen(want));
		} else if (strlen(cmdline) + strlen(want) < 2040) {
			char tail[1024] = { 0 };

			if (end)
				strscpy(tail, end, sizeof(tail));
			p[0] = 0;
			strlcat(cmdline, " ", 2048);
			strlcat(cmdline, want, 2048);
			strlcat(cmdline, tail, 2048);
		}
	} else if (strlen(cmdline) + strlen(want) + 2 < 2040) {
		strlcat(cmdline, " ", 2048);
		strlcat(cmdline, want, 2048);
	}
	(void)klen;
}

/* ---------------- Settings XML（device_name） ---------------- */
static void settings_patch(const char *name)
{
	char *buf, *p, *end, *v;
	char out[512];
	size_t prefix, rest, nl;
	int n;

	if (!name || !*name)
		return;

	buf = kzalloc(256 * 1024, GFP_KERNEL);
	if (!buf)
		return;
	n = kf_read(DEVID_SETTINGS, buf, 256 * 1024);
	if (n <= 0) {
		kfree(buf);
		return;
	}

	p = strstr(buf, "name=\"device_name\"");
	if (!p) {
		pr_info("[dev_cfg] settings xml: open failed (%d)\n", n);
		kfree(buf);
		return;
	}
	end = strstr(p, "/>");
	if (!end) {
		kfree(buf);
		return;
	}
	v = strstr(buf, "value=\"");
	if (!v || v > end) {
		kfree(buf);
		return;
	}

	prefix = (size_t)(v - buf);
	rest = (size_t)(end - buf) + 2;
	scnprintf(out, sizeof(out), "%svalue=\"%s\"", buf, name);
	nl = strlen(out);
	if (nl < prefix)
		nl = prefix;                  /* 保守：不缩短前面的内容 */
	memmove(buf + nl, buf + rest, (size_t)n - rest);
	memcpy(buf, out, strlen(out));
	n = (int)(strlen(out) + (n - (int)rest));

	kf_write(DEVID_SETTINGS, buf, (size_t)n, 0600);
	kfree(buf);
}

/* ---------------- 应用 ---------------- */
void dev_cfg_apply(void)
{
	struct devid_profile *p = &g_devid.p;

	derive_boot_id();

	cmdline_set("androidboot.serialno", p->imei1);
	cmdline_set("androidboot.boot_id", g_devid.boot_id);
	cmdline_set("androidboot.hardware", p->hardware);
	cmdline_set("androidboot.device", p->device);
	cmdline_set("androidboot.product", p->product);

	prop_patch("ro.product.brand", p->brand);
	prop_patch("ro.product.manufacturer", p->manufacturer);
	prop_patch("ro.product.model", p->model);
	prop_patch("ro.product.device", p->device);
	prop_patch("ro.product.name", p->product);
	prop_patch("ro.hardware", p->hardware);
	prop_patch("ro.product.board", p->board);
	prop_patch("ro.build.fingerprint", p->build_fingerprint);
	prop_patch("ro.build.id", p->build_id);
	prop_patch("ro.build.display.id", p->build_display);
	prop_patch("ro.build.description", p->build_desc);
	prop_patch("ro.build.version.incremental", p->incremental);
	prop_patch("ro.build.version.release", p->android_version);
	prop_patch("ro.build.version.security_patch", p->security_patch);
	prop_patch("ro.build.date", p->build_date);
	prop_patch("ro.build.date.utc", p->build_date_utc);
	prop_patch("ro.build.host", p->build_host);
	prop_patch("ro.build.user", p->build_user);
	prop_patch("ro.build.flavor", p->build_flavor);
	prop_patch("ro.product.build.fingerprint", p->build_fingerprint);
	prop_patch("ro.product.build.id", p->build_id);
	prop_patch("ro.serialno", p->imei1);

	settings_patch(p->model[0] ? p->model : p->build_display);

	pr_info("[dev_cfg] partial re-derive done (MACs/bootid preserved)\n");
	pr_info("[dev_cfg] profile=%s/%s seed_len=%zu\n", p->brand, p->model, g_devid.seed_len);
}

int dev_cfg_reload(void)
{
	char *buf;
	int n;

	buf = kzalloc(16 * 1024, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	n = kf_read(DEVID_CONF, buf, 16 * 1024);
	if (n < 0) {
		kfree(buf);
		return n;
	}

	memset(&g_devid.p, 0, sizeof(g_devid.p));
	memset(&g_devid.f, 0, sizeof(g_devid.f));
	g_devid.seed_len = 0;
	parse_ini(buf);
	kfree(buf);

	g_devid.loaded = true;
	pr_info("[dev_cfg] init seed_len=%zu profile=%s/%s\n",
		g_devid.seed_len, g_devid.p.brand, g_devid.p.model);
	dev_cfg_apply();
	return 0;
}

/* ---------------- /proc/dev_cfg ---------------- */
static int proc_show(struct seq_file *m, void *v)
{
	struct devid_profile *p = &g_devid.p;

	seq_printf(m, "loaded=%d seed_len=%zu bootid=%s\n",
		   g_devid.loaded, g_devid.seed_len, g_devid.boot_id);
	seq_printf(m, "brand=%s model=%s device=%s\n", p->brand, p->model, p->device);
	seq_printf(m, "fingerprint=%s\n", p->build_fingerprint);
	seq_printf(m, "flags: soc=%d storage=%d bootid=%d mac=%d imei=%d\n",
		   g_devid.f.spoof_soc_serial, g_devid.f.spoof_storage_serial,
		   g_devid.f.spoof_boot_id, g_devid.f.spoof_mac, g_devid.f.spoof_imei);
	return 0;
}

static int proc_open(struct inode *i, struct file *f)
{
	return single_open(f, proc_show, NULL);
}

static ssize_t proc_write(struct file *f, const char __user *ubuf, size_t n, loff_t *pos)
{
	char cmd[32] = { 0 };

	if (n >= sizeof(cmd))
		return -EINVAL;
	if (copy_from_user(cmd, ubuf, n))
		return -EFAULT;
	if (!strncmp(cmd, "reload", 6) || !strncmp(cmd, "apply", 5))
		dev_cfg_reload();
	return n;
}

static const struct proc_ops proc_fops = {
	.proc_open    = proc_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
	.proc_write   = proc_write,
};

/* ---------------- 延迟重试（/data 可能未挂载） ---------------- */
static void work_fn(struct work_struct *w)
{
	if (dev_cfg_reload() < 0 && g_retry++ < 60) {
		schedule_delayed_work(&g_work, msecs_to_jiffies(1000));
		return;
	}
	pr_info("[dev_cfg] ready (retry=%d)\n", g_retry);
}

static int __init dev_cfg_init(void)
{
	g_proc = proc_create("dev_cfg", 0666, NULL, &proc_fops);
	INIT_DELAYED_WORK(&g_work, work_fn);
	schedule_delayed_work(&g_work, msecs_to_jiffies(500));
	pr_info("[dev_cfg] loaded\n");
	return 0;
}

static void __exit dev_cfg_exit_impl(void)
{
	cancel_delayed_work_sync(&g_work);
	if (g_proc)
		remove_proc_entry("dev_cfg", NULL);
}

void dev_cfg_exit(void)
{
	dev_cfg_exit_impl();
}

module_init(dev_cfg_init);
module_exit(dev_cfg_exit_impl);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("device identity spoofing (.devid.conf -> cmdline/props/settings)");