#!/usr/bin/env bash
set -euo pipefail

ISO="${1:-build/def-not-linux.iso}"
mkdir -p build

run_test() {
    local mode="$1"
    local cpu_count="$2"
    shift 2
    local log="build/qemu-serial-${mode}-${cpu_count}cpu.log"

    local required=(
        "[BOOT] 16550 UART driver initialized; ttyS0 registered"
        "[INPUT] polling PS/2 keyboard registered as keyboard0"
        "Linux IRQ API: shared/exclusive and threaded request, free and synchronization passed"
        "Linux spinlock API: init, lock, trylock and IRQ-save passed"
        "Status: READY"
        "Page fault: demand-zero mapping recovered"
        "ELF64: headers, PT_LOAD, BSS, W^X and stack setup passed"
        "Ring 3: user-mode execution confirmed"
        "Process: parent/child wait and reaping passed"
        "Device management: registration, name/ID lookup, references and removal passed"
        "Linux PCI compatibility: driver registration, ID matching, probe and remove passed"
        "Linux workqueue/completion: system/private workers, completion, flush and destroy passed"
        "Threads: two process-owned threads executed and joined"
        "Process resources: per-process handles closed on exit"
        "Framebuffer: available"
        "PMM: allocation/free passed"
        "VMM: kernel mapping and user address-space isolation passed"
        "UACCESS: validated user-memory copies passed"
        "CPU scheduler: initialized"
        "Task scheduler: preemptive priority-aware round-robin initialized"
        "Scheduler: six kernel tasks completed"
        "Scheduler: explicit termination/reaping passed"
        "Blocking/wakeup: wait queue passed"
        "Mutex: lock/unlock passed"
        "Scheduler: terminated task stacks reclaimed"
        "GPU scheduler: priority ordering passed"
        "SMP scheduler: parallel task execution on every online CPU passed"
        "SMP migration: affinity changes and CPU load balancing passed"
        "SMP TLB shootdown: all APs invalidated stale translations"
        "SMP resources: mutexes, blocked IPC, events and timers passed"
        "SMP memory: concurrent physical-page and heap allocation/free passed"
        "Threads: remote running thread terminated during process teardown"
        "GDT/TSS: loaded; DF/NMI/MCE IST stacks active"
        "IDT: all 256 vectors installed"
        "PIT: 100 ticks reached"
        "Memory management: working"
    )

    # TCG without KVM can be substantially slower, especially while bringing
    # up all eight CPUs. Stop as soon as every expected marker is flushed, but
    # allow enough time for slow software emulation to finish booting.
    qemu-system-x86_64 \
        -M q35 -cpu qemu64 -smp "$cpu_count" -m 256M -vga std \
        "$@" -cdrom "$ISO" -boot d \
        -display none -monitor none -serial "file:$log" \
        -no-reboot -no-shutdown &
    local qemu_pid=$!
    local deadline=$((SECONDS + 180))
    local complete=0

    while (( SECONDS < deadline )); do
        if [[ -f "$log" ]]; then
            local all_found=1
            for expected in "${required[@]}"; do
                if ! grep -Fq "$expected" "$log"; then
                    all_found=0
                    break
                fi
            done
            if (( all_found )) &&
               grep -Fq "Local APIC: enabled" "$log" &&
               grep -Fq "SMP: discovered ${cpu_count} enabled ACPI CPUs; online ${cpu_count}" "$log"; then
                complete=1
                break
            fi
        fi
        if ! kill -0 "$qemu_pid" 2>/dev/null; then
            break
        fi
        sleep 0.5
    done

    if kill -0 "$qemu_pid" 2>/dev/null; then
        kill -TERM "$qemu_pid" 2>/dev/null || true
        for _ in {1..10}; do
            kill -0 "$qemu_pid" 2>/dev/null || break
            sleep 0.1
        done
        kill -KILL "$qemu_pid" 2>/dev/null || true
    fi
    local status=0
    set +e
    wait "$qemu_pid"
    status=$?
    set -e

    if (( ! complete )); then
        echo "QEMU $mode did not complete all boot tests (exit: $status)." >&2
    fi
    for expected in "${required[@]}"; do
        if ! grep -Fq "$expected" "$log"; then
            echo "QEMU $mode boot test missing: $expected (QEMU exit: $status)." >&2
            cat "$log" >&2
            exit 1
        fi
    done

    if ! grep -Fq "Local APIC: enabled" "$log"; then
        echo "QEMU $mode did not initialize the Local APIC (QEMU exit: $status)." >&2
        cat "$log" >&2
        exit 1
    fi

    if ! grep -Fq "SMP: discovered ${cpu_count} enabled ACPI CPUs; online ${cpu_count}" "$log"; then
        echo "QEMU $mode did not bring all ${cpu_count} CPUs online (QEMU exit: $status)." >&2
        cat "$log" >&2
        exit 1
    fi

    echo "QEMU $mode boot + PMM + VMM + IDT + APIC + timer IRQ tests passed."
    cat "$log"
}

for cpu_count in 2 4 8; do
    run_test bios "$cpu_count"
done

OVMF_CODE="$(find /usr/share/OVMF -maxdepth 1 -type f \
    \( -name 'OVMF_CODE_4M.fd' -o -name 'OVMF_CODE.fd' \) \
    -print -quit 2>/dev/null || true)"
OVMF_VARS_TEMPLATE="$(find /usr/share/OVMF -maxdepth 1 -type f \
    \( -name 'OVMF_VARS_4M.fd' -o -name 'OVMF_VARS.fd' \) \
    -print -quit 2>/dev/null || true)"

if [[ -z "$OVMF_CODE" || -z "$OVMF_VARS_TEMPLATE" ]]; then
    echo "OVMF firmware files not found; cannot run UEFI boot test." >&2
    exit 1
fi

for cpu_count in 2 4 8; do
    cp "$OVMF_VARS_TEMPLATE" build/OVMF_VARS.fd
    run_test uefi "$cpu_count" \
        -drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE" \
        -drive "if=pflash,format=raw,file=build/OVMF_VARS.fd"
done
