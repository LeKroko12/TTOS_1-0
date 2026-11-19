/*
 * TTOS 1.0 - Shared ABI: file system structures (user <-> kernel)
 *
 * FROZEN INTERFACE (owner: architect).
 */
#pragma once

#include "ttos/abi/types.h"

/* File types (identical values to ttos::fs::VFS_TYPE_* and TTFS FILE_TYPE_*) */
#define TTOS_FT_NONE  0
#define TTOS_FT_FILE  1
#define TTOS_FT_DIR   2
#define TTOS_FT_LINK  3
#define TTOS_FT_APP   4

/* Permission flags (identical values to ttos::fs::VFS_PERM_*) */
#define TTOS_PERM_SYSTEM_ONLY 0x0001u
#define TTOS_PERM_USER_READ   0x0002u
#define TTOS_PERM_USER_WRITE  0x0004u
#define TTOS_PERM_VAULT_ENC   0x0008u

typedef struct ttos_stat {
    uint64_t size;        /* bytes                                  */
    uint64_t inode;       /* TTFS inode id, 0 for initrd entries     */
    uint32_t perms;       /* TTOS_PERM_*                            */
    uint8_t  type;        /* TTOS_FT_*                              */
    uint8_t  read_only;   /* 1 = initrd or protected                 */
    uint8_t  _pad[2];
} ttos_stat_t;
TTOS_STATIC_ASSERT(sizeof(ttos_stat_t) == 24, "ttos_stat_t must be 24 bytes");

typedef struct ttos_dirent {
    char     name[64];    /* NUL-terminated, max TTOS_NAME_MAX chars */
    uint64_t size;
    uint8_t  type;        /* TTOS_FT_*                              */
    uint8_t  _pad[7];
} ttos_dirent_t;
TTOS_STATIC_ASSERT(sizeof(ttos_dirent_t) == 80, "ttos_dirent_t must be 80 bytes");
