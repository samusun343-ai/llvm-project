#ifndef LLVM_LIBC_SRC_SYS_MOUNT_MOUNT_H
#define LLVM_LIBC_SRC_SYS_MOUNT_MOUNT_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int mount(const char *source, const char *target, const char *fstype, unsigned long flags, const void *data);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_MOUNT_MOUNT_H
