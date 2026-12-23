# Clean-Room Specification: Windows Block-Level Storage Cache

## 1. Purpose and Scope
This project is a clean-room, personal-use analog of a block-level storage caching system (similar in public feature scope to PrimoCache) for Windows.

- **Clean-room rule**: No disassembly, decompilation, or binary inspection of proprietary software. Architecture is derived strictly from publicly described concepts and standard Windows Storage Stack / WDK specifications.
- **Target use**: Personal / research use. When moving to kernel mode, development and testing will use `Test Signing` (`bcdedit /set testsigning on`) inside an isolated VM with WinDbg.

## 2. High-Level Architecture

The system is split into three stages/layers sharing the same conceptual block engine:

1. **Core Cache Engine (User-Mode Prototype)**:
   - Deterministic, testable implementation of L1 (RAM), L2 (persistent file), write policies, eviction, TRIM, flush barriers, crash-recovery metadata, and telemetry.
   - Operates over an abstract block backend (`BlockDevice` trait/interface) backed by a regular file or memory buffer.
2. **Control Plane (Future)**:
   - CLI / lightweight service communicating via IOCTLs with the kernel driver (create/destroy cache task, set policy, query stats, force flush, pause/resume).
3. **Windows Kernel Driver (Future)**:
   - Volume filter driver (WDM/KMDF) attached to the target volume stack.
   - Intercepts `IRP_MJ_READ`, `IRP_MJ_WRITE`, `IRP_MJ_FLUSH_BUFFERS`, `IRP_MJ_SHUTDOWN`, `IRP_MJ_POWER`, and TRIM (`IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES`).

## 3. Core Data Model

### 3.1 Block Addressing
- Fixed `block_size` (power of two: 4 KB to 512 KB; default prototype: 4096 bytes).
- Requests are mapped to `(block_id, offset_in_block, len)`.
- Unaligned or multi-block I/O is split into block-aligned segments (partial-block writes trigger read-modify-write if the block is not already cached).

### 3.2 Cache Hierarchy
- **L1 Cache (RAM)**: Volatile, fixed-capacity slot pool (`capacity_blocks`). Fast path for reads and write buffering.
- **L2 Cache (Persistent)**: Optional secondary tier backed by a file (prototype) or dedicated raw SSD/NVMe partition (kernel).
  - Stores data blocks plus a persistent header/index with `magic`, `version`, `block_size`, `clean_shutdown` flag, `generation`, and checksums.
  - On unclean shutdown, L2 index is invalidated or recovered safely depending on policy (read-only L2 can always be discarded safely).

### 3.3 Operating Modes
- `ReadOnly`: Caches data read from backend. Writes go straight to backend and invalidate/update matching cached blocks to avoid stale reads.
- `WriteOnly`: Buffers/caches writes (typically with `DeferWrite`); reads bypass cache population except when hitting dirty data.
- `ReadWrite`: Full read and write caching.

### 3.4 Write Policies
- `WriteThrough`: Every write updates backend immediately before acknowledging completion. Cached copies are updated or invalidated.
- `DeferWrite` (Write-Back): Writes are accepted into L1 (marked `dirty`) and flushed asynchronously or on trigger:
  - **Age trigger**: dirty block age >= `defer_latency_ms`.
  - **Watermark trigger**: dirty ratio >= `dirty_high_watermark` (e.g., 75%).
  - **Explicit flush**: `flush()` / `IRP_MJ_FLUSH_BUFFERS`.
  - **Shutdown/Close**: full drain before teardown.
  - **Safety note**: `DeferWrite` risks data loss on sudden power loss or BSOD. In kernel mode, proper flush barriers and clean shutdown handling are mandatory.

### 3.5 Eviction Policies
- **LRU** (initial prototype): Simple doubly-linked/monotonic-timestamp eviction. Clean victim blocks are discarded (or demoted to L2); dirty victim blocks must be flushed to backend before slot reuse.
- **Planned upgrade**: `2Q` or `Clock` (scan resistance for sequential reads, lower lock contention in kernel mode).

### 3.6 L1 -> L2 Demotion & Promotion
- On L1 eviction of a clean block (when L2 is enabled), the block is written to L2.
- On L1 miss + L2 hit, the block is served from L2 and optionally promoted into L1.
- Dirty blocks are flushed directly to the backend first (L2 stays clean in MVP to keep crash recovery simple and safe).

### 3.7 TRIM / Discard
- Discarding a block range invalidates matching entries in both L1 and L2 (dropping dirty writes for discarded blocks when appropriate) and forwards the discard to the backend.

### 3.8 Telemetry & Statistics
Tracked counters:
- `read_requests`, `write_requests`
- `l1_read_hits`, `l2_read_hits`, `read_misses`
- `write_hits`, `write_misses`
- `deferred_flushes`, `evictions`, `demotions_to_l2`, `trim_invalidations`
- `bytes_read`, `bytes_written`, `dirty_blocks`
- Derived `hit_rate()`

## 4. Invariants and Safety Rules
1. **Read-Your-Own-Writes**: Any read after a completed write MUST return the latest written bytes, regardless of L1/L2 state or write policy.
2. **No Silent Stale L2**: Any write overlapping an L2 block MUST either update or invalidate that L2 entry.
3. **Dirty Preservation**: A dirty L1 block MUST never be evicted without first writing it to the backend (unless explicitly discarded via TRIM).
4. **Bounds & Alignment**: All byte-range operations must validate `offset + len <= device_size` and return explicit errors instead of panicking or truncating silently.
5. **Flush Semantics**: Returning from `flush()` guarantees all dirty L1 blocks are persisted to the backend and backend `flush()` succeeded.

## 5. Prototype Layout (M1/M2)
- Language: Rust (`std` only, zero external crates — offline-buildable, fast tests, memory-safe, structs map cleanly to C/WDK later).
- Location: `engine/`
  - `src/lib.rs` — public exports
  - `src/device.rs` — `BlockDevice` trait, `MemoryDevice`, `FileDevice`
  - `src/cache.rs` — `CacheConfig`, `CacheMode`, `WritePolicy`, `CacheStats`, `CacheEngine` (L1 RAM + L2 file tier)
  - `src/l2.rs` — simple persistent L2 store with header magic/version/checksum
  - `src/main.rs` — CLI demo / micro-benchmark comparing cached vs direct I/O
  - `tests/` (or inline `#[cfg(test)]`) — integrity, dirty flush, L1/L2 promotion/demotion, TRIM, unaligned I/O, fuzz/randomized differential tests against a reference `MemoryDevice`

## 6. Roadmap
| Milestone | Deliverable | Exit Criteria |
| --- | --- | --- |
| **M0** | `spec.md` | Architecture, invariants, and roadmap agreed |
| **M1** | User-mode L1 cache engine (`ReadOnly`, `WriteOnly`, `ReadWrite`, `WriteThrough`, `DeferWrite`) | Differential tests match reference device 100% |
| **M2** | L2 persistent cache + header/checksum + clean shutdown recovery | Restart reloads clean L2 hits; corrupted header safely falls back |
| **M3** | Windows kernel volume filter (KMDF/WDM), L1 `ReadOnly` | Boots in VM, passes read verification under WinDbg |
| **M4** | Kernel L2 raw partition + TRIM passthrough | Persistent hits across reboot, TRIM invalidates |
| **M5** | Kernel `DeferWrite` + flush/power/shutdown handling | Survives stress test and controlled shutdown/sleep |
| **M6** | IOCTL control plane + CLI/UI | Create/flush/stop tasks, live hit-rate stats |

## 7. Documentation Strategy (LLM Wiki)
A Karpathy-style LLM Wiki (`raw/`, `wiki/`, `schema`) is **not required** for M0–M2 because the codebase and spec are small. It becomes useful starting at **M3 (Kernel Driver)** to accumulate WDK notes, IRP edge cases, WinDbg crash-dump analyses, and benchmark logs without losing context across sessions.
