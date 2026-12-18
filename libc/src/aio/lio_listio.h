#ifndef LLVM_LIBC_SRC_AIO_LIO_LISTIO_H
#define LLVM_LIBC_SRC_AIO_LIO_LISTIO_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct aiocb;
struct sigevent;
int lio_listio(int mode, struct aiocb *const list[], int nent, struct sigevent *sig);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_AIO_LIO_LISTIO_H
