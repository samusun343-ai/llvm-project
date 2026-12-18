/* sys/clone.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * clone [Native thread / broker child].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_SYS_CLONE_H
#define WINCE_EXT_SYS_CLONE_H
#ifdef __cplusplus
extern "C" {
#endif

#include <sys/namespace.h>
/* clone(CLONE_VM|CLONE_THREAD) is a real thread (the supplied
 * stack is a size hint; the thread runs on its own CE stack).
 * clone() without CLONE_VM is a broker child calling fn(arg) by
 * address in the same executable image: arg is by value and must
 * not point into parent heap/stack.  CLONE_NEW* route to the
 * namespace layer. */
int clone(int (*fn)(void *), void *stack, int flags, void *arg, ...);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_SYS_CLONE_H */
