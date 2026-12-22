# Browser-

MDS_MEM_MNGR: add memory manager module for STB middleware

Tracks every malloc/calloc/realloc/strdup/free, detects memory errors and
refuses unsafe frees instead of crashing. Heap only (malloc/free), no mmap
of its own. C11, usable from C++11. ARM32, ARM64, x86-64; glibc and musl.

Implementation:
- Registry: lock-free table in 128 shards; a mutex is used only for blocks
  above the configured count (65536)
- Free: pointer ownership is checked before the memory is read; double,
  invalid and misaligned frees are refused
- Guards: 8 bytes on each side (16 in debug), header protected by a check word
- Damaged blocks are quarantined and never given back to the C library
- Realloc: the old block stays valid if the new allocation fails
- Thread cache: blocks up to 2 KB, 64 KB per thread, 1 MB for all threads;
  the last 8 freed blocks are held back from reuse
- Heap tuning: 2 arenas, no mmap threshold, no fastbins, 8 MB trim threshold
- Lifecycle: Init/DeInit wait for running calls; safe with thread cancel
- Error output: 20 prints per error type per minute, bounded wait for output

Build modes:
- Production (-DNDEBUG -DMDS_MEM_MNGR_RELEASE_MODE): protection and essential
  counters only
- Debug (-DMDS_MEM_MNGR_DEBUG_MODE): also leak list, thread statistics,
  reports, monitor thread, memory limit, error callback, fill patterns,
  delayed free, optional stack trace

Analysis (production, x86-64, 2 CPUs):
- Overhead per block: 40 bytes (64-bit), 32 bytes (ARM32)
- 100000 live blocks, 13.2 MB requested: 18.7 MB heap (plain libc 14.7 MB)
- malloc/free pair, 1 thread: 41 ns for 64 B (libc 7 ns), 56 ns for random
  8-2048 B (libc 52 ns)
- No lock and no system call of its own in the normal malloc/free path
- Soak, 20 threads, 400000 live blocks, 90 s: memory stable at about 94 MB
- Long run with thread cancel and DeInit/Init, 180 s per build: no hang

Tested:
- Unit tests: x86-64, ARM32 and ARM64 (qemu), musl; debug and production
- ASan, UBSan, TSan, clang static analyzer: no findings
- gcc and clang with -Wall -Wextra: no warnings

Known limits:
- Not yet tested on STB hardware
- A late double free can release a new block once the address is reused
- Damage is found at free, realloc or VALIDATE, not at the time of the write
- Production does not report writes into freed memory
- Production has no automatic trim: call MDS_MEM_MNGR_TrimHeap() when idle

The application must be built with the same mode define as the library.
