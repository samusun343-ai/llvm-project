#ifndef LLVM_LIBC_SRC_AIO_AIO_FSYNC_H
#define LLVM_LIBC_SRC_AIO_AIO_FSYNC_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct aiocb;
int aio_fsync(int op, struct aiocb *aiocbp);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_AIO_AIO_FSYNC_H
