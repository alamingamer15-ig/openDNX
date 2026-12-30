# Driver architecture and current support

## Compatibility target

Linux driver compatibility is not provided by naming Linux headers or by accepting
an arbitrary `.ko`. A Linux driver depends on a particular kernel release,
configuration, architecture, compiler ABI, and the services it calls. openDNX
must implement compatible subsystem contracts before a driver can run.

The initial target is a deliberately small x86-64 Linux 7.2-inspired module
profile. It is not yet a drop-in Linux driver environment.

## In-tree hardware driver

The first separated in-tree driver is the polling 8250/16550-compatible UART:

- `kernel/src/drivers/serial/uart16550.c`
- `kernel/include/drivers/serial/uart16550.h`
- Exposes byte and buffer I/O and registers the first serial port as
  `ttyS0` in the device registry.
- Configures 8N1, the divisor latch, FIFO, modem-control outputs, and disables
  UART interrupts. This is a polling console/input driver, not an interrupt-driven
  TTY implementation and not a complete Linux serial8250 port.
- The x86-64 kernel console and Linux `read(0)` / `write(1,2)` test path use
  the shared driver instead of duplicating COM1 register access.

The second separated in-tree driver is a polling PS/2 keyboard:

- `kernel/src/drivers/input/ps2_keyboard.c`
- `kernel/include/drivers/input/ps2_keyboard.h`
- Registers `keyboard0` as an input-class device when an i8042-compatible
  controller is detected.
- Translates common set-1 make/break codes, shift and caps-lock state into a
  bounded character queue. It polls the controller and does not yet use IRQ 1,
  implement full TTY line discipline, support arbitrary layouts, or handle
  USB keyboards.

The existing PIC, PIT, and local APIC code remain architecture-specific
interrupt/timer controller drivers. They are not yet integrated with a general
Linux IRQ-domain or clockevent/clocksource framework.

## Existing infrastructure

- x86-64 PCI configuration mechanism #1: scans buses 0..255 and records up to 256 functions, including IDs, class codes, interrupt pins/lines and raw BAR values. Configuration access is serialized.
- PCI BAR decoding and sizing: decodes already-assigned I/O, below-1-MiB, 32-bit memory and 64-bit memory BARs, including prefetchability and 64-bit slot pairing. `dnl_pci_bar_size()` temporarily disables I/O and memory decode, probes the BAR mask, and restores the original BAR dwords and command register under the serialized configuration lock. It reports size only; it does not assign or relocate resources. Driver matching supports the full 24-bit PCI class code.
- Initial PCI driver core: fixed-capacity driver registration, vendor/device/class-mask matching, probe, binding lookup and remove/unbind callbacks. Probe/remove callbacks run outside the driver lock. Registration and removal are currently boot-time/single-CPU operations; hotplug, concurrent driver registration, parent-child device topology, managed resources and sysfs are not implemented.
- PCI device access: assigned BARs can be enabled for I/O or memory decoding, and bus mastering can be enabled explicitly. `dnl_pci_iomap()` maps an assigned memory BAR into a bounded uncached kernel virtual region; `dnl_pci_iounmap()` releases the high virtual alias. The low identity alias is
  left uncached after the first map; these APIs are for reserved device MMIO,
  never ordinary RAM. The compatibility header `compat/linux/io.h` provides a small `ioremap`/`iounmap` and read/write accessor subset. These mappings do not assign BARs or establish DMA safety.
- Linux-style PCI source adapter: `compat/linux/pci.h` and
  `kernel/src/compat/linux/pci.c` expose a limited `pci_driver`
  registration/probe/remove interface, vendor/device/class/subsystem matching,
  config-space access, BAR resource queries, device enable, bus-master control
  and MMIO mapping. This is a source-level subset built on the DNX PCI core,
  not Linux `struct pci_dev` binary ABI compatibility. The adapter supports
  up to 16 drivers and 128 IDs per driver; modules must unregister drivers in
  their exit callback.
- Linux-style DMA subset: `compat/linux/dma-mapping.h` maps coherent and
  physically-contiguous streaming operations to the existing x86-64 DMA layer,
  with per-device DMA masks. No IOMMU, scatter-gather, DMA pools or non-coherent
  cache maintenance are provided.
- Linux module parameters: the module header emits DNX `.dnl_param` records
  for scalar `bool`, `int`, `uint`, `long` and `ulong` parameters.
  The loader validates writable target storage and applies bounded
  `name=value` arguments before init. Linux `kernel_param_ops` and sysfs
  parameter semantics are not implemented.
- PCI limitations remain: no BAR assignment/relocation, bridge-aware enumeration policy, ACPI MCFG/ECAM, MSI/MSI-X or DMA integration. No production PCI hardware driver is bound yet.

- Device registry: reference-counted named devices and operation tables.
- Block I/O: bounded read/write/flush interface, without a hardware bus driver.
- x86-64 interrupt dispatch: legacy PIC IRQ routing and local-APIC IPIs.
- Initial Linux IRQ API: `request_irq`, `request_threaded_irq`, `free_irq`, and
  `synchronize_irq` for legacy PIC lines 0..15, with shared/exclusive registration
  and bounded hard-IRQ handler chains. Thread functions are queued on the single
  system workqueue and drained during synchronization/removal. Trigger configuration,
  oneshot masking, MSI/MSI-X, affinity and full IRQ-domain support are not implemented.
- Initial Linux spinlock compatibility: `spinlock_t`, `raw_spinlock_t`,
  `spin_lock`, `spin_unlock`, `spin_trylock`, and IRQ-save variants map to
  the kernel's atomic spinlock implementation. Lockdep, queued spinlocks,
  bottom-half locking and the wider Linux locking API are not implemented.
- DMA: x86-64 coherent-buffer allocation backed by physically contiguous,
  page-aligned PMM runs. It enforces an inclusive device DMA mask, zeroes buffers,
  and returns an identity-mapped CPU pointer plus physical DMA address. A direct
  streaming-map path validates physical contiguity and the DMA mask; unmap and
  sync currently provide ordering fences only. This is not a Linux DMA API port:
  there is no IOMMU, scatter-gather, DMA pool, cache-maintenance abstraction or
  per-device DMA ops.
- Linux workqueues: a bounded single-worker queue implementation provides
  `alloc_workqueue`, `create_singlethread_workqueue`, `queue_work`,
  `schedule_work`, `flush_work`, `flush_workqueue`,
  `cancel_work_sync` and `destroy_workqueue`. Flags and max_active are
  currently advisory; there is no delayed-work/timer integration or parallel
  worker pool.
- Linux completions: `init_completion`, `reinit_completion`,
  `complete`, `complete_all`, `wait_for_completion`,
  `try_wait_for_completion` and `completion_done` are implemented over the
  kernel wait-queue primitive. Timeout waits and interruptible waits are not
  implemented.
- Timer: scheduler-tick based software timers.

## Required work before broader Linux driver ports

1. PCI configuration-space access, bus enumeration, assigned-BAR decoding,
   serialized BAR-size probing with register restoration, and a fixed-capacity
   probe/remove driver-binding core are present. BAR assignment, bridge
   management, hotplug and managed resources remain outstanding.
2. Expand the initial PCI driver core into a Linux-like driver core with
   parent/child topology, device references, devres, sysfs-like attributes,
   concurrency-safe lifecycle and hotplug.
3. IRQ descriptors/domains, threaded handlers, MSI/MSI-X and synchronization.
4. Expand the initial coherent/direct-map DMA support into per-device DMA ops,
   IOMMU-backed mappings, scatter-gather, DMA pools and platform cache maintenance.
5. MMIO mapping is now present for assigned memory BARs through a bounded uncached mapping allocator; full resource-tree ownership, overlap arbitration and managed release remain outstanding.
6. Workqueue and basic completion subsets are present; delayed work, timeout/
   interruptible completion waits, tasklets and bottom halves remain outstanding.
7. Firmware/device-tree/ACPI resource interfaces.
8. Networking, block, input, TTY, USB and graphics subsystem contracts.
9. Exact Linux module ABI, generated built-in symbol CRC database, string/array
   module parameters, namespace and dependency handling, and real Linux module
   build/load tests.

Do not treat an upstream Linux driver as compatible until it has been built
against the declared openDNX compatibility headers and exercised on a matching
emulated or physical device.
