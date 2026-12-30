# DNX kernel module subsystem

## Current implementation

The x86-64 kernel now has an initial in-kernel relocatable-module manager in
`kernel/src/modules/kmod/manager.c`. Its public interface is
`kernel/include/modules/kmod.h`.

The manager is initialized after the physical allocator, heap, and virtual
memory manager. It provides:

- A bounded registry of 32 loaded modules and 512 explicitly exported kernel
  symbols.
- ELF64 ET_REL/x86-64 validation through the existing module inspector.
- Allocation and mapping of SHF_ALLOC sections from a 16 MiB module virtual
  address arena.
- Zero-filled SHT_NOBITS sections.
- x86-64 RELA relocation support for NONE, 64, PC32, PLT32, GLOB_DAT,
  JUMP_SLOT, 32, 32S, and PC64.
- Section permission finalization: executable sections become read-only and
  executable, writable sections remain non-executable, and read-only data
  remains read-only. Writable+executable sections are rejected.
- Kernel symbol lookup, including GPL-only exports and basic GPL-compatible
  license checks.
- DNX module-to-module symbol exports through `.dnl_export` and
  `.dnl_export_gpl` records. Importing a module-owned symbol acquires a
  reference to its provider and records an automatic dependency.
- Module metadata, declared and symbol-derived dependency checks against
  already-loaded modules, init and exit callbacks, reference counting, and
  unloading. Exports are published only after successful initialization so a
  concurrent loader cannot acquire an export from a provider still in LOADING.
- Cleanup of allocated module pages when loading fails or a module unloads. If initialization succeeds but later export publication fails, the loader removes partially published exports, invokes the module exit callback, releases provider references, and then frees module memory. A module whose own init callback returns an error is not sent through its exit callback.

The core loader accepts a resident image pointer in kernel memory.
The x86-64 syscall layer now exposes:

- `init_module(image, size, parameters)`: copies an ELF image from userspace.
- `finit_module(fd, parameters, flags)`: reads an ELF image from an open VFS
  descriptor and restores the descriptor's original offset before loading.
- `delete_module(name, flags)`: unloads a module when its reference count is
  zero.

Both loading syscalls currently cap images at 512 KiB. Their parameter string is
copied from userspace with a 256-byte bound and parsed before the module init
callback. The compatibility header supports scalar `module_param` declarations
for `bool`, `int`, `uint`, `long`, and `ulong`; values use `name=value` tokens
separated by spaces or tabs. Unknown names, duplicate assignments, malformed
values, and out-of-range numbers reject the load. String/array parameters,
quoted values, runtime sysfs parameter changes, and Linux `kernel_param_ops`
compatibility are not implemented. `finit_module` still rejects unsupported flags. `finit_module` requires a
regular VFS file. The current RAM VFS stores at most 4 KiB per file, so its
file-backed path is limited to that size until larger/disk-backed filesystems
are available. Userspace `insmod`/`modprobe` commands and automatic dependency
loading are still separate work.

## Deliberate compatibility boundary

This is a DNX module loader, not a claim that arbitrary Linux drivers work.
Only explicitly registered DNX kernel symbols can be resolved. A Linux module
that imports missing Linux kernel APIs is rejected during relocation rather
than being accepted with unresolved references.

Not implemented yet:

- Supported Linux metadata: namespace imports are enforced. PREL32 `__ksymtab` exports retain
  their namespace, and an importing module must declare the matching
  `import_ns=` entry in `.modinfo` (emitted by
  `MODULE_IMPORT_NS(namespace)`). Empty namespaces remain globally visible.
  The obsolete split GPL export tables are rejected.
- Supported modversion parsing: Linux basic `__versions` records, extended `__version_ext_names` /
  `__version_ext_crcs` records, and relative `__kcrctab` CRC references are
  parsed with bounds and CRC checks. The kernel must still register matching
  CRCs for every imported symbol; current built-in exports have no generated
  Linux `Module.symvers` CRC database.
- Only the exact declared profile `7.2.0 SMP mod_unload x86_64` is accepted;
  other release, architecture, PREEMPT, and MODVERSIONS vermagic profiles are
  rejected. This is a strict DNX profile check, not proof of full Linux ABI equivalence.
- Not implemented: module signatures, compressed modules, string/array parameters,
  runtime parameter interfaces, and extended ELF section features.
- Full Linux driver core and binary device-model ABI, complete PCI resource
  management, IRQ domains/MSI/MSI-X, IOMMU and scatter-gather DMA, delayed work,
tasklets, and the broad Linux kernel API
  surface. Single-worker workqueues, basic completions, and source-level PCI, MMIO, and
  coherent/direct DMA compatibility subsets now exist.
- Automatic module references tied to registered devices and in-flight calls.
- Safe forced-unload semantics or recovery from a fault inside module code.
- i686 and AArch64 module loading.

For modules built with `CONFIG_MODVERSIONS`, the loader parses Linux basic
`__versions` records (64-byte entries on x86-64: 64-bit CRC plus 56-byte symbol
name) and extended `__version_ext_names` / `__version_ext_crcs` records. Every
imported symbol must have a non-zero matching CRC registered through
`dnl_kmod_export_symbol_crc()`; absent or mismatched CRCs reject the module.
The loader decodes module-side Linux `__kcrctab` CRC references. The built-in
kernel export table does not yet have generated CRCs, so Linux modules with
modversions enabled cannot import built-in kernel symbols until a matching CRC
table is generated from the exact DNX-exported kernel interfaces.

Module images execute with kernel privilege. The current CRC parser can check
module-provided exports, but ordinary imports from the built-in kernel remain
unavailable to MODVERSIONS modules until their exact CRCs are generated and
registered. Only load trusted module images.

## Kernel API

The API is declared in `modules/kmod.h`. Module source can include
`compat/linux/module.h` for DNX metadata and export macros. For example,
`EXPORT_SYMBOL(my_driver_api)` publishes a normal export, while
`EXPORT_SYMBOL_GPL(my_internal_api)` restricts the export to recognized
GPL-compatible module licenses. These macros do not make the resulting object
binary-compatible with Linux `modpost` output.

- `dnl_kmod_init()`
- `dnl_kmod_export_symbol()`
- `dnl_kmod_load()`
- `dnl_kmod_unload()`
- `dnl_kmod_get()` / `dnl_kmod_put()`
- `dnl_kmod_find()` / `dnl_kmod_count()`

The loader pre-exports a bounded DNX ABI covering device and block-device
operations, partition scanning, heap allocation, legacy hard/threaded IRQ registration, spinlocks, PCI configuration and driver registration,
MMIO mapping, coherent/direct DMA primitives, and single-worker workqueues. Additional symbols must be deliberately
exported; the loader does not expose every kernel symbol automatically.

## Storage-driver direction

The intended path is:

```text
storage module (VirtIO/AHCI/NVMe)
          |
          v
DNX device registry + block API
          |
          v
partition scanner (MBR/GPT)
          |
          v
filesystem driver (ext4/FAT)
          |
          v
VFS mounts and file operations
```

The block API and MBR/GPT scanner already exist as separate foundations. The
next storage milestone is to connect registered block devices to the block
layer, then implement a VirtIO block module and mount a filesystem from its
partition. A module being loadable does not by itself mean its hardware driver
is supported.
