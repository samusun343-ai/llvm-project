#ifndef LLVM_LIBC_SRC_AIO_AIO_ERROR_H
#define LLVM_LIBC_SRC_AIO_AIO_ERROR_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct aiocb;
int aio_error(const struct aiocb *aiocbp);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_AIO_AIO_ERROR_H
