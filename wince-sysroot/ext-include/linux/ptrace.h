/* linux/ptrace.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * ptrace request numbers [Partial, cooperative agent].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_PTRACE_H
#define WINCE_EXT_LINUX_PTRACE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Cooperative debug agent: the tracee must link this libc (broker
 * and spawned children do).  PEEK/POKE see real tracee memory via
 * the agent; GETREGS reports the last checkpoint context
 * (sp/lr/pc, other registers zero); SINGLESTEP/SYSCALL stop at the
 * next libc checkpoint, not the next instruction.  Attaching to a
 * foreign process fails ESRCH. */
#define PTRACE_TRACEME 0
#define PTRACE_PEEKTEXT 1
#define PTRACE_PEEKDATA 2
#define PTRACE_PEEKUSR 3
#define PTRACE_POKETEXT 4
#define PTRACE_POKEDATA 5
#define PTRACE_POKEUSR 6
#define PTRACE_CONT 7
#define PTRACE_KILL 8
#define PTRACE_SINGLESTEP 9
#define PTRACE_GETREGS 12
#define PTRACE_SETREGS 13
#define PTRACE_ATTACH 16
#define PTRACE_DETACH 17
#define PTRACE_SYSCALL 24
#define PTRACE_SEIZE 0x4206
#define PTRACE_INTERRUPT 0x4207
struct user_regs {
  unsigned long uregs[18]; /* r0..r12, sp, lr, pc, cpsr, orig_r0 */
};

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_PTRACE_H */
