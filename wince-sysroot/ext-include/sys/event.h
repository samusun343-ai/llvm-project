/* sys/event.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * kqueue/kevent [Emulated].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_SYS_EVENT_H
#define WINCE_EXT_SYS_EVENT_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>
/* Emulated over the epoll readiness engine.  EVFILT_READ/WRITE,
 * TIMER, VNODE (stat polling), PROC (child exit/stop), SIGNAL
 * (consumable signals), USER (NOTE_TRIGGER latch). */
struct kevent {
  uintptr_t ident;
  short filter;
  unsigned short flags;
  unsigned int fflags;
  intptr_t data;
  void *udata;
};
#define EVFILT_READ (-1)
#define EVFILT_WRITE (-2)
#define EVFILT_AIO (-3)
#define EVFILT_VNODE (-4)
#define EVFILT_PROC (-5)
#define EVFILT_SIGNAL (-6)
#define EVFILT_TIMER (-7)
#define EVFILT_USER (-10)
#define EV_ADD 0x0001
#define EV_DELETE 0x0002
#define EV_ENABLE 0x0004
#define EV_DISABLE 0x0008
#define EV_ONESHOT 0x0010
#define EV_CLEAR 0x0020
#define EV_RECEIPT 0x0040
#define EV_DISPATCH 0x0080
#define EV_EOF 0x8000
#define EV_ERROR 0x4000
#define NOTE_DELETE 0x00000001
#define NOTE_WRITE 0x00000002
#define NOTE_EXTEND 0x00000004
#define NOTE_ATTRIB 0x00000008
#define NOTE_LINK 0x00000010
#define NOTE_RENAME 0x00000020
#define NOTE_REVOKE 0x00000040
#define NOTE_EXIT 0x80000000
#define NOTE_FORK 0x40000000
#define NOTE_EXEC 0x20000000
#define NOTE_SIGNAL 0x08000000
#define NOTE_SECONDS 0x00000001
#define NOTE_USECONDS 0x00000002
#define NOTE_NSECONDS 0x00000004
#define NOTE_ABSOLUTE 0x00000008
#define NOTE_TRIGGER 0x01000000
#define EV_SET(kevp, a, b, c, d, e, f) do { \
  struct kevent *_k = (kevp); _k->ident = (a); _k->filter = (b); \
  _k->flags = (c); _k->fflags = (d); _k->data = (e); _k->udata = (f); \
} while (0)
int kqueue(void);
int kevent(int kq, const struct kevent *changelist, int nchanges,
           struct kevent *eventlist, int nevents,
           const struct timespec *timeout);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_SYS_EVENT_H */
