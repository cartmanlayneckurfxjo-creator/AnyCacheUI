pub mod cache;
pub mod device;
pub mod l2;

pub use cache::{CacheConfig, CacheEngine, CacheMode, CacheStats, EvictionPolicy, WritePolicy};
pub use device::{BlockDevice, FileDevice, MemoryDevice};
pub use l2::L2Cache;

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;

    fn temp_l2_path(name: &str) -> PathBuf {
        let mut p = std::env::temp_dir();
        p.push(format!(
            "primocache_clone_test_{}_{}.l2",
            name,
            std::process::id()
        ));
        let _ = fs::remove_file(&p);
        p
    }

    #[test]
    fn read_only_caches_and_write_invalidates_l2() {
        let mut dev = MemoryDevice::new(4096 * 4);
        dev.write_at(0, &[0xAA; 4096]).unwrap();
        dev.reset_counters();

        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 1,
            mode: CacheMode::ReadOnly,
            write_policy: WritePolicy::WriteThrough,
            ..Default::default()
        };
        let l2_path = temp_l2_path("ro_l2");
        let l2 = L2Cache::open_or_create(&l2_path, 4096, 4).unwrap();
        let mut engine = CacheEngine::new(dev, cfg, Some(l2)).unwrap();

        let mut buf = vec![0u8; 4096];
        engine.read_at(0, &mut buf).unwrap();
        assert!(buf.iter().all(|&b| b == 0xAA));
        assert_eq!(engine.backend().reads, 1);

        // Read block 1 -> evicts block 0 from L1 and demotes to L2.
        engine.read_at(4096, &mut buf).unwrap();
        assert_eq!(engine.stats().demotions_to_l2, 1);
        assert_eq!(engine.l2_len(), 1);

        // Write block 0 -> must immediately write to backend and invalidate L2.
        engine.write_at(0, &[0xBB; 4096]).unwrap();
        assert_eq!(engine.l2_len(), 0);

        engine.read_at(0, &mut buf).unwrap();
        assert!(buf.iter().all(|&b| b == 0xBB));
        let _ = fs::remove_file(&l2_path);
    }

    #[test]
    fn defer_write_buffers_and_flushes_on_latency() {
        let dev = MemoryDevice::new(4096 * 8);
        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 8,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::DeferWrite,
            defer_latency_ms: 500,
            dirty_high_watermark_pct: 90,
            ..Default::default()
        };
        let mut engine = CacheEngine::new(dev, cfg, None).unwrap();

        engine.write_at(0, &[0x11; 4096]).unwrap();
        assert_eq!(engine.backend().writes, 0);
        assert_eq!(engine.stats().dirty_blocks, 1);

        engine.advance_time_ms(300);
        assert_eq!(engine.tick_flush().unwrap(), 0);
        assert_eq!(engine.backend().writes, 0);

        engine.advance_time_ms(200);
        assert_eq!(engine.tick_flush().unwrap(), 1);
        assert_eq!(engine.backend().writes, 1);
        assert_eq!(engine.stats().dirty_blocks, 0);
        assert!(engine.backend().as_slice()[..4096].iter().all(|&b| b == 0x11));
    }

    #[test]
    fn defer_write_flushes_on_high_watermark() {
        let dev = MemoryDevice::new(4096 * 10);
        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 4,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::DeferWrite,
            defer_latency_ms: 10_000,
            dirty_high_watermark_pct: 75, // threshold = 3
            ..Default::default()
        };
        let mut engine = CacheEngine::new(dev, cfg, None).unwrap();

        for i in 0..3 {
            engine.write_at((i * 4096) as u64, &[i as u8 + 1; 4096]).unwrap();
        }
        // Watermark hit on 3rd dirty block -> flushes down to target (1 dirty left).
        assert!(engine.backend().writes >= 2);
        assert!(engine.stats().dirty_blocks < 3);
    }

    #[test]
    fn eviction_flushes_dirty_and_demotes_clean_to_l2() {
        let dev = MemoryDevice::new(4096 * 4);
        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 1,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::DeferWrite,
            defer_latency_ms: 10_000,
            dirty_high_watermark_pct: 100,
            ..Default::default()
        };
        let l2_path = temp_l2_path("evict_dirty");
        let l2 = L2Cache::open_or_create(&l2_path, 4096, 4).unwrap();
        let mut engine = CacheEngine::new(dev, cfg, Some(l2)).unwrap();

        engine.write_at(0, &[0x55; 4096]).unwrap();
        engine.write_at(4096, &[0x66; 4096]).unwrap();

        // Block 0 must have been flushed to backend before eviction and demoted to L2.
        assert!(engine.backend().as_slice()[..4096].iter().all(|&b| b == 0x55));
        assert_eq!(engine.stats().evictions, 1);
        assert_eq!(engine.stats().demotions_to_l2, 1);

        // Reading block 0 should hit L2.
        let mut buf = vec![0u8; 4096];
        engine.read_at(0, &mut buf).unwrap();
        assert!(buf.iter().all(|&b| b == 0x55));
        assert_eq!(engine.stats().l2_read_hits, 1);
        let _ = fs::remove_file(&l2_path);
    }

    #[test]
    fn l2_persistence_and_corrupt_header_recovery() {
        let path = temp_l2_path("persist");
        {
            let mut l2 = L2Cache::open_or_create(&path, 4096, 4).unwrap();
            l2.put(2, &[0x77; 4096]).unwrap();
            l2.flush_metadata().unwrap();
        }
        {
            let mut l2 = L2Cache::open_or_create(&path, 4096, 4).unwrap();
            assert_eq!(l2.recovered_entries, 1);
            let mut buf = vec![0u8; 4096];
            assert!(l2.get(2, &mut buf).unwrap());
            assert!(buf.iter().all(|&b| b == 0x77));
        }

        // Corrupt header magic and verify safe reset instead of error/stale data.
        let mut bytes = fs::read(&path).unwrap();
        bytes[0] ^= 0xFF;
        fs::write(&path, &bytes).unwrap();

        {
            let l2 = L2Cache::open_or_create(&path, 4096, 4).unwrap();
            assert_eq!(l2.recovered_entries, 0);
            assert!(l2.is_empty());
        }
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn trim_invalidates_l1_and_l2_and_forwards() {
        let dev = MemoryDevice::new(4096 * 4);
        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 4,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::DeferWrite,
            defer_latency_ms: 10_000,
            dirty_high_watermark_pct: 100,
            ..Default::default()
        };
        let l2_path = temp_l2_path("trim");
        let l2 = L2Cache::open_or_create(&l2_path, 4096, 4).unwrap();
        let mut engine = CacheEngine::new(dev, cfg, Some(l2)).unwrap();

        engine.write_at(4096, &[0xCC; 4096]).unwrap();
        engine.trim(4096, 4096).unwrap();

        let mut buf = vec![0u8; 4096];
        engine.read_at(4096, &mut buf).unwrap();
        assert!(buf.iter().all(|&b| b == 0));
        assert_eq!(engine.backend().trims, 1);
        let _ = fs::remove_file(&l2_path);
    }

    #[test]
    fn unaligned_partial_block_rw_and_bounds() {
        let dev = MemoryDevice::new(4096 * 2 + 100);
        let cfg = CacheConfig {
            block_size: 4096,
            l1_capacity_blocks: 2,
            mode: CacheMode::ReadWrite,
            write_policy: WritePolicy::DeferWrite,
            defer_latency_ms: 10_000,
            dirty_high_watermark_pct: 100,
            ..Default::default()
        };
        let mut engine = CacheEngine::new(dev, cfg, None).unwrap();

        assert!(engine.read_at(4096 * 3, &mut [0u8; 10]).is_err());

        let payload = b"hello block cache!";
        engine.write_at(4090, payload).unwrap(); // spans block 0 and block 1
        engine.write_at(4096 * 2 + 90, &[1, 2, 3, 4, 5]).unwrap(); // tail partial block

        let mut read_back = vec![0u8; payload.len()];
        engine.read_at(4090, &mut read_back).unwrap();
        assert_eq!(&read_back, payload);

        engine.flush().unwrap();
        assert_eq!(
            &engine.backend().as_slice()[4090..4090 + payload.len()],
            payload
        );
        assert_eq!(
            &engine.backend().as_slice()[4096 * 2 + 90..4096 * 2 + 95],
            &[1, 2, 3, 4, 5]
        );
    }

    struct XorShift64(u64);
    impl XorShift64 {
        fn next(&mut self) -> u64 {
            let mut x = self.0;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            self.0 = x;
            x
        }
    }

    #[test]
    fn twoq_scan_resistance_beats_lru() {
        let bs = 4096usize;
        let cap = 8usize;
        let hot_blocks = 6u64;
        let total_blocks = 64u64;

        let run_policy = |policy: EvictionPolicy| -> u64 {
            let dev = MemoryDevice::new(bs * total_blocks as usize);
            let cfg = CacheConfig {
                block_size: bs,
                l1_capacity_blocks: cap,
                mode: CacheMode::ReadOnly,
                write_policy: WritePolicy::WriteThrough,
                eviction_policy: policy,
                ..Default::default()
            };
            let mut engine = CacheEngine::new(dev, cfg, None).unwrap();
            let mut buf = vec![0u8; bs];

            // Warm hot set into Am (access twice with a small cold push so they enter A1out then Am).
            for _ in 0..2 {
                for b in 0..hot_blocks {
                    engine.read_at(b * bs as u64, &mut buf).unwrap();
                }
                for cold in 40..44u64 {
                    engine.read_at(cold * bs as u64, &mut buf).unwrap();
                }
            }
            // Run a sequential cold scan larger than L1 capacity.
            for cold in 20..36u64 {
                engine.read_at(cold * bs as u64, &mut buf).unwrap();
            }
            // Measure hits on hot set after cold scan.
            let before_hits = engine.stats().l1_read_hits;
            for b in 0..hot_blocks {
                engine.read_at(b * bs as u64, &mut buf).unwrap();
            }
            engine.stats().l1_read_hits - before_hits
        };

        let lru_hits = run_policy(EvictionPolicy::Lru);
        let twoq_hits = run_policy(EvictionPolicy::TwoQ);
        assert!(
            twoq_hits > lru_hits,
            "expected 2Q ({twoq_hits}) to retain more hot blocks than LRU ({lru_hits})"
        );
    }

    #[test]
    fn file_device_end_to_end_with_l2_restart() {
        let disk_path = temp_l2_path("file_disk");
        let l2_path = temp_l2_path("file_l2");
        let bs = 4096usize;
        let disk_size = (bs * 16) as u64;

        {
            let dev = FileDevice::open_or_create(&disk_path, disk_size).unwrap();
            let l2 = L2Cache::open_or_create(&l2_path, bs, 8).unwrap();
            let cfg = CacheConfig {
                block_size: bs,
                l1_capacity_blocks: 2,
                mode: CacheMode::ReadWrite,
                write_policy: WritePolicy::DeferWrite,
                eviction_policy: EvictionPolicy::TwoQ,
                defer_latency_ms: 500,
                dirty_high_watermark_pct: 100,
            };
            let mut engine = CacheEngine::new(dev, cfg, Some(l2)).unwrap();

            // Write 4 blocks (causes evictions + demotions to L2) and partial unaligned write.
            for i in 0..4u64 {
                engine
                    .write_at(i * bs as u64, &vec![(0x10 + i) as u8; bs])
                    .unwrap();
            }
            engine.write_at(4096 + 123, b"file-backed!").unwrap();
            engine.trim((6 * bs) as u64, bs as u64).unwrap();
            engine.flush().unwrap();
        }

        // Reopen both backing file and L2 cache, verify L2 recovery and data integrity.
        {
            let dev = FileDevice::open_or_create(&disk_path, disk_size).unwrap();
            let l2 = L2Cache::open_or_create(&l2_path, bs, 8).unwrap();
            assert!(l2.recovered_entries > 0, "expected recovered L2 entries");

            let cfg = CacheConfig {
                block_size: bs,
                l1_capacity_blocks: 2,
                mode: CacheMode::ReadWrite,
                write_policy: WritePolicy::WriteThrough,
                eviction_policy: EvictionPolicy::Clock,
                ..Default::default()
            };
            let mut engine = CacheEngine::new(dev, cfg, Some(l2)).unwrap();

            let mut buf = vec![0u8; bs];
            engine.read_at(0, &mut buf).unwrap();
            assert!(buf.iter().all(|&b| b == 0x10));

            let mut tag = [0u8; 12];
            engine.read_at(4096 + 123, &mut tag).unwrap();
            assert_eq!(&tag, b"file-backed!");

            let mut trimmed = vec![0xFFu8; bs];
            engine.read_at((6 * bs) as u64, &mut trimmed).unwrap();
            assert!(trimmed.iter().all(|&b| b == 0));
        }

        let _ = fs::remove_file(&disk_path);
        let _ = fs::remove_file(&l2_path);
    }

    #[test]
    fn differential_randomized_workload_matches_reference() {
        let modes = [
            (CacheMode::ReadOnly, WritePolicy::WriteThrough),
            (CacheMode::WriteOnly, WritePolicy::DeferWrite),
            (CacheMode::WriteOnly, WritePolicy::WriteThrough),
            (CacheMode::ReadWrite, WritePolicy::WriteThrough),
            (CacheMode::ReadWrite, WritePolicy::DeferWrite),
        ];
        let policies = [
            EvictionPolicy::Lru,
            EvictionPolicy::Clock,
            EvictionPolicy::TwoQ,
        ];

        for (p_idx, eviction_policy) in policies.into_iter().enumerate() {
            for (idx, (mode, policy)) in modes.into_iter().enumerate() {
                let size = 4096 * 12;
                let mut reference = MemoryDevice::new(size);
                let backend = MemoryDevice::new(size);
                let cfg = CacheConfig {
                    block_size: 4096,
                    l1_capacity_blocks: 4,
                    mode,
                    write_policy: policy,
                    eviction_policy,
                    defer_latency_ms: 200,
                    dirty_high_watermark_pct: 75,
                };
                let l2_path = temp_l2_path(&format!("diff_{p_idx}_{idx}"));
                let l2 = L2Cache::open_or_create(&l2_path, 4096, 6).unwrap();
                let mut engine = CacheEngine::new(backend, cfg, Some(l2)).unwrap();
                let mut rng =
                    XorShift64(0xDEAD_BEEF_CAFE_0001 + (p_idx as u64 * 100) + idx as u64);

                for _ in 0..400 {
                    let op = rng.next() % 10;
                    let off = (rng.next() as usize) % (size - 1);
                    let max_len = (size - off).min(6000);
                    let len = ((rng.next() as usize) % max_len).max(1);

                    match op {
                        0..=4 => {
                            let mut a = vec![0u8; len];
                            let mut b = vec![0u8; len];
                            reference.read_at(off as u64, &mut a).unwrap();
                            engine.read_at(off as u64, &mut b).unwrap();
                            assert_eq!(
                                a, b,
                                "read mismatch ev={eviction_policy:?} mode={mode:?} policy={policy:?}"
                            );
                        }
                        5..=7 => {
                            let data: Vec<u8> = (0..len)
                                .map(|i| ((rng.next() as usize + i) & 0xFF) as u8)
                                .collect();
                            reference.write_at(off as u64, &data).unwrap();
                            engine.write_at(off as u64, &data).unwrap();
                        }
                        8 => {
                            reference.trim(off as u64, len as u64).unwrap();
                            engine.trim(off as u64, len as u64).unwrap();
                        }
                        _ => {
                            engine.advance_time_ms(100);
                            engine.tick_flush().unwrap();
                        }
                    }
                }

                engine.flush().unwrap();
                assert_eq!(
                    reference.as_slice(),
                    engine.backend().as_slice(),
                    "final backend mismatch ev={eviction_policy:?} mode={mode:?} policy={policy:?}"
                );
                let _ = fs::remove_file(&l2_path);
            }
        }
    }
}
