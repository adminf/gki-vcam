/* kall.h —— 内核符号地址解析（kallsyms_lookup_name 在 5.7+ 不导出时的通用解法） */
#ifndef _KALL_H_
#define _KALL_H_

#include <linux/kprobes.h>
#include <linux/kallsyms.h>

static inline unsigned long kaddr(const char *name)
{
	struct kprobe kp;
	unsigned long addr = 0;

	memset(&kp, 0, sizeof(kp));
	kp.symbol_name = name;
	if (register_kprobe(&kp) == 0) {
		addr = (unsigned long)kp.addr;
		unregister_kprobe(&kp);
	}
	return addr;
}

#define SYM(name)          kaddr(#name)
#define SYM_T(name, type)  ((type)kaddr(#name))

#endif