/* vcam_proto.h —— 自研 VCam 协议（帧环 + 命令 + 状态） */
#ifndef VCAM_PROTO_H
#define VCAM_PROTO_H

#include <stdint.h>

#define VCM_MAGIC      0x4d414356u          /* 'VCAM' */
#define VCM_MAX_W      1920
#define VCM_MAX_H      1080
#define VCM_MAX_FRAME  (VCM_MAX_W * VCM_MAX_H * 3 / 2)
#define VCM_SLOTS      4

/* 帧格式（与我们自己的 provider 约定） */
enum {
    VCM_FMT_NV12 = 1,       /* Y + interleaved UV */
    VCM_FMT_I420 = 2,       /* Y + U + V 平面 */
    VCM_FMT_RGBA = 3
};

struct vcm_slot {
    uint32_t seq;           /* 递增帧号，写完后 +1（seqlock 读侧校验） */
    uint32_t ready;         /* 1 = 本槽有有效帧 */
    uint32_t width, height, format;
    uint32_t size;          /* 有效字节数 */
    uint64_t ts_ns;
    uint8_t  data[VCM_MAX_FRAME];
};

struct vcm_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t width, height, format;   /* 当前输出参数 */
    uint32_t fps;
    uint32_t write_slot;              /* 生产者下次写的槽 */
    uint32_t frame_count;
    char     source[128];             /* 当前帧源描述 */
    char     state[32];               /* "running" / "paused" */
    struct vcm_slot slots[VCM_SLOTS];
};

#endif