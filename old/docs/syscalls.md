# Linux x86-64 syscall inventory

DNX uses Linux x86-64 syscall numbers for its userspace compatibility ABI.
This page tracks the first 60 syscall interfaces selected for the compatibility
target. A number in the ABI header is not proof that a handler exists.

## Current count

| Measure | Count |
|---|---:|
| Syscalls in the documented target set | **60** |
| Implemented syscall handlers | **30** |
| Explicitly present but unsupported (exit) | **1** |
| Not implemented yet | **29** |

Unsupported calls return -ENOSYS (-38). Do not treat a catalog entry
as available until its status changes to implemented and its behavior is tested.

## Implemented now (30)

| Syscall | Number | Current behavior / limitation |
|---|---:|---|
| read | 0 | Reads from COM1 for fd 0 or from the process VFS descriptor table. |
| write | 1 | Writes fd 1/2 to COM1 or writes to a VFS descriptor. |
| open | 2 | Opens a path through the RAM VFS. |
| close | 3 | Closes a process VFS descriptor. |
| stat | 4 | Gets path metadata using the current RAM VFS stat layout. |
| fstat | 5 | Gets descriptor metadata. |
| newfstatat | 262 | Supports AT_FDCWD and AT_EMPTY_PATH on descriptors; symlinks are not supported. |
| access | 21 | Supports F_OK existence checks; R_OK/W_OK/X_OK return EACCES because permission enforcement is not implemented. |
| lstat | 6 | Same as stat; no symlink support exists yet. |
| lseek | 8 | Seeks within a VFS descriptor. |
| sched_yield | 24 | Yields the current task to the scheduler. |
| nanosleep | 35 | Sleeps using scheduler ticks; signal interruption and remaining-time reporting are absent. |
| getpid | 39 | Returns the current process ID. |
| uname | 63 | Reports the Linux 7.2 compatibility identity. |
| mkdir | 83 | Creates a directory in the RAM VFS. |
| rmdir | 84 | Removes a directory in the RAM VFS. |
| creat | 85 | Creates/truncates a file through the VFS open path. |
| unlink | 87 | Removes a file from the RAM VFS. |
| getppid | 110 | Returns the current process's parent PID. |
| gettid | 186 | Returns the current thread ID. |
| getuid | 102 | Returns UID 0; all current userspace processes inherit the initial root credentials. |
| getgid | 104 | Returns GID 0; per-process credential changes are not implemented. |
| geteuid | 107 | Returns effective UID 0; credential-changing syscalls are not implemented. |
| getegid | 108 | Returns effective GID 0; credential-changing syscalls are not implemented. |
| getrlimit | 97 | Supports RLIMIT_NOFILE with the current 32-descriptor process limit. |
| prlimit64 | 302 | Supports read-only RLIMIT_NOFILE queries for the current process; changing limits is unsupported. |
| getdents64 | 217 | Reads directory entries from the RAM VFS. |
| clock_gettime | 228 | Supports CLOCK_MONOTONIC from the 100 Hz scheduler tick counter only. |
| exit_group | 231 | Terminates the current process; cleanup/reaping follows the process lifecycle. |
| getcpu | 309 | Returns the current logical CPU and NUMA node 0. |

These are early implementations, not a claim of complete Linux ABI conformance.
In particular, the console backend is COM1 rather than a complete TTY, and the
VFS is RAM-only with limited descriptor semantics.

## Remaining catalog entries (30: 29 unimplemented, 1 explicitly unsupported)

| Syscall | Number | Status |
|---|---:|---|
| poll | 7 | Not implemented |
| mmap | 9 | Not implemented |
| mprotect | 10 | Not implemented |
| munmap | 11 | Not implemented |
| brk | 12 | Not implemented |
| rt_sigaction | 13 | Not implemented |
| rt_sigprocmask | 14 | Not implemented |
| ioctl | 16 | Not implemented |
| pread64 | 17 | Not implemented |
| pwrite64 | 18 | Not implemented |
| readv | 19 | Not implemented |
| writev | 20 | Not implemented |

| pipe | 22 | Not implemented |
| dup | 32 | Not implemented |
| dup2 | 33 | Not implemented |
| socket | 41 | Not implemented |
| clone | 56 | Not implemented |
| fork | 57 | Not implemented |
| execve | 59 | Not implemented |
| exit | 60 | Explicit unsupported case; per-thread exit semantics are not ready. |
| wait4 | 61 | Not implemented |
| kill | 62 | Not implemented |
| fcntl | 72 | Not implemented |
| getcwd | 79 | Not implemented |
| chdir | 80 | Not implemented |
| rename | 82 | Not implemented |

| time | 201 | Not implemented |
| futex | 202 | Not implemented |
| set_tid_address | 218 | Not implemented |
| openat | 257 | Not implemented |\n
| newfstatat | 262 | Implemented; supports AT_FDCWD and AT_EMPTY_PATH on descriptors, with no symlink support. |


## Source locations

- ABI numbers: kernel/include/abi/linux_x86_64_syscalls.h
- Dispatcher and handlers: kernel/src/modules/syscall/syscall.c
- Architecture-specific syscall entry: kernel/src/arch/x86_64/syscall.c
  and kernel/src/arch/x86_64/syscall_entry.S

## Counting rule

The headline target count is the number of distinct Linux syscall interfaces
listed in the 60-entry catalog. The implemented count includes only calls
whose dispatcher path invokes a real handler. Aliases such as stat and
lstat are counted separately because Linux assigns them separate syscall
numbers. Unsupported catalog entries do not count as implemented.


## Additional implemented module syscalls (outside the 60-entry target set)

These Linux x86-64 syscall numbers are implemented separately from the original
60-entry inventory above:

| Syscall | Number | Current behavior / limitation |
|---|---:|---|
| init_module | 175 | Copies an ELF module image from user memory and loads it through the DNX module manager. Image size is limited to 512 KiB; non-empty module parameter strings are unsupported. |
| delete_module | 176 | Unloads a named module when its reference count is zero. Only flags == 0 is supported. |
| finit_module | 313 | Reads a module image from an open regular VFS descriptor, restores its original offset, then loads it. Flags must be 0 and module parameters must be empty; the current RAM VFS file-size limit is 4 KiB. |

**Security limitation:** DNX does not yet implement Linux capabilities or a
complete credentials model. All current userspace processes use UID/GID 0.
Only load trusted kernel modules in controlled test environments.

## Additional implemented permission syscalls (outside the 60-entry target set)

These Linux x86-64 interfaces are implemented separately from the original
60-entry inventory:

| Syscall | Number | Current behavior / limitation |
|---|---:|---|
| chmod | 90 | Updates inode permission and special bits in the RAM VFS. Ownership and permission enforcement are not implemented. |
| fchmod | 91 | Updates mode through an open descriptor. |
| umask | 95 | Stores a per-process creation mask and applies it to newly created files and directories. |
| fchmodat | 268 | Supports AT_FDCWD paths; directory-FD-relative lookup is not implemented. |

The current VFS has no symlink support. The fchmodat AT_SYMLINK_NOFOLLOW flag
is therefore accepted without changing lookup behavior. Permission bits are
stored and reported by stat, but they are not yet enforced by open/read/write.
