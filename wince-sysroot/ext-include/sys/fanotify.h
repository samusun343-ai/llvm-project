/* sys/fanotify.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * fanotify [Partial, stat polling + permission channel].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_SYS_FANOTIFY_H
#define WINCE_EXT_SYS_FANOTIFY_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* Marks over stat polling for notify events; permission events
 * are answered through the fd for opens through this libc, with a
 * bounded wait after which the open is denied. */
#define FAN_ACCESS 0x00000001
#define FAN_MODIFY 0x00000002
#define FAN_CLOSE_WRITE 0x00000008
#define FAN_CLOSE_NOWRITE 0x00000010
#define FAN_OPEN 0x00000020
#define FAN_Q_OVERFLOW 0x00004000
#define FAN_OPEN_PERM 0x00010000
#define FAN_ACCESS_PERM 0x00020000
#define FAN_ONDIR 0x40000000
#define FAN_EVENT_ON_CHILD 0x08000000
#define FAN_CLOEXEC 0x00000001
#define FAN_NONBLOCK 0x00000002
#define FAN_CLASS_NOTIF 0x00000000
#define FAN_CLASS_CONTENT 0x00000004
#define FAN_CLASS_PRE_CONTENT 0x00000008
#define FAN_MARK_ADD 0x00000001
#define FAN_MARK_REMOVE 0x00000002
#define FAN_MARK_DONT_FOLLOW 0x00000004
#define FAN_MARK_ONLYDIR 0x00000008
#define FAN_MARK_MOUNT 0x00000010
#define FAN_MARK_IGNORED_MASK 0x00000020
#define FAN_MARK_FLUSH 0x00000080
#define FAN_ALLOW 0x01
#define FAN_DENY 0x02
struct fanotify_event_metadata {
  uint32_t event_len;
  uint8_t vers;
  uint8_t reserved;
  uint16_t metadata_len;
  uint64_t mask;
  int fd;
  int pid;
};
struct fanotify_response {
  int fd;
  uint32_t response;
};
int fanotify_init(unsigned flags, unsigned event_f_flags);
int fanotify_mark(int fanotify_fd, unsigned flags, uint64_t mask,
                  int dirfd, const char *pathname);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_SYS_FANOTIFY_H */
