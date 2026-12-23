use std::fs;
use std::path::PathBuf;

use primocache_clone_engine::{
    CacheConfig, CacheEngine, CacheMode, EvictionPolicy, L2Cache, MemoryDevice, WritePolicy,
};

fn run_demo(policy: EvictionPolicy) -> std::io::Result<()> {
    let block_size = 4096;
    let total_blocks = 256; // 1 MiB virtual volume
    let dev = MemoryDevice::new(block_size * total_blocks);

    let l2_path: PathBuf = std::env::temp_dir().join(format!("primocache_demo_{policy:?}.l2"));
    let _ = fs::remove_file(&l2_path);
    let l2 = L2Cache::open_or_create(&l2_path, block_size, 128)?;

    let config = CacheConfig {
        block_size,
        l1_capacity_blocks: 16,
        mode: CacheMode::ReadWrite,
        write_policy: WritePolicy::DeferWrite,
        eviction_policy: policy,
        defer_latency_ms: 500,
        dirty_high_watermark_pct: 75,
    };

    let mut engine = CacheEngine::new(dev, config, Some(l2))?;
    let mut buf = vec![0u8; block_size];

    // Hot working set (12 blocks) + sequential cold scan (16 blocks per round).
    for round in 0..8u64 {
        for b in 0..12u64 {
            let off = b * block_size as u64;
            engine.read_at(off, &mut buf)?;
        }
        for c in 0..16u64 {
            let cold = (40 + (round * 16 + c) % 160) * block_size as u64;
            engine.read_at(cold, &mut buf)?;
        }
        engine.advance_time_ms(200);
        let _ = engine.tick_flush()?;
    }

    engine.flush()?;
    let stats = engine.stats();

    println!(
        "{:<6?} | L1 hits: {:>3} | L2 hits: {:>3} | Misses: {:>3} | Hit rate: {:>5.1}% | Backend reads: {:>3}",
        policy,
        stats.l1_read_hits,
        stats.l2_read_hits,
        stats.read_misses,
        stats.read_hit_rate() * 100.0,
        engine.backend().reads,
    );

    let _ = fs::remove_file(&l2_path);
    Ok(())
}

fn main() -> std::io::Result<()> {
    println!("=== Eviction Policy Comparison (Hot 12 + Cold Scan 16, L1=16) ===");
    for policy in [
        EvictionPolicy::Lru,
        EvictionPolicy::Clock,
        EvictionPolicy::TwoQ,
    ] {
        run_demo(policy)?;
    }
    Ok(())
}
