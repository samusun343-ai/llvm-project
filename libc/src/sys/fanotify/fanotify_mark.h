#ifndef LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_MARK_H
#define LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_MARK_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int fanotify_mark(int fanotify_fd, unsigned flags, unsigned long long mask, int dirfd, const char *pathname);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_MARK_H
