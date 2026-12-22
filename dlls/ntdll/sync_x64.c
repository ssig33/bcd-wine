/*
 * madeira-bcd: x64 bodies for ntdll's SRW lock and critical-section exports
 * (tools/patch-wine-ntdll-sync.py; shipped as ntdll-sync.dll, mapped instead
 * of ntdll.dll unless env.MADEIRA_NTDLL_SYNC = 0).
 *
 * An x64 caller of an ARM64EC export leaves the emulator for the native body
 * and comes back after it. These bodies take the uncontended paths in x64
 * code -- one lock cmpxchg on the lock word, the protocol of the native
 * functions in sync.c -- and jump to the native function for every other case,
 * or to RtlWakeAddressSingle / RtlWakeAddressAll when a release must wake.
 * lld uses EXP+#<export> as the export's x64 thunk when an object defines it
 * and still redirects ARM64EC callers to the native bodies.
 *
 * SRW lock word (struct srw_lock in sync.c): bits 0-15 exclusive_waiters (bit 0
 * held exclusive, bits 1-14 twice the exclusive waiter count, bit 15 shared
 * waiters parked), bits 16-31 owners.
 *
 * RTL_CRITICAL_SECTION: LockCount at 8 (-1 free, else the owner's levels - 1
 * plus the waiters), RecursionCount at 12, OwningThread at 16; the thread id
 * is the TEB's ClientId.UniqueThread, %gs:0x48. A section nobody else holds or
 * waits for is entered and left here; everything else is the native code's.
 *
 * madeira_sync_x64_off (set by the unix loader for env.MADEIRA_NTDLL_SYNC =
 * native) sends every call straight to the native body. It is read from the
 * image's .data, which is the copy x64 code sees; native code never reads it.
 */

#if 0
#pragma makedep arm64ec_x64
#endif

#ifdef __arm64ec_x64__

#include "wine/asm.h"

__ASM_GLOBAL_FUNC( "EXP+#RtlTryAcquireSRWLockExclusive",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl (%rcx),%eax\n"
                   "1:\ttestl $0xffff0000,%eax\n\t"      /* owners: taken */
                   "jnz 2f\n\t"
                   "movl %eax,%edx\n\t"
                   "orl $0x10001,%edx\n\t"               /* owners = 1, held */
                   "lock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 1b\n\t"
                   "movl $1,%eax\n\t"
                   "ret\n"
                   "2:\txorl %eax,%eax\n\t"
                   "ret\n"
                   "9:\tjmp \"#RtlTryAcquireSRWLockExclusive\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlTryAcquireSRWLockShared",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl (%rcx),%eax\n"
                   "1:\ttestl $0xffff,%eax\n\t"          /* held, exclusive waiters or parked */
                   "jnz 2f\n\t"
                   "leal 0x10000(%rax),%edx\n\t"         /* ++owners */
                   "lock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 1b\n\t"
                   "movl $1,%eax\n\t"
                   "ret\n"
                   "2:\txorl %eax,%eax\n\t"
                   "ret\n"
                   "9:\tjmp \"#RtlTryAcquireSRWLockShared\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlAcquireSRWLockExclusive",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "xorl %eax,%eax\n\t"                  /* only a free word nobody waits on */
                   "movl $0x10001,%edx\n\t"
                   "lock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 9f\n\t"
                   "ret\n"
                   "9:\tjmp \"#RtlAcquireSRWLockExclusive\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlAcquireSRWLockShared",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl (%rcx),%eax\n"
                   "1:\ttestl $0xffff,%eax\n\t"
                   "jnz 9f\n\t"
                   "leal 0x10000(%rax),%edx\n\t"
                   "lock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 1b\n\t"
                   "ret\n"
                   "9:\tjmp \"#RtlAcquireSRWLockShared\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlReleaseSRWLockExclusive",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl (%rcx),%eax\n"
                   "1:\ttestl $1,%eax\n\t"               /* not held exclusive: native reports it */
                   "jz 9f\n\t"
                   "movl %eax,%edx\n\t"
                   "andl $0x7ffe,%edx\n\t"               /* exclusive waiters left? */
                   "jz 2f\n\t"                           /* none: the word becomes 0 */
                   "movl %eax,%edx\n\t"
                   "andl $0xfffe,%edx\n"                 /* keep the waiters and the parked flag */
                   "2:\tlock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 1b\n\t"
                   "testl %edx,%edx\n\t"
                   "jnz 3f\n\t"
                   "testl $0x8000,%eax\n\t"              /* shared waiters were parked */
                   "jnz 4f\n\t"
                   "ret\n"
                   "3:\taddq $2,%rcx\n\t"                /* one exclusive waiter, on &owners */
                   "jmp \"#RtlWakeAddressSingle\"\n"
                   "4:\tjmp \"#RtlWakeAddressAll\"\n"
                   "9:\tjmp \"#RtlReleaseSRWLockExclusive\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlReleaseSRWLockShared",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl (%rcx),%eax\n"
                   "1:\ttestl $1,%eax\n\t"               /* held exclusive: native reports it */
                   "jnz 9f\n\t"
                   "cmpl $0x10000,%eax\n\t"              /* no owners: native reports it */
                   "jb 9f\n\t"
                   "leal -0x10000(%rax),%edx\n\t"        /* --owners */
                   "lock cmpxchgl %edx,(%rcx)\n\t"
                   "jnz 1b\n\t"
                   "cmpl $0x10000,%edx\n\t"              /* owners left */
                   "jae 2f\n\t"
                   "testl $0x7ffe,%edx\n\t"              /* the last one out wakes an exclusive waiter */
                   "jnz 3f\n"
                   "2:\tret\n"
                   "3:\taddq $2,%rcx\n\t"
                   "jmp \"#RtlWakeAddressSingle\"\n"
                   "9:\tjmp \"#RtlReleaseSRWLockShared\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlEnterCriticalSection",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl $-1,%eax\n\t"
                   "xorl %edx,%edx\n\t"
                   "lock cmpxchgl %edx,8(%rcx)\n\t"      /* LockCount -1 -> 0: free, ours now */
                   "jnz 1f\n\t"
                   "movl %gs:0x48,%eax\n\t"              /* GetCurrentThreadId() */
                   "movq %rax,16(%rcx)\n\t"              /* OwningThread */
                   "movl $1,12(%rcx)\n\t"                /* RecursionCount */
                   "xorl %eax,%eax\n\t"
                   "ret\n"
                   "1:\tmovl %gs:0x48,%eax\n\t"
                   "cmpq %rax,16(%rcx)\n\t"              /* ours already: one level deeper */
                   "jne 9f\n\t"
                   "lock incl 8(%rcx)\n\t"
                   "incl 12(%rcx)\n\t"
                   "xorl %eax,%eax\n\t"
                   "ret\n"
                   "9:\tjmp \"#RtlEnterCriticalSection\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlTryEnterCriticalSection",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl $-1,%eax\n\t"
                   "xorl %edx,%edx\n\t"
                   "lock cmpxchgl %edx,8(%rcx)\n\t"
                   "jnz 1f\n\t"
                   "movl %gs:0x48,%eax\n\t"
                   "movq %rax,16(%rcx)\n\t"
                   "movl $1,12(%rcx)\n\t"
                   "movl $1,%eax\n\t"
                   "ret\n"
                   "1:\tmovl %gs:0x48,%eax\n\t"
                   "cmpq %rax,16(%rcx)\n\t"
                   "jne 2f\n\t"
                   "lock incl 8(%rcx)\n\t"
                   "incl 12(%rcx)\n\t"
                   "movl $1,%eax\n\t"
                   "ret\n"
                   "2:\txorl %eax,%eax\n\t"              /* another thread has it */
                   "ret\n"
                   "9:\tjmp \"#RtlTryEnterCriticalSection\"" )

__ASM_GLOBAL_FUNC( "EXP+#RtlLeaveCriticalSection",
                   "cmpl $0,madeira_sync_x64_off(%rip)\n\t"
                   "jne 9f\n\t"
                   "movl 12(%rcx),%eax\n\t"              /* RecursionCount */
                   "cmpl $1,%eax\n\t"
                   "jl 9f\n\t"                           /* not held: native reports it */
                   "jne 2f\n\t"
                   "cmpl $0,8(%rcx)\n\t"                 /* LockCount 0: nobody waits */
                   "jne 9f\n\t"                          /* else native leaves and wakes one */
                   "movq 16(%rcx),%rdx\n\t"
                   "movl $0,12(%rcx)\n\t"                /* RecursionCount, OwningThread = 0, */
                   "movq $0,16(%rcx)\n\t"
                   "xorl %eax,%eax\n\t"
                   "movl $-1,%r8d\n\t"
                   "lock cmpxchgl %r8d,8(%rcx)\n\t"      /* then LockCount 0 -> -1: free */
                   "jnz 3f\n\t"
                   "ret\n"
                   "2:\tdecl %eax\n\t"                   /* one level less */
                   "movl %eax,12(%rcx)\n\t"
                   "lock decl 8(%rcx)\n\t"
                   "xorl %eax,%eax\n\t"
                   "ret\n"
                   "3:\tmovq %rdx,16(%rcx)\n\t"          /* a waiter came: as it was, */
                   "movl $1,12(%rcx)\n"                  /* and native leaves and wakes it */
                   "9:\tjmp \"#RtlLeaveCriticalSection\"" )

#endif  /* __arm64ec_x64__ */
