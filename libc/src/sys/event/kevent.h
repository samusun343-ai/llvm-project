#ifndef LLVM_LIBC_SRC_SYS_EVENT_KEVENT_H
#define LLVM_LIBC_SRC_SYS_EVENT_KEVENT_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct kevent;
struct timespec;
int kevent(int kq, const struct kevent *changelist, int nchanges, struct kevent *eventlist, int nevents, const struct timespec *timeout);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_EVENT_KEVENT_H
