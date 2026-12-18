#ifndef LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_INIT_H
#define LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_INIT_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int fanotify_init(unsigned flags, unsigned event_f_flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_FANOTIFY_FANOTIFY_INIT_H
