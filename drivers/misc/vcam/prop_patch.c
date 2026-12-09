/* prop_patch.c —— 内核态改写 /dev/__properties__ 属性区（绕过 property_service）
 *
 * 适配：
 *  - 5.15 GKI 把 VFS 符号导出在命名空间 ANDROID_GKI_VFS_EXPORT_ONLY 下，
 *    模块形态需 MODULE_IMPORT_NS；内置(=y)形态不受限，加一行无害。
 *  - iterate_dir() 以 file->f_pos 为起点：这里先一次性收集 arena 文件名，
 *    再逐个打开改写，避免早退/f_pos 的坑。
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/dcache.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/version.h>

#include "devid.h"

MODULE_IMPORT_NS(ANDROID_GKI_VFS_EXPORT_ONLY);

#define PROP_DIR         "/dev/__properties__"
#define PROP_VALUE_MAX   92
#define PROP_AREA_MAGIC  0x504f5250u     /* 'PROP' */
#define MAX_ARENA        0x200000        /* 单个 arena 上限 2 MiB */
#define MAX_FILES        96
#define NAME_MAX_LOCAL   64

struct collector {
	struct dir_context ctx;
	char names[MAX_FILES][NAME_MAX_LOCAL];
	int  n;
};
#define TO_COL(c) container_of(c, struct collector, ctx)

static int collect_actor(struct dir_context *ctx, const char *name, int namelen,
			 loff_t off, u64 ino, unsigned type)
{
	struct collector *c = TO_COL(ctx);

	if (type != DT_REG && type != DT_UNKNOWN)
		return 0;
	if (namelen <= 0 || namelen >= NAME_MAX_LOCAL)
		return 0;
	if (namelen == 8 && !memcmp(name, "contexts", 8))
		return 0;
	if (namelen == 17 && !memcmp(name, "properties_serial", 17))
		return 0;
	if (c->n >= MAX_FILES)
		return 1;
	memcpy(c->names[c->n], name, namelen);
	c->names[c->n][namelen] = 0;
	c->n++;
	return 0;
}

static int patch_one(const char *path, const char *key, const char *val)
{
	struct file *f;
	u8 *buf;
	ssize_t n;
	loff_t pos = 0;
	u32 magic, used;
	int p, hit = 0;
	size_t keylen = strlen(key), vallen = strlen(val);

	f = filp_open(path, O_RDWR, 0);
	if (IS_ERR(f))
		return PTR_ERR(f);

	buf = kzalloc(MAX_ARENA, GFP_KERNEL);
	if (!buf) {
		filp_close(f, NULL);
		return -ENOMEM;
	}

	n = kernel_read(f, buf, MAX_ARENA, &pos);
	if (n < 128)
		goto out;

	memcpy(&magic, buf, 4);
	if (magic != PROP_AREA_MAGIC)
		goto out;
	memcpy(&used, buf + 32, 4);              /* prop_area.bytes_used */
	if (used < 64 || used > (u32)n)
		used = (u32)n;

	p = 64;
	while (p + 4 + PROP_VALUE_MAX + 2 < (int)used) {
		char *value = (char *)(buf + p + 4);
		char *name  = value + PROP_VALUE_MAX;
		int namelen = strnlen(name, (int)used - (int)(name - (char *)buf));
		int i, printable = 1;

		if (namelen <= 0 || namelen > NAME_MAX_LOCAL) {
			p += 4 + PROP_VALUE_MAX;
			continue;
		}
		for (i = 0; i < namelen; i++) {
			unsigned char ch = (unsigned char)name[i];

			if (ch < 0x20 || ch > 0x7e) {
				printable = 0;
				break;
			}
		}
		if (!printable) {
			p += 4 + PROP_VALUE_MAX;
			continue;
		}
		if ((size_t)namelen == keylen && !memcmp(name, key, keylen)) {
			size_t l = vallen < PROP_VALUE_MAX ? vallen : PROP_VALUE_MAX - 1;

			memset(value, 0, PROP_VALUE_MAX);
			memcpy(value, val, l);
			hit = 1;
		}
		p = (int)(name - (char *)buf) + namelen + 1;
		p = (p + 3) & ~3;
	}

	if (hit) {
		pos = 0;
		kernel_write(f, buf, (loff_t)n, &pos);
	}
out:
	kfree(buf);
	filp_close(f, NULL);
	return hit;
}

/* 在全部 context arena 中查找 key 并改写；返回命中个数 */
int prop_patch(const char *key, const char *val)
{
	struct collector *c;
	struct file *dir;
	char path[NAME_MAX_LOCAL + 32];
	int i, files = 0, hits = 0;

	if (!key || !val || !*val)
		return 0;

	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->ctx.actor = collect_actor;

	dir = filp_open(PROP_DIR, O_RDONLY | O_DIRECTORY, 0);
	if (IS_ERR(dir)) {
		pr_warn("[dev_cfg] property service not ready (%s)\n", PROP_DIR);
		kfree(c);
		return PTR_ERR(dir);
	}
	if (iterate_dir(dir, &c->ctx) < 0)
		pr_warn("[dev_cfg] iterate_dir(%s) failed\n", PROP_DIR);
	filp_close(dir, NULL);
	files = c->n;

	for (i = 0; i < files; i++) {
		scnprintf(path, sizeof(path), "%s/%s", PROP_DIR, c->names[i]);
		if (patch_one(path, key, val) > 0)
			hits++;
	}
	kfree(c);

	pr_info("[dev_cfg] prop %s=%s (arenas %d, hit=%d)\n", key, val, files, hits);
	return hits;
}
EXPORT_SYMBOL(prop_patch);