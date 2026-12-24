.. SPDX-License-Identifier: GPL-2.0

CAST page replacement on Android 6.6
====================================

This tree ports Masahito Suzuki's CAST 0.3.2 from
https://github.com/firelzrd/lru_cast/tree/63cb2b15c757d92adb77cd6d32b154fb3cd02703.
New folios spend time in a FIFO window. CAST uses a decaying read
history to rank the rest and tracks refaults to adjust the split between
anonymous and file reclaim. A page-table walker samples mapped accesses.

Boot and runtime selection
--------------------------

CONFIG_LRU_CAST requires CONFIG_LRU_GEN. The Waipio performance build
includes both policies and boots into MGLRU (CONFIG_LRU_GEN_ENABLED).
Pass ``lru_cast=1`` to start with CAST for testing. If CAST
cannot allocate its state at boot it also falls back to that setting.

From an administrative shell, inspect the actual policy and counters::

    cd /sys/kernel/mm
    cat lru_cast/version lru_cast/enabled lru_gen/enabled
    cat lru_cast/clock lru_cast/balance lru_cast/sweep
    cat lru_cast/walker lru_cast/walker_simd lru_cast/kcompressd
    cat /proc/sys/vm/kcompressd

The low bit of ``lru_gen/enabled`` indicates the MGLRU core. A zero
in both core switches selects the classic lists. Trying to enable either
core while the other is active returns EBUSY. A policy change moves
folios between lists and may take time on a busy device. To switch to
CAST for testing, then restore MGLRU with all supported capabilities::

    echo 0 > lru_gen/enabled && echo 1 > lru_cast/enabled
    cat lru_cast/enabled lru_gen/enabled
    echo 0 > lru_cast/enabled && echo 7 > lru_gen/enabled
    cat lru_cast/enabled lru_gen/enabled

Memory, swap and limits
-----------------------

The first activation allocates four bytes per frame in present
sections, about 1 MiB per GiB with 4 KiB pages. Controllers and
per-cgroup storage use additional memory. The state array stays
allocated across switches. Re-enabling CAST clears the histories.
Boot with ``lru_cast=0`` to avoid the array until the first activation.

The Android port shares the existing per-node kcompressd queue. Its
global limit is ``vm.kcompressd``. A global value of zero stops offload.
``lru_cast/kcompressd`` accepts -100 through 100. A positive value
further caps the queue during CAST. Zero disables offload during CAST.
A negative value also applies the absolute cap to other policies.
Compression priority slots and ``vm.zram_recomp_immediate`` remain
independent. They control the compressors that zram can try per page.

``lru_cast/clean_min_ratio`` protects clean cache during global pressure.
The existing system working-set limits also apply. A cgroup at its own
hard limit can still reclaim below these node-wide floors. Its
``memory.min`` and ``memory.low`` protections are handled separately.
