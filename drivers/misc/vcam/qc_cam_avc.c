/* qc_cam_avc.c —— QC_CAM_AVC_HOOK：让 cameraserver/qc_cam_hal 的 AVC 检查直接放行
 *
 * 原理：kretprobe 挂 avc_has_perm()，对白名单进程把返回值改成 0 并清审计位。
 * 适用于 GKI 5.10 / 5.15 / 6.1（avc_has_perm 是 EXPORT 前的基础符号，可通过 kprobe 命中）。
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/sched.h>
#include <linux/ptrace.h>
#include <linux/string.h>

#include "kall.h"

#define QC_CAM_MAX_WL 4
static char *whitelist[QC_CAM_MAX_WL] = { "qc_cam_hal", "cameraserver", "fast_color", "" };
module_param_array(whitelist, charp, NULL, 0644);

struct qc_cam_data {
	char comm[TASK_COMM_LEN];
	int  allow;
};

static int in_whitelist(const char *c)
{
	int i;
	for (i = 0; i < QC_CAM_MAX_WL; i++)
		if (whitelist[i] && *whitelist[i] && !strcmp(whitelist[i], c))
			return 1;
	return 0;
}

static int entry_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct qc_cam_data *d = (struct qc_cam_data *)ri->data;

	scnprintf(d->comm, sizeof(d->comm), "%s", current->comm);
	d->allow = in_whitelist(d->comm);
	return 0;
}

static int ret_handler(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct qc_cam_data *d = (struct qc_cam_data *)ri->data;

	if (d->allow && regs_return_value(regs) != 0) {
#if defined(CONFIG_ARM64)
		regs->regs[0] = 0;          /* x0 = 返回值 */
#else
		regs->ax = 0;
#endif
		pr_info_ratelimited("[QC_CAM_AVC_HOOK] allow comm=%s\n", d->comm);
	}
	return 0;
}

static struct kretprobe krp = {
	.kp.symbol_name = "avc_has_perm",
	.entry_handler  = entry_handler,
	.handler        = ret_handler,
	.data_size      = sizeof(struct qc_cam_data),
	.maxactive      = 64,
};

static struct kretprobe krp_na = {
	.kp.symbol_name = "avc_has_perm_noaudit",
	.entry_handler  = entry_handler,
	.handler        = ret_handler,
	.data_size      = sizeof(struct qc_cam_data),
	.maxactive      = 64,
};

static int __init qc_cam_avc_init(void)
{
	int ret;

	ret = register_kretprobe(&krp);
	if (ret) {
		pr_err("[QC_CAM_AVC_HOOK] avc_has_perm probe failed: %d\n", ret);
		return ret;
	}
	ret = register_kretprobe(&krp_na);
	if (ret)
		pr_warn("[QC_CAM_AVC_HOOK] avc_has_perm_noaudit probe failed: %d (continue)\n", ret);

	pr_info("[QC_CAM_AVC_HOOK] armed (wl: %s/%s/%s)\n",
		whitelist[0], whitelist[1], whitelist[2]);
	return 0;
}

static void __exit qc_cam_avc_exit(void)
{
	unregister_kretprobe(&krp_na);
	unregister_kretprobe(&krp);
	pr_info("[QC_CAM_AVC_HOOK] disarmed\n");
}

module_init(qc_cam_avc_init);
module_exit(qc_cam_avc_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("AVC allow-list hook for camera HAL proxy");