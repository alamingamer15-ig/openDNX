# Boot contracts (x86_64, i686 and AArch64)

## x86_64
The primary target is x86_64 using GRUB 2 and Multiboot2. The kernel is a
freestanding C ELF64 image. GRUB loads the ELF and enters the assembly
bootstrap in 32-bit protected mode.

The Multiboot2 entry receives magic 0x36d76289 in EAX and the information
structure address in EBX. The bootstrap validates the magic, identity-maps the
first 4 GiB using 2 MiB pages, enables PAE and long mode, enables paging, loads
a small GDT, and transfers control to 64-bit code. It establishes a 64 KiB
stack and calls the C entry with the boot magic and information pointer.

The C entry validates the Multiboot2 information block and converts its command
line, bootloader name, and memory-map entries into BootInfo. Memory map entries
are copied into a fixed early-boot array. hhdm_offset is zero.

## i686
The independent i686 bring-up target lives under `kernel/src/arch/i686/`,
uses a 32-bit Multiboot2 entry, and links with `kernel/linker/i686.ld`.
It currently initializes VGA text and COM1 serial output only; it does not yet
share the x86_64 memory, interrupt, or scheduler subsystems.

## AArch64
The AArch64 bring-up target lives under `kernel/src/arch/aarch64/`. Its 64-byte
Image header follows the arm64 Image container layout and is loaded by QEMU's
AArch64 `virt` machine. Entry runs with interrupts masked, establishes a
private stack, and calls C code that initializes the PL011 UART at the QEMU
virt UART base. This is an independent kernel image, not Linux source or a
Linux kernel module. The AArch64 port currently proves image loading and serial
output only; paging, exception vectors, memory management, and scheduling are
not ported yet.

## Automated boot test
GitHub Actions builds all three architecture targets, checks the Multiboot2
headers and AArch64 Image magic, runs each target in QEMU, and checks for
Status: READY. Passing proves the initial boot paths reach their serial markers
in the CI emulators; it does not prove hardware compatibility or later OS
subsystems.
