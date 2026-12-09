/* devid.h —— .devid.conf 结构与 dev_cfg 输出（与 APK DeviceConfigWriter 的 schema 一一对应） */
#ifndef _DEVID_H_
#define _DEVID_H_

#define DEVID_CONF      "/data/local/tmp/.devid.conf"
#define DEVID_LIBDIR    "/data/camera/lib"
#define DEVID_IPC_DIR   "/data/data/com.meitu.meiyancamera/files"
#define DEVID_SETTINGS  "/data/system/users/0/settings_secure.xml"
#define DEVID_VALUE_MAX 92

struct devid_profile {
	char brand[64];
	char manufacturer[64];
	char model[64];
	char device[64];
	char product[64];
	char hardware[64];
	char build_fingerprint[160];
	char build_id[64];
	char android_version[16];
	char security_patch[16];
	char board[32];
	char build_display[64];
	char build_desc[200];
	char incremental[64];
	char build_date[64];
	char build_date_utc[32];
	char build_host[96];
	char build_user[32];
	char build_flavor[32];
	char imei_tac[16];
	char imei1[32];
	char imei2[32];
	char meid[32];
	char display_name[64];
};

struct devid_flags {
	int spoof_soc_serial;
	int spoof_storage_serial;
	int spoof_boot_id;
	int spoof_mac;
	int spoof_imei;
};

struct devid_ctx {
	struct devid_profile p;
	struct devid_flags   f;
	u8   seed[64];
	size_t seed_len;
	char boot_id[40];
	bool loaded;
};

extern struct devid_ctx g_devid;

/* dev_cfg.c 导出 */
int  dev_cfg_reload(void);
void dev_cfg_apply(void);
int  dev_cfg_dump(char *buf, size_t n);
void dev_cfg_exit(void);

#endif