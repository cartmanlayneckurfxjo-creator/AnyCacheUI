use std::collections::{HashMap, HashSet, VecDeque};
use std::io;

use crate::device::{check_bounds, BlockDevice};
use crate::l2::L2Cache;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CacheMode {
    ReadOnly,
    WriteOnly,
    ReadWrite,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WritePolicy {
    WriteThrough,
    DeferWrite,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EvictionPolicy {
    Lru,
    Clock,
    TwoQ,
}

#[derive(Debug, Clone)]
pub struct CacheConfig {
    pub block_size: usize,
    pub l1_capacity_blocks: usize,
    pub mode: CacheMode,
    pub write_policy: WritePolicy,
    pub eviction_policy: EvictionPolicy,
    pub defer_latency_ms: u64,
    pub dirty_high_watermark_pct: u8,
}

impl Default for CacheConfig {
    fn default() -> Self {
        Self {
            block_size: 4096,
            l1_capacity_blocks: 256,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::WriteThrough,
            eviction_policy: EvictionPolicy::Lru,
            defer_latency_ms: 1000,
            dirty_high_watermark_pct: 75,
        }
    }
}

#[derive(Debug, Default, Clone)]
pub struct CacheStats {
    pub read_requests: u64,
    pub write_requests: u64,
    pub l1_read_hits: u64,
    pub l2_read_hits: u64,
    pub read_misses: u64,
    pub write_hits: u64,
    pub write_misses: u64,
    pub deferred_flushes: u64,
    pub evictions: u64,
    pub demotions_to_l2: u64,
    pub trim_invalidations: u64,
    pub bytes_read: u64,
    pub bytes_written: u64,
    pub dirty_blocks: usize,
}

impl CacheStats {
    pub fn read_hit_rate(&self) -> f64 {
        let total = self.l1_read_hits + self.l2_read_hits + self.read_misses;
        if total == 0 {
            0.0
        } else {
            ((self.l1_read_hits + self.l2_read_hits) as f64) / (total as f64)
        }
    }
}

#[derive(Debug, Clone)]
struct L1Slot {
    data: Vec<u8>,
    dirty: bool,
    last_used: u64,
    dirty_since_ms: u64,
    referenced: bool,
    in_am: bool,
}

/// Clean-room user-mode block cache engine (L1 RAM + optional persistent L2 tier).
pub struct CacheEngine<D: BlockDevice> {
    backend: D,
    config: CacheConfig,
    l1: HashMap<u64, L1Slot>,
    l2: Option<L2Cache>,
    lru_clock: u64,
    // Clock eviction state
    clock_ring: Vec<u64>,
    clock_hand: usize,
    // 2Q eviction state (A1in FIFO, Am LRU, A1out ghost FIFO)
    a1_in: VecDeque<u64>,
    am: VecDeque<u64>,
    a1_out: VecDeque<u64>,
    a1_out_set: HashSet<u64>,
    now_ms: u64,
    stats: CacheStats,
}

impl<D: BlockDevice> CacheEngine<D> {
    pub fn new(backend: D, config: CacheConfig, l2: Option<L2Cache>) -> io::Result<Self> {
        if !config.block_size.is_power_of_two() || config.block_size == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "block_size must be a positive power of two",
            ));
        }
        if config.l1_capacity_blocks == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "l1_capacity_blocks must be > 0",
            ));
        }
        let cap = config.l1_capacity_blocks;
        Ok(Self {
            backend,
            l1: HashMap::with_capacity(cap),
            config,
            l2,
            lru_clock: 0,
            clock_ring: Vec::with_capacity(cap),
            clock_hand: 0,
            a1_in: VecDeque::with_capacity(cap),
            am: VecDeque::with_capacity(cap),
            a1_out: VecDeque::with_capacity(cap),
            a1_out_set: HashSet::with_capacity(cap),
            now_ms: 0,
            stats: CacheStats::default(),
        })
    }

    pub fn config(&self) -> &CacheConfig {
        &self.config
    }

    pub fn stats(&self) -> CacheStats {
        let mut s = self.stats.clone();
        s.dirty_blocks = self.dirty_count();
        s
    }

    pub fn backend(&self) -> &D {
        &self.backend
    }

    pub fn backend_mut(&mut self) -> &mut D {
        &mut self.backend
    }

    pub fn into_backend(self) -> D {
        self.backend
    }

    pub fn l1_len(&self) -> usize {
        self.l1.len()
    }

    pub fn l2_len(&self) -> usize {
        self.l2.as_ref().map_or(0, L2Cache::len)
    }

    pub fn advance_time_ms(&mut self, delta_ms: u64) {
        self.now_ms = self.now_ms.saturating_add(delta_ms);
    }

    pub fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        check_bounds(self.backend.size(), offset, buf.len() as u64)?;
        self.stats.read_requests += 1;
        self.stats.bytes_read += buf.len() as u64;
        if buf.is_empty() {
            return Ok(());
        }

        let bs = self.config.block_size as u64;
        let mut remaining = buf.len();
        let mut cur_off = offset;
        let mut buf_pos = 0usize;

        while remaining > 0 {
            let block_id = cur_off / bs;
            let in_block = (cur_off % bs) as usize;
            let chunk = remaining.min(self.config.block_size - in_block);

            self.read_block_slice(block_id, in_block, &mut buf[buf_pos..buf_pos + chunk])?;

            cur_off += chunk as u64;
            buf_pos += chunk;
            remaining -= chunk;
        }
        Ok(())
    }

    pub fn write_at(&mut self, offset: u64, data: &[u8]) -> io::Result<()> {
        check_bounds(self.backend.size(), offset, data.len() as u64)?;
        self.stats.write_requests += 1;
        self.stats.bytes_written += data.len() as u64;
        if data.is_empty() {
            return Ok(());
        }

        let bs = self.config.block_size as u64;
        let mut remaining = data.len();
        let mut cur_off = offset;
        let mut data_pos = 0usize;

        while remaining > 0 {
            let block_id = cur_off / bs;
            let in_block = (cur_off % bs) as usize;
            let chunk = remaining.min(self.config.block_size - in_block);

            self.write_block_slice(block_id, in_block, &data[data_pos..data_pos + chunk])?;

            cur_off += chunk as u64;
            data_pos += chunk;
            remaining -= chunk;
        }

        if self.config.write_policy == WritePolicy::DeferWrite {
            self.maybe_flush_watermark()?;
        }

        Ok(())
    }

    /// Flushes dirty L1 blocks whose age >= `defer_latency_ms`.
    pub fn tick_flush(&mut self) -> io::Result<usize> {
        let latency = self.config.defer_latency_ms;
        let now = self.now_ms;
        let mut due: Vec<u64> = self
            .l1
            .iter()
            .filter(|(_, slot)| slot.dirty && now.saturating_sub(slot.dirty_since_ms) >= latency)
            .map(|(&block_id, _)| block_id)
            .collect();
        due.sort_unstable();

        let count = due.len();
        for block_id in due {
            self.flush_single_block(block_id)?;
        }
        if count > 0 {
            self.backend.flush()?;
        }
        Ok(count)
    }

    /// Flushes all dirty L1 blocks to the backend and persists L2 metadata.
    pub fn flush(&mut self) -> io::Result<()> {
        let mut dirty_ids: Vec<u64> = self
            .l1
            .iter()
            .filter(|(_, slot)| slot.dirty)
            .map(|(&block_id, _)| block_id)
            .collect();
        dirty_ids.sort_unstable();

        for block_id in dirty_ids {
            self.flush_single_block(block_id)?;
        }
        self.backend.flush()?;
        if let Some(l2) = self.l2.as_mut() {
            l2.flush_metadata()?;
        }
        Ok(())
    }

    /// Discards a byte range: invalidates matching L1/L2 entries and forwards TRIM to backend.
    pub fn trim(&mut self, offset: u64, len: u64) -> io::Result<()> {
        check_bounds(self.backend.size(), offset, len)?;
        if len == 0 {
            return Ok(());
        }

        let bs = self.config.block_size as u64;
        let first_block = offset / bs;
        let last_block = (offset + len - 1) / bs;

        for block_id in first_block..=last_block {
            let b_start = block_id * bs;
            let b_end = b_start + bs;
            let fully_covered = offset <= b_start && (offset + len) >= b_end;

            if !fully_covered {
                // Flush partial edge blocks first so unrelated bytes are preserved.
                if self.l1.get(&block_id).is_some_and(|s| s.dirty) {
                    self.flush_single_block(block_id)?;
                }
            }
            if self.l1.remove(&block_id).is_some() {
                self.remove_from_eviction_tracking(block_id);
                self.stats.trim_invalidations += 1;
            }
            if let Some(l2) = self.l2.as_mut() {
                if l2.invalidate(block_id)? {
                    self.stats.trim_invalidations += 1;
                }
            }
            if self.a1_out_set.remove(&block_id) {
                self.a1_out.retain(|&id| id != block_id);
            }
        }

        self.backend.trim(offset, len)
    }

    fn read_block_slice(&mut self, block_id: u64, in_block: usize, out: &mut [u8]) -> io::Result<()> {
        // 1. Always check L1 first (guarantees Read-Your-Own-Writes for dirty WriteOnly blocks).
        if self.l1.contains_key(&block_id) {
            self.record_l1_hit(block_id);
            let slot = self.l1.get(&block_id).unwrap();
            out.copy_from_slice(&slot.data[in_block..in_block + out.len()]);
            self.stats.l1_read_hits += 1;
            return Ok(());
        }

        // WriteOnly mode does not populate cache on reads.
        if self.config.mode == CacheMode::WriteOnly {
            self.stats.read_misses += 1;
            let off = block_id * self.config.block_size as u64 + in_block as u64;
            return self.backend.read_at(off, out);
        }

        // 2. Check L2 tier if enabled.
        let mut block_buf = vec![0u8; self.config.block_size];
        if let Some(l2) = self.l2.as_mut() {
            if l2.get(block_id, &mut block_buf)? {
                out.copy_from_slice(&block_buf[in_block..in_block + out.len()]);
                self.stats.l2_read_hits += 1;
                self.insert_l1(block_id, block_buf, false)?;
                return Ok(());
            }
        }

        // 3. Cache miss: read full valid portion of block from backend and populate L1.
        self.stats.read_misses += 1;
        let read_len = self.valid_block_len(block_id);
        let b_off = block_id * self.config.block_size as u64;
        self.backend.read_at(b_off, &mut block_buf[..read_len])?;
        out.copy_from_slice(&block_buf[in_block..in_block + out.len()]);
        self.insert_l1(block_id, block_buf, false)?;
        Ok(())
    }

    fn write_block_slice(&mut self, block_id: u64, in_block: usize, data: &[u8]) -> io::Result<()> {
        let bs = self.config.block_size;
        let is_full_block = in_block == 0 && data.len() == bs;
        let b_off = block_id * bs as u64;

        match self.config.mode {
            CacheMode::ReadOnly => {
                // Keep backend authoritative; invalidate L2 and update/invalidate L1.
                self.backend.write_at(b_off + in_block as u64, data)?;
                if let Some(l2) = self.l2.as_mut() {
                    l2.invalidate(block_id)?;
                }
                if let Some(slot) = self.l1.get_mut(&block_id) {
                    slot.data[in_block..in_block + data.len()].copy_from_slice(data);
                    slot.dirty = false;
                    self.record_l1_hit(block_id);
                    self.stats.write_hits += 1;
                } else {
                    self.stats.write_misses += 1;
                }
                Ok(())
            }
            CacheMode::WriteOnly | CacheMode::ReadWrite => {
                // Never leave stale data in L2.
                if let Some(l2) = self.l2.as_mut() {
                    l2.invalidate(block_id)?;
                }

                let defer = self.config.write_policy == WritePolicy::DeferWrite;
                if defer {
                    if let Some(slot) = self.l1.get_mut(&block_id) {
                        slot.data[in_block..in_block + data.len()].copy_from_slice(data);
                        if !slot.dirty {
                            slot.dirty = true;
                            slot.dirty_since_ms = self.now_ms;
                        }
                        self.record_l1_hit(block_id);
                        self.stats.write_hits += 1;
                    } else {
                        self.stats.write_misses += 1;
                        let mut block_buf = vec![0u8; bs];
                        if !is_full_block {
                            let valid_len = self.valid_block_len(block_id);
                            self.backend.read_at(b_off, &mut block_buf[..valid_len])?;
                        }
                        block_buf[in_block..in_block + data.len()].copy_from_slice(data);
                        self.insert_l1(block_id, block_buf, true)?;
                    }
                    Ok(())
                } else {
                    // WriteThrough: write to backend immediately, update L1 if present (or insert).
                    self.backend.write_at(b_off + in_block as u64, data)?;
                    if let Some(slot) = self.l1.get_mut(&block_id) {
                        slot.data[in_block..in_block + data.len()].copy_from_slice(data);
                        slot.dirty = false;
                        self.record_l1_hit(block_id);
                        self.stats.write_hits += 1;
                    } else {
                        self.stats.write_misses += 1;
                        let mut block_buf = vec![0u8; bs];
                        if !is_full_block {
                            let valid_len = self.valid_block_len(block_id);
                            // Backend already holds the newly written slice.
                            self.backend.read_at(b_off, &mut block_buf[..valid_len])?;
                        } else {
                            block_buf.copy_from_slice(data);
                        }
                        self.insert_l1(block_id, block_buf, false)?;
                    }
                    Ok(())
                }
            }
        }
    }

    fn record_l1_hit(&mut self, block_id: u64) {
        self.lru_clock += 1;
        let clock = self.lru_clock;
        let mut promote_am = false;
        if let Some(slot) = self.l1.get_mut(&block_id) {
            slot.last_used = clock;
            slot.referenced = true;
            promote_am = slot.in_am;
        }
        if self.config.eviction_policy == EvictionPolicy::TwoQ && promote_am {
            self.am.retain(|&id| id != block_id);
            self.am.push_back(block_id);
        }
    }

    fn remove_from_eviction_tracking(&mut self, block_id: u64) {
        match self.config.eviction_policy {
            EvictionPolicy::Lru => {}
            EvictionPolicy::Clock => {
                if let Some(pos) = self.clock_ring.iter().position(|&id| id == block_id) {
                    self.clock_ring.swap_remove(pos);
                    if self.clock_hand >= self.clock_ring.len() {
                        self.clock_hand = 0;
                    }
                }
            }
            EvictionPolicy::TwoQ => {
                self.a1_in.retain(|&id| id != block_id);
                self.am.retain(|&id| id != block_id);
            }
        }
    }

    fn insert_l1(&mut self, block_id: u64, data: Vec<u8>, dirty: bool) -> io::Result<()> {
        let already_present = self.l1.contains_key(&block_id);
        if !already_present && self.l1.len() >= self.config.l1_capacity_blocks {
            self.evict_one_l1()?;
        }

        let in_am = if already_present {
            self.l1.get(&block_id).is_some_and(|s| s.in_am)
        } else {
            match self.config.eviction_policy {
                EvictionPolicy::Lru => false,
                EvictionPolicy::Clock => {
                    self.clock_ring.push(block_id);
                    false
                }
                EvictionPolicy::TwoQ => {
                    if self.a1_out_set.remove(&block_id) {
                        self.a1_out.retain(|&id| id != block_id);
                        self.am.push_back(block_id);
                        true
                    } else {
                        self.a1_in.push_back(block_id);
                        false
                    }
                }
            }
        };

        self.lru_clock += 1;
        self.l1.insert(
            block_id,
            L1Slot {
                data,
                dirty,
                last_used: self.lru_clock,
                dirty_since_ms: if dirty { self.now_ms } else { 0 },
                referenced: true,
                in_am,
            },
        );
        Ok(())
    }

    fn select_victim_id(&mut self) -> u64 {
        match self.config.eviction_policy {
            EvictionPolicy::Lru => self
                .l1
                .iter()
                .min_by_key(|(_, slot)| slot.last_used)
                .map(|(&id, _)| id)
                .expect("L1 cache cannot be empty during eviction"),
            EvictionPolicy::Clock => {
                debug_assert!(!self.clock_ring.is_empty());
                loop {
                    if self.clock_hand >= self.clock_ring.len() {
                        self.clock_hand = 0;
                    }
                    let id = self.clock_ring[self.clock_hand];
                    let slot = self.l1.get_mut(&id).expect("clock_ring out of sync with l1");
                    if slot.referenced {
                        slot.referenced = false;
                        self.clock_hand = (self.clock_hand + 1) % self.clock_ring.len();
                    } else {
                        self.clock_ring.swap_remove(self.clock_hand);
                        if self.clock_hand >= self.clock_ring.len() {
                            self.clock_hand = 0;
                        }
                        return id;
                    }
                }
            }
            EvictionPolicy::TwoQ => {
                let a1_target = (self.config.l1_capacity_blocks / 4).max(1);
                let evict_from_a1 =
                    !self.a1_in.is_empty() && (self.a1_in.len() > a1_target || self.am.is_empty());
                if evict_from_a1 {
                    let id = self.a1_in.pop_front().unwrap();
                    // Track ghost entry in A1out (bounded to L1 capacity).
                    if self.a1_out.len() >= self.config.l1_capacity_blocks {
                        if let Some(old) = self.a1_out.pop_front() {
                            self.a1_out_set.remove(&old);
                        }
                    }
                    if self.a1_out_set.insert(id) {
                        self.a1_out.push_back(id);
                    }
                    id
                } else {
                    self.am
                        .pop_front()
                        .expect("2Q queues cannot both be empty during eviction")
                }
            }
        }
    }

    fn evict_one_l1(&mut self) -> io::Result<()> {
        let victim_id = self.select_victim_id();
        let victim = self.l1.remove(&victim_id).unwrap();
        self.stats.evictions += 1;

        if victim.dirty {
            // Invariant 3: never evict a dirty block without flushing to backend first.
            let write_len = self.valid_block_len(victim_id);
            self.backend
                .write_at(victim_id * self.config.block_size as u64, &victim.data[..write_len])?;
            self.stats.deferred_flushes += 1;
        }

        // Demote clean (or now-flushed) block to L2 in read-caching modes.
        if self.config.mode != CacheMode::WriteOnly {
            if let Some(l2) = self.l2.as_mut() {
                l2.put(victim_id, &victim.data)?;
                self.stats.demotions_to_l2 += 1;
            }
        }
        Ok(())
    }

    fn flush_single_block(&mut self, block_id: u64) -> io::Result<()> {
        let write_len = self.valid_block_len(block_id);
        let b_off = block_id * self.config.block_size as u64;
        if let Some(slot) = self.l1.get_mut(&block_id) {
            if slot.dirty {
                self.backend.write_at(b_off, &slot.data[..write_len])?;
                slot.dirty = false;
                slot.dirty_since_ms = 0;
                self.stats.deferred_flushes += 1;
            }
        }
        Ok(())
    }

    fn maybe_flush_watermark(&mut self) -> io::Result<()> {
        let threshold =
            (self.config.l1_capacity_blocks * self.config.dirty_high_watermark_pct as usize) / 100;
        let threshold = threshold.max(1);
        if self.dirty_count() >= threshold {
            // Flush oldest dirty blocks down to half the watermark.
            let target = threshold / 2;
            let mut dirty: Vec<(u64, u64)> = self
                .l1
                .iter()
                .filter(|(_, s)| s.dirty)
                .map(|(&id, s)| (s.dirty_since_ms, id))
                .collect();
            dirty.sort_unstable();
            let to_flush = dirty.len().saturating_sub(target);
            for (_, id) in dirty.into_iter().take(to_flush) {
                self.flush_single_block(id)?;
            }
        }
        Ok(())
    }

    fn dirty_count(&self) -> usize {
        self.l1.values().filter(|s| s.dirty).count()
    }

    fn valid_block_len(&self, block_id: u64) -> usize {
        let bs = self.config.block_size as u64;
        let start = block_id * bs;
        let rem = self.backend.size().saturating_sub(start);
        rem.min(bs) as usize
    }
}
