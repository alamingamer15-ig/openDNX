#ifndef DNL_ABI_LINUX_X86_64_SYSCALLS_H
#define DNL_ABI_LINUX_X86_64_SYSCALLS_H

/*
 * Linux x86-64 syscall numbers.
 * Source: Linux arch/x86/entry/syscalls/syscall_64.tbl.
 *
 * This header catalogs the first 60 syscall interfaces selected for DNX.
 * Defining a number does not mean its handler is implemented; see
 * docs/syscalls.md for the implementation status of every entry.
 */

#define DNL_LINUX_X86_64_NR_READ              0
#define DNL_LINUX_X86_64_NR_WRITE             1
#define DNL_LINUX_X86_64_NR_OPEN              2
#define DNL_LINUX_X86_64_NR_CLOSE             3
#define DNL_LINUX_X86_64_NR_STAT              4
#define DNL_LINUX_X86_64_NR_FSTAT             5
#define DNL_LINUX_X86_64_NR_LSTAT             6
#define DNL_LINUX_X86_64_NR_POLL              7
#define DNL_LINUX_X86_64_NR_LSEEK             8
#define DNL_LINUX_X86_64_NR_MMAP              9
#define DNL_LINUX_X86_64_NR_MPROTECT         10
#define DNL_LINUX_X86_64_NR_MUNMAP           11
#define DNL_LINUX_X86_64_NR_BRK              12
#define DNL_LINUX_X86_64_NR_RT_SIGACTION     13
#define DNL_LINUX_X86_64_NR_RT_SIGPROCMASK   14
#define DNL_LINUX_X86_64_NR_IOCTL            16
#define DNL_LINUX_X86_64_NR_PREAD64          17
#define DNL_LINUX_X86_64_NR_PWRITE64         18
#define DNL_LINUX_X86_64_NR_READV            19
#define DNL_LINUX_X86_64_NR_WRITEV           20
#define DNL_LINUX_X86_64_NR_ACCESS           21
#define DNL_LINUX_X86_64_NR_PIPE             22
#define DNL_LINUX_X86_64_NR_SCHED_YIELD      24
#define DNL_LINUX_X86_64_NR_DUP              32
#define DNL_LINUX_X86_64_NR_DUP2             33
#define DNL_LINUX_X86_64_NR_NANOSLEEP        35
#define DNL_LINUX_X86_64_NR_GETPID           39
#define DNL_LINUX_X86_64_NR_SOCKET           41
#define DNL_LINUX_X86_64_NR_CLONE            56
#define DNL_LINUX_X86_64_NR_FORK             57
#define DNL_LINUX_X86_64_NR_VFORK            58
#define DNL_LINUX_X86_64_NR_EXECVE           59
#define DNL_LINUX_X86_64_NR_EXIT             60
#define DNL_LINUX_X86_64_NR_WAIT4            61
#define DNL_LINUX_X86_64_NR_KILL             62
#define DNL_LINUX_X86_64_NR_UNAME            63
#define DNL_LINUX_X86_64_NR_FCNTL            72
#define DNL_LINUX_X86_64_NR_GETCWD           79
#define DNL_LINUX_X86_64_NR_CHDIR            80
#define DNL_LINUX_X86_64_NR_RENAME           82
#define DNL_LINUX_X86_64_NR_MKDIR            83
#define DNL_LINUX_X86_64_NR_RMDIR            84
#define DNL_LINUX_X86_64_NR_CREAT            85
#define DNL_LINUX_X86_64_NR_UNLINK           87
#define DNL_LINUX_X86_64_NR_CHMOD            90
#define DNL_LINUX_X86_64_NR_FCHMOD           91
#define DNL_LINUX_X86_64_NR_UMASK            95
#define DNL_LINUX_X86_64_NR_GETRLIMIT        97
#define DNL_LINUX_X86_64_NR_GETUID          102
#define DNL_LINUX_X86_64_NR_GETGID          104
#define DNL_LINUX_X86_64_NR_GETEUID         107
#define DNL_LINUX_X86_64_NR_GETEGID         108
#define DNL_LINUX_X86_64_NR_SETPGID         109
#define DNL_LINUX_X86_64_NR_GETPPID         110
#define DNL_LINUX_X86_64_NR_GETPGRP         111
#define DNL_LINUX_X86_64_NR_SETSID          112
#define DNL_LINUX_X86_64_NR_ARCH_PRCTL      158
#define DNL_LINUX_X86_64_NR_GETTID          186
#define DNL_LINUX_X86_64_NR_GETCPU          309
#define DNL_LINUX_X86_64_NR_TIME            201
#define DNL_LINUX_X86_64_NR_FUTEX           202
#define DNL_LINUX_X86_64_NR_GETDENTS64      217
#define DNL_LINUX_X86_64_NR_SET_TID_ADDRESS 218
#define DNL_LINUX_X86_64_NR_CLOCK_GETTIME   228
#define DNL_LINUX_X86_64_NR_EXIT_GROUP      231
#define DNL_LINUX_X86_64_NR_OPENAT          257
#define DNL_LINUX_X86_64_NR_PIPE2           293
#define DNL_LINUX_X86_64_NR_NEWFSTATAT      262
#define DNL_LINUX_X86_64_NR_FCHMODAT        268
#define DNL_LINUX_X86_64_NR_FACCESSAT       269
#define DNL_LINUX_X86_64_NR_SET_ROBUST_LIST 273
#define DNL_LINUX_X86_64_NR_DUP3            292
#define DNL_LINUX_X86_64_NR_INIT_MODULE     175
#define DNL_LINUX_X86_64_NR_DELETE_MODULE    176
#define DNL_LINUX_X86_64_NR_PRLIMIT64       302
#define DNL_LINUX_X86_64_NR_FINIT_MODULE    313
#define DNL_LINUX_X86_64_NR_SIGALTSTACK     131
#define DNL_LINUX_X86_64_NR_TKILL           200
#define DNL_LINUX_X86_64_NR_TGKILL          234
#define DNL_LINUX_X86_64_NR_GETRANDOM       318

#define DNL_LINUX_X86_64_SYSCALL_CATALOG_COUNT 60

#endif
