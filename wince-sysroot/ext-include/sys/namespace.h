/* sys/namespace.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * unshare/setns [Partial, descriptor].  clone() is declared in sched.h extensions below.
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_SYS_NAMESPACE_H
#define WINCE_EXT_SYS_NAMESPACE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Namespace descriptors over this layer's registries (mount
 * snapshot, UTS hostname, pid/net/user/ipc identity inherited by
 * children).  Isolation is exactly as strong as those registries;
 * it is not kernel isolation. */
#define CLONE_VM 0x00000100
#define CLONE_FS 0x00000200
#define CLONE_FILES 0x00000400
#define CLONE_SIGHAND 0x00000800
#define CLONE_THREAD 0x00010000
#define CLONE_NEWNS 0x00020000
#define CLONE_PARENT_SETTID 0x00100000
#define CLONE_CHILD_CLEARTID 0x00200000
#define CLONE_CHILD_SETTID 0x01000000
#define CLONE_NEWCGROUP 0x02000000
#define CLONE_NEWUTS 0x04000000
#define CLONE_NEWIPC 0x08000000
#define CLONE_NEWUSER 0x10000000
#define CLONE_NEWPID 0x20000000
#define CLONE_NEWNET 0x40000000
int unshare(int flags);
int setns(int fd, int nstype);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_SYS_NAMESPACE_H */
