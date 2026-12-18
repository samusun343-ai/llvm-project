#ifndef LLVM_LIBC_SRC_AIO_AIO_SUSPEND_H
#define LLVM_LIBC_SRC_AIO_AIO_SUSPEND_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct aiocb;
struct timespec;
int aio_suspend(const struct aiocb *const list[], int nent, const struct timespec *timeout);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_AIO_AIO_SUSPEND_H
