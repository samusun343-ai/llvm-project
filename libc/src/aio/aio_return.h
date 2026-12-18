#ifndef LLVM_LIBC_SRC_AIO_AIO_RETURN_H
#define LLVM_LIBC_SRC_AIO_AIO_RETURN_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct aiocb;
long aio_return(struct aiocb *aiocbp);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_AIO_AIO_RETURN_H
