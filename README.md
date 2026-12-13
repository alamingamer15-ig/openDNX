# openDNX

> **Domain clarification:** Please don't confuse this project with [opendnx.com](https://opendnx.com/). We do not own or operate that domain; it is owned by OpenDNS. This project is independent and is not affiliated with the domain or its owner.

Also openDNX is not a registered trademark of mine. if someone occupies it. This project is not related nor associated with it.

openDNX is a Kernel in development :)
So far I am at syscalls and stuff.

An independent operating-system kernel project.

Copyright 2026 (C) alamingamer15-ig or Alamin and contributors

Code inspiration: Linux Kernel (at kernel.org or Linus's kernel repository)

## Drivers and compatibility

The project is Linux-first at the userspace ABI level. Its initial in-tree
x86-64 hardware drivers include a polling 8250/16550 UART (`ttyS0`) used by
the kernel console and basic Linux console syscalls, plus a polling PS/2
keyboard (`keyboard0`) with basic set-1 key translation. These are native
openDNX drivers, not ports of Linux serial8250 or i8042/atkbd, and do not imply
general Linux driver compatibility. Any reuse or port of upstream driver code
must preserve its original copyright and license notices and comply with the
applicable license. See [docs/drivers.md](docs/drivers.md) for the compatibility
roadmap.

The long-term reliability goal is fault containment: a failed driver or
userspace component should not automatically take down the kernel. That
requires isolation boundaries and recovery paths; it is not a guarantee against
kernel bugs, compromised kernel code, or hardware failure.

## Linux kernel module compatibility

The x86_64 kernel now has an initial in-kernel ELF64 relocatable-module
manager. It validates `.ko` images, allocates and maps module sections,
applies a bounded set of x86-64 RELA relocations, resolves explicitly exported
DNX kernel symbols, applies section permissions with W^X enforcement, checks
already-loaded dependencies, and supports module init/exit callbacks,
references, inspection, and unloading. Linux x86-64 `init_module` (175),
`finit_module` (313) and `delete_module` (176) syscall wrappers are present,
with a 512 KiB image limit. Module loading accepts a bounded scalar parameter
subset: `bool`, `int`, `uint`, `long` and `ulong` values passed as
space-separated `name=value` tokens.

This is an early DNX module ABI, **not general Linux driver compatibility**.
Only explicitly exported DNX symbols are available to modules. The current
source-level compatibility subset includes legacy-PIC IRQ registration,
spinlocks, PCI driver registration and matching, assigned BAR access, MMIO
accessors, coherent/direct DMA wrappers, single-worker workqueues, and basic completions. It does not provide the Linux
binary device-model ABI, BAR assignment, bridge-aware PCI enumeration, MSI/
MSI-X, IOMMU or scatter-gather DMA, IRQ domains/MSI/MSI-X, delayed work, timeout waits, module signatures,
or a generated built-in `Module.symvers` CRC database. Modules using
`CONFIG_MODVERSIONS` cannot import built-in symbols until matching CRCs are
generated for the exact exported interfaces. Userspace `insmod`/`modprobe`
tools and automatic dependency loading are not included. The RAM VFS file-size
limit also constrains `finit_module` images. All current userspace processes
still run with UID/GID 0, so module loading is only appropriate in trusted
test environments. Module images execute with kernel privilege and must not
be loaded from untrusted sources.
The loader is x86_64-only and currently uses a bounded 16 MiB module mapping
arena. See [docs/module-loading.md](docs/module-loading.md) for supported
relocations, APIs, compatibility boundaries, and the storage-driver roadmap.

## Current direction

- Architectures: x86_64, i686 (32-bit x86), and AArch64 (arm64). No ARMv7 target.
- Kernel languages: C and assembly for the existing core; C++23 is enabled for the x86_64 ELF loader.
- Kernel design: modular monolithic.
- Compatibility goal: Linux userspace first, with Linux driver compatibility treated as a separate and substantially larger project.
- Boot: GRUB 2 with Multiboot2 for x86_64 and i686; native AArch64 Image-header entry for AArch64.
- Recovery direction: Kernel Recovery System (KRS), a planned fault-containment and userspace-recovery subsystem. KRS is not implemented yet.

## Kernel implementation status

The x86_64 port is the primary implementation target and currently has working
kernel foundations beyond the initial boot path:

- **CPU and privilege levels:** GDT/TSS setup, interrupt/exception entry, and
  Ring 3 entry. QEMU smoke tests confirm execution of code at CPL 3.
- **Memory management:** physical and virtual memory foundations, per-process
  address spaces, demand-zero page-fault handling, and NX protection for user
  data/stack mappings when supported by the CPU. The physical allocator and
  kernel heap are still early implementations, not production-grade allocators.
- **Task scheduling:** preemptive priority-based scheduling, context switching,
  task blocking/wakeup, mutexes, and wait queues. Threads can be created and
  managed within a process.
- **Process management:** process creation, parent/child relationships,
  termination, waiting, and reaping. A freestanding C++23 ELF64 loader validates
  static x86_64 executables, maps `PT_LOAD` segments, zero-fills BSS, enforces
  W^X, and builds an initial user stack.
- **User-memory boundary:** checked user-range validation and
  `copy_from_user` / `copy_to_user` operations, with QEMU smoke-test coverage.
- **Device management:** a bounded device registry with unique names, generated
  IDs, device classes, driver operation tables, reference-safe lookup, and
  unregister lifecycle. This is registry infrastructure, not a broad driver
  framework or driver isolation system.
- **Kernel objects and IPC:** initial typed kernel objects, reference counting,
  generation-tagged handle tables, bounded IPC ports, event objects, timers,
  spinlocks, and reader/writer locks. These are foundational primitives; their
  complete SMP-safe integration and userspace-facing APIs remain unfinished.
- **Memory allocator improvements:** byte-oriented physical-page bitmap scanning
  and in-place kernel-heap shrinking/growth are implemented, with a heap resize
  self-test.

### SMP status

An initial x86_64 SMP bring-up foundation is present:

- CPU-local state and per-CPU GDT/TSS setup.
- ACPI MADT CPU discovery.
- Local APIC initialization and INIT/SIPI application-processor startup.
- AP startup trampoline and per-AP kernel stacks.
- A separate SMP module at `kernel/src/modules/smp/`, exposed through
  `kernel/include/modules/smp.h`.
- Reschedule IPI handling and an atomic CPU-placement helper that considers
  online CPUs and affinity masks.

This is **SMP bring-up, not a finished multicore scheduler**. Application
processors can be brought online and enter the AP idle path, but the project
still needs per-CPU run queues, actual task dispatch across CPUs, load balancing,
work stealing, safe task migration, and broader locking/lifetime audits.
TLB shootdowns and concurrent memory-management paths also need further work.
The current local-APIC implementation uses xAPIC and does not support x2APIC.
SMP is currently an x86_64 feature; i686 and AArch64 are not yet SMP-equivalent.

### Linux x86_64 syscall module

The syscall handlers live under kernel/src/modules/syscall/; the x86-64
entry/CPU setup remains architecture-specific. DNX currently documents a
60-entry Linux x86-64 syscall target set. **22 handlers are implemented**;
exit is an explicit unsupported case, and the other 37 catalogued calls
remain unimplemented. Defining a syscall number does not imply that its
handler is available.

Implemented calls: read (0), write (1), open (2), close (3), stat (4),
fstat (5), lstat (6), lseek (8), sched_yield (24), nanosleep (35),
getpid (39), uname (63), mkdir (83), rmdir (84), creat (85), unlink (87),
getppid (110), gettid (186), getdents64 (217), clock_gettime (228),
exit_group (231), and getcpu (309).

The current implementations have limitations: console I/O uses COM1,
clock_gettime supports CLOCK_MONOTONIC only, nanosleep uses the 100 Hz
scheduler tick, and the VFS is RAM-only. Unsupported calls return
-ENOSYS (-38). UID/GID calls await a credentials model; exit awaits
per-thread termination semantics.

See [docs/syscalls.md](docs/syscalls.md) for the complete 60-entry inventory,
Linux syscall numbers, implementation statuses, and current limitations.

### Virtual filesystem and RAM filesystem

The initial VFS is implemented in `kernel/src/fs/vfs.c`, with its API in
`kernel/include/fs/vfs.h`. It provides an in-memory root with `/tmp`,
`/dev`, `/proc`, `/home`, and `/etc`, regular files, directories,
pathname lookup, per-process file descriptor tables, and descriptor cleanup
during process teardown.

The initial Linux x86_64 filesystem syscall subset includes `open` (2),
`close` (3), `stat` (4), `fstat` (5), `lstat` (6), `lseek` (8),
`mkdir` (83), `rmdir` (84), `creat` (85), `unlink` (87), and
`getdents64` (217), plus file-backed `read` (0) and `write` (1).

This is RAM-only: contents disappear on reboot and each regular file is
currently limited to 4096 bytes. Symlinks, hard links, mounts, permission
enforcement, block devices, persistent storage, and complete Linux descriptor
semantics remain future work. The kernel boot self-test exercises file
creation, read/write, seeking, stat, directory creation/removal, and unlink.

### Ring 3 is not the same as userspace

Ring 3 describes the CPU's unprivileged execution level. The kernel can enter
Ring 3 and run a test program, but that does **not** mean a complete userspace
environment exists. The syscall interface, VFS, file descriptors, standard
runtime/libraries, and user-space shell are not implemented yet. The ELF loader
currently supports static x86_64 `ET_EXEC` images only; dynamic linking,
relocations, interpreters, and complete argument/environment setup remain
future work.

The current implementation is still early OS development, not a Linux-equivalent
kernel. Full SMP scheduling, robust TLB shootdowns, a scalable physical-memory
allocator, dynamically expanding kernel heap, complete device-driver
infrastructure, syscall/VFS/userspace support, and broad architecture feature
parity remain future work.

## Kernel Recovery System (KRS) — planned

"If the ship is going down. I'm not going down with the ship" - Prob* the caption

"If the ship went down. I'm fixing the ship not going down with it" - prob the captain🗣️🔥🔥

The design goal is to keep recoverable failures in userspace or drivers from
forcing a whole-system shutdown:

1. Detect and contain a failed process or service.
2. Restart the affected component, or rebuild userspace from a known-good
   root filesystem / initramfs image when a wider recovery is needed.
3. Preserve recovery metadata such as executable paths, arguments, environment,
   service dependencies, mount configuration, and persistent-data locations.
4. Keep the recovery coordinator and its required resources independent of the
   userspace being recovered.

A snapshot should not rely only on raw virtual or physical addresses: those
addresses may no longer be valid after teardown or reload. Recovery should
reconstruct processes from validated metadata and trusted filesystem contents.

KRS is a planned design, not an implemented feature. It cannot promise recovery
from arbitrary kernel memory corruption, kernel compromise, faulty hardware, or
a failure that makes kernel state untrustworthy. In those cases, stopping safely
or rebooting is preferable to continuing with corrupted state. Driver isolation
is also a future requirement; the current device registry does not provide it.

## Architecture bring-up

The x86_64 and i686 kernels boot through **GRUB 2 using Multiboot2**. The
x86_64 path supports BIOS and UEFI boot. The AArch64 bring-up image uses the
arm64 Image header and QEMU's AArch64 `virt` machine.

The x86_64 kernel parses the Multiboot2 command line, bootloader name, and
memory map, initializes its memory, interrupt, and scheduler foundations, and
prints a COM1 report. The i686 target currently provides a separate 32-bit
VGA/serial boot bring-up. The AArch64 target currently provides an independent
AArch64 Image boot path and PL011 serial bring-up; it is not yet
feature-equivalent to x86_64.

## Build

Install GCC, G++, GNU binutils, make, GRUB tools, xorriso, mtools, QEMU x86 and ARM
system emulators, and the AArch64 cross compiler/binutils.

    make kernel kernel-i686 kernel-aarch64 image-aarch64
    make iso iso-i686
    make run

The GRUB bootable ISO is written to build/def-not-linux.iso. The AArch64 raw
Image is written to build/kernel-aarch64.img.

## Continuous integration

GitHub Actions builds all three architecture targets, verifies ELF/Image headers,
boots x86_64 BIOS+UEFI, i686 BIOS, and AArch64 virt in QEMU, and checks each
target's expected serial boot marker. The x86_64 QEMU smoke tests also check
memory-management paths, Ring 3 execution through a loaded ELF64 image,
ELF header validation, `PT_LOAD` mapping, BSS zeroing, W^X rejection,
process wait/reaping, validated user-memory copies, SMP startup configurations,
and kernel-heap resizing. Successful runs upload kernel outputs and serial
logs as an artifact. Passing CI is useful bring-up evidence, not a substitute
for extended multicore stress tests or real-hardware validation.

See docs/boot-contract.md for the boot boundary and initialization contract.

## Copyright

LK = Linux Kernel

Linux kernel drivers: retain their original copyright and license notices when
reused or ported; applicable licenses govern their redistribution.

This kernel: Copyright (C) 2026 Alamin (alamingamer15-ig).

Also I like Linux :heart:

I need some Linux seeing this

"Also who tf is Windows. Linux is only what I trust and know" - prob a pre-openDNX user

### Block devices and partition discovery

The filesystem layer now has a bounded block-device interface with logical
block-size validation, overflow-safe LBA range checks, read-only enforcement,
and optional flush support. The partition scanner recognizes primary MBR
partitions and GPT partition entries after validating the GPT header and
partition-entry-array CRCs. Extended MBR partitions are not traversed.

This is storage infrastructure only: no AHCI/NVMe/USB mass-storage driver is
registered yet, and no partition is mounted by the kernel. FAT32, ext3, and
ext4 filesystem drivers are not implemented yet. The existing VFS remains
RAM-only until those drivers and a mount layer are completed and tested.
