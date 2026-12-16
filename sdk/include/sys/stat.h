#pragma once
#include <stddef.h>
struct stat { unsigned long st_dev, st_ino, st_nlink; unsigned st_mode, st_uid, st_gid, __pad0; unsigned long st_rdev; long st_size, st_blksize, st_blocks; long st_atime_, st_atime_ns, st_mtime_, st_mtime_ns, st_ctime_, st_ctime_ns; long __unused[3]; };
#define S_ISDIR(m) (((m) & 0170000) == 0040000)
#define S_ISREG(m) (((m) & 0170000) == 0100000)
#define S_ISFIFO(m) (((m) & 0170000) == 0010000)
#define S_ISCHR(m) (((m) & 0170000) == 0020000)
int stat(const char *, struct stat *);
int fstat(int, struct stat *);
int mkdir(const char *, unsigned);
