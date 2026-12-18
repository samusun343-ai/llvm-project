/* linux/landlock.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * landlock [Partial, path layer].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_LANDLOCK_H
#define WINCE_EXT_LINUX_LANDLOCK_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* Path-beneath rules enforced at open through this libc.
 * Foreign processes are not restricted (stated limit). */
#define LANDLOCK_CREATE_RULESET_VERSION 1
#define LANDLOCK_RULE_PATH_BENEATH 1
#define LANDLOCK_ACCESS_FS_EXECUTE (1ULL << 0)
#define LANDLOCK_ACCESS_FS_WRITE_FILE (1ULL << 1)
#define LANDLOCK_ACCESS_FS_READ_FILE (1ULL << 2)
#define LANDLOCK_ACCESS_FS_READ_DIR (1ULL << 3)
#define LANDLOCK_ACCESS_FS_REMOVE_DIR (1ULL << 4)
#define LANDLOCK_ACCESS_FS_REMOVE_FILE (1ULL << 5)
#define LANDLOCK_ACCESS_FS_MAKE_CHAR (1ULL << 6)
#define LANDLOCK_ACCESS_FS_MAKE_DIR (1ULL << 7)
#define LANDLOCK_ACCESS_FS_MAKE_REG (1ULL << 8)
#define LANDLOCK_ACCESS_FS_MAKE_SOCK (1ULL << 9)
#define LANDLOCK_ACCESS_FS_MAKE_FIFO (1ULL << 10)
#define LANDLOCK_ACCESS_FS_MAKE_SYM (1ULL << 11)
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 12)
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 13)
struct landlock_ruleset_attr { uint64_t handled_access_fs; };
struct landlock_path_beneath_attr {
  uint64_t allowed_access;
  int parent_fd;
} __attribute__((packed));
int landlock_create_ruleset(const struct landlock_ruleset_attr *attr,
                            unsigned size, unsigned flags);
int landlock_add_rule(int ruleset_fd, int rule_type,
                      const void *rule_attr, unsigned flags);
int landlock_restrict_self(int ruleset_fd, unsigned flags);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_LANDLOCK_H */
