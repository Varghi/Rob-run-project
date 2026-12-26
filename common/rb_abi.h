#pragma once

/* Shared user/kernel ABI. Fixed-width types only; no CRT or Windows headers. */

typedef unsigned int rb_u32;
typedef unsigned long long rb_u64;

#define RB_MAGIC       0x52424B30524B5632ULL
#define RB_MAX_XFER    0x800000u
#define RB_MAX_ALLOC   0x100000u

#define RB_IOCTL_PING   0x8C312000u
#define RB_IOCTL_ARM    0x8C312004u
#define RB_IOCTL_PEB    0x8C312008u
#define RB_IOCTL_READ   0x8C31200Cu
#define RB_IOCTL_WRITE  0x8C312010u
#define RB_IOCTL_ALLOC  0x8C312014u
#define RB_IOCTL_FREE   0x8C312018u
#define RB_IOCTL_HIJACK 0x8C31201Cu

#pragma pack(push, 8)

/* READ: input header only, output = data. WRITE: input = header + data. */
typedef struct _RB_RW {
    rb_u32 pid;
    rb_u32 pad;
    rb_u64 addr;
    rb_u32 size;
    rb_u32 pad2;
} RB_RW;

/* PEB: input = pid (4 bytes), output = peb address (8 bytes). */
typedef struct _RB_PEB_REQ {
    rb_u32 pid;
    rb_u32 pad;
} RB_PEB_REQ;

/* ALLOC: input pid/size, output base in .base. FREE: input pid/base. */
typedef struct _RB_ALLOC_REQ {
    rb_u32 pid;
    rb_u32 pad;
    rb_u64 size;
    rb_u64 base;
} RB_ALLOC_REQ;

/* HIJACK: mode 1 copies original CONTEXT into ctx_addr; mode 0 applies
   the CONTEXT stored at ctx_addr. ctx_addr is a target-process buffer. */
typedef struct _RB_HIJACK_REQ {
    rb_u32 pid;
    rb_u32 tid;
    rb_u32 mode;
    rb_u32 pad;
    rb_u64 ctx_addr;
    rb_u64 pad2;
} RB_HIJACK_REQ;

#pragma pack(pop)
