/* sys/mount.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * mount/umount [Emulated, path layer].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_SYS_MOUNT_H
#define WINCE_EXT_SYS_MOUNT_H
#ifdef __cplusplus
extern "C" {
#endif

/* Virtual mount table in the path layer: every path resolution
 * through this libc is rewritten through the longest matching
 * mountpoint.  Bind mounts alias directories, tmpfs/ramfs are temp
 * directories, proc/sysfs/devpts are populated synthetic
 * directories, MS_RDONLY is enforced at open.  The table persists
 * per session so spawned children inherit it.  Foreign processes
 * see the underlying tree (stated limit). */
#define MS_RDONLY 1
#define MS_NOSUID 2
#define MS_NODEV 4
#define MS_NOEXEC 8
#define MS_SYNCHRONOUS 16
#define MS_REMOUNT 32
#define MS_MANDLOCK 64
#define MS_DIRSYNC 128
#define MS_NOATIME 1024
#define MS_NODIRATIME 2048
#define MS_BIND 4096
#define MS_MOVE 8192
#define MS_REC 16384
#define MS_SILENT 32768
#define MS_PRIVATE (1 << 18)
#define MS_SLAVE (1 << 19)
#define MS_SHARED (1 << 20)
#define MS_RELATIME (1 << 21)
#define MNT_FORCE 1
#define MNT_DETACH 2
#define MNT_EXPIRE 4
#define UMOUNT_NOFOLLOW 8
int mount(const char *source, const char *target, const char *fstype,
          unsigned long flags, const void *data);
int umount(const char *target);
int umount2(const char *target, int flags);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_SYS_MOUNT_H */
