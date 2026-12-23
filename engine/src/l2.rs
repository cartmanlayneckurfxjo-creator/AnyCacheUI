use std::collections::HashMap;
use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

const MAGIC: &[u8; 8] = b"PCL2CACH";
const VERSION: u32 = 1;
const HEADER_SIZE: usize = 64;
const INDEX_ENTRY_SIZE: usize = 20; // block_id (8) + slot (4) + last_used (8)

#[derive(Debug, Clone, Copy)]
struct L2Entry {
    slot: u32,
    last_used: u64,
}

/// Persistent clean-only L2 cache tier backed by a file (prototype)
/// representing a dedicated raw SSD/NVMe partition in kernel mode.
pub struct L2Cache {
    path: PathBuf,
    file: File,
    block_size: usize,
    capacity_blocks: usize,
    generation: u64,
    clock: u64,
    dirty_metadata: bool,
    entries: HashMap<u64, L2Entry>,
    slot_to_block: Vec<Option<u64>>,
    pub recovered_entries: usize,
}

impl L2Cache {
    pub fn open_or_create<P: AsRef<Path>>(
        path: P,
        block_size: usize,
        capacity_blocks: usize,
    ) -> io::Result<Self> {
        if !block_size.is_power_of_two() || block_size == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "L2 block_size must be a positive power of two",
            ));
        }
        if capacity_blocks == 0 {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "L2 capacity_blocks must be > 0",
            ));
        }

        let path_buf = path.as_ref().to_path_buf();
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(&path_buf)?;

        let mut cache = Self {
            path: path_buf,
            file,
            block_size,
            capacity_blocks,
            generation: 1,
            clock: 0,
            dirty_metadata: false,
            entries: HashMap::with_capacity(capacity_blocks),
            slot_to_block: vec![None; capacity_blocks],
            recovered_entries: 0,
        };

        if cache.try_recover().unwrap_or(false) {
            cache.recovered_entries = cache.entries.len();
        } else {
            cache.reset_file()?;
        }

        Ok(cache)
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    pub fn capacity_blocks(&self) -> usize {
        self.capacity_blocks
    }

    pub fn contains(&self, block_id: u64) -> bool {
        self.entries.contains_key(&block_id)
    }

    pub fn get(&mut self, block_id: u64, out: &mut [u8]) -> io::Result<bool> {
        if out.len() != self.block_size {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "buffer size does not match L2 block_size",
            ));
        }
        let slot = match self.entries.get_mut(&block_id) {
            Some(entry) => {
                self.clock += 1;
                entry.last_used = self.clock;
                entry.slot
            }
            None => return Ok(false),
        };
        self.read_slot(slot, out)?;
        Ok(true)
    }

    pub fn put(&mut self, block_id: u64, data: &[u8]) -> io::Result<()> {
        if data.len() != self.block_size {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "data size does not match L2 block_size",
            ));
        }

        self.mark_unclean_if_needed()?;
        self.clock += 1;
        let clock = self.clock;

        let slot = if let Some(entry) = self.entries.get_mut(&block_id) {
            entry.last_used = clock;
            entry.slot
        } else {
            let slot = self.allocate_slot();
            self.slot_to_block[slot as usize] = Some(block_id);
            self.entries.insert(
                block_id,
                L2Entry {
                    slot,
                    last_used: clock,
                },
            );
            slot
        };

        self.write_slot(slot, data)?;
        Ok(())
    }

    pub fn invalidate(&mut self, block_id: u64) -> io::Result<bool> {
        if let Some(entry) = self.entries.remove(&block_id) {
            self.mark_unclean_if_needed()?;
            self.slot_to_block[entry.slot as usize] = None;
            return Ok(true);
        }
        Ok(false)
    }

    /// Persists the index table and header checksum with `clean_shutdown = 1`.
    pub fn flush_metadata(&mut self) -> io::Result<()> {
        let data_region_bytes = (self.capacity_blocks as u64) * (self.block_size as u64);
        let index_offset = HEADER_SIZE as u64 + data_region_bytes;

        let mut index_buf = Vec::with_capacity(self.entries.len() * INDEX_ENTRY_SIZE);
        for (&block_id, entry) in &self.entries {
            index_buf.extend_from_slice(&block_id.to_le_bytes());
            index_buf.extend_from_slice(&entry.slot.to_le_bytes());
            index_buf.extend_from_slice(&entry.last_used.to_le_bytes());
        }

        self.file.seek(SeekFrom::Start(index_offset))?;
        self.file.write_all(&index_buf)?;
        self.file.set_len(index_offset + index_buf.len() as u64)?;

        self.generation += 1;
        let index_crc = crc32(&index_buf);
        let header = self.encode_header(true, self.entries.len() as u32, index_crc);
        self.file.seek(SeekFrom::Start(0))?;
        self.file.write_all(&header)?;
        self.file.sync_data()?;
        self.dirty_metadata = false;
        Ok(())
    }

    fn try_recover(&mut self) -> io::Result<bool> {
        let file_len = self.file.metadata()?.len();
        if file_len < HEADER_SIZE as u64 {
            return Ok(false);
        }

        let mut header = [0u8; HEADER_SIZE];
        self.file.seek(SeekFrom::Start(0))?;
        self.file.read_exact(&mut header)?;

        if &header[0..8] != MAGIC {
            return Ok(false);
        }
        let version = u32::from_le_bytes(header[8..12].try_into().unwrap());
        let block_size = u32::from_le_bytes(header[12..16].try_into().unwrap()) as usize;
        let capacity_blocks = u32::from_le_bytes(header[16..20].try_into().unwrap()) as usize;
        let clean_shutdown = header[20];
        let entry_count = u32::from_le_bytes(header[24..28].try_into().unwrap()) as usize;
        let generation = u64::from_le_bytes(header[28..36].try_into().unwrap());
        let stored_index_crc = u32::from_le_bytes(header[36..40].try_into().unwrap());
        let stored_header_crc = u32::from_le_bytes(header[40..44].try_into().unwrap());

        if crc32(&header[0..40]) != stored_header_crc {
            return Ok(false);
        }
        if version != VERSION
            || block_size != self.block_size
            || capacity_blocks != self.capacity_blocks
            || clean_shutdown != 1
            || entry_count > self.capacity_blocks
        {
            return Ok(false);
        }

        let data_region_bytes = (self.capacity_blocks as u64) * (self.block_size as u64);
        let index_offset = HEADER_SIZE as u64 + data_region_bytes;
        let index_bytes_len = entry_count * INDEX_ENTRY_SIZE;
        if file_len < index_offset + index_bytes_len as u64 {
            return Ok(false);
        }

        let mut index_buf = vec![0u8; index_bytes_len];
        self.file.seek(SeekFrom::Start(index_offset))?;
        self.file.read_exact(&mut index_buf)?;

        if crc32(&index_buf) != stored_index_crc {
            return Ok(false);
        }

        let mut entries = HashMap::with_capacity(entry_count);
        let mut slot_to_block = vec![None; self.capacity_blocks];
        let mut max_clock = 0u64;

        for chunk in index_buf.chunks_exact(INDEX_ENTRY_SIZE) {
            let block_id = u64::from_le_bytes(chunk[0..8].try_into().unwrap());
            let slot = u32::from_le_bytes(chunk[8..12].try_into().unwrap());
            let last_used = u64::from_le_bytes(chunk[12..20].try_into().unwrap());

            if (slot as usize) >= self.capacity_blocks || slot_to_block[slot as usize].is_some() {
                return Ok(false);
            }
            slot_to_block[slot as usize] = Some(block_id);
            entries.insert(block_id, L2Entry { slot, last_used });
            if last_used > max_clock {
                max_clock = last_used;
            }
        }

        self.generation = generation;
        self.clock = max_clock;
        self.entries = entries;
        self.slot_to_block = slot_to_block;
        self.dirty_metadata = false;
        Ok(true)
    }

    fn reset_file(&mut self) -> io::Result<()> {
        self.entries.clear();
        self.slot_to_block.fill(None);
        self.clock = 0;
        self.generation = 1;
        let data_region_bytes = (self.capacity_blocks as u64) * (self.block_size as u64);
        let total_size = HEADER_SIZE as u64 + data_region_bytes;
        self.file.set_len(total_size)?;
        let header = self.encode_header(true, 0, crc32(&[]));
        self.file.seek(SeekFrom::Start(0))?;
        self.file.write_all(&header)?;
        self.file.sync_data()?;
        self.dirty_metadata = false;
        Ok(())
    }

    fn mark_unclean_if_needed(&mut self) -> io::Result<()> {
        if !self.dirty_metadata {
            let header = self.encode_header(false, 0, 0);
            self.file.seek(SeekFrom::Start(0))?;
            self.file.write_all(&header)?;
            self.dirty_metadata = true;
        }
        Ok(())
    }

    fn encode_header(&self, clean: bool, entry_count: u32, index_crc: u32) -> [u8; HEADER_SIZE] {
        let mut header = [0u8; HEADER_SIZE];
        header[0..8].copy_from_slice(MAGIC);
        header[8..12].copy_from_slice(&VERSION.to_le_bytes());
        header[12..16].copy_from_slice(&(self.block_size as u32).to_le_bytes());
        header[16..20].copy_from_slice(&(self.capacity_blocks as u32).to_le_bytes());
        header[20] = if clean { 1 } else { 0 };
        header[24..28].copy_from_slice(&entry_count.to_le_bytes());
        header[28..36].copy_from_slice(&self.generation.to_le_bytes());
        header[36..40].copy_from_slice(&index_crc.to_le_bytes());
        let header_crc = crc32(&header[0..40]);
        header[40..44].copy_from_slice(&header_crc.to_le_bytes());
        header
    }

    fn allocate_slot(&mut self) -> u32 {
        for (idx, occupant) in self.slot_to_block.iter().enumerate() {
            if occupant.is_none() {
                return idx as u32;
            }
        }
        // Evict LRU entry in L2.
        let (&victim_block, victim_entry) = self
            .entries
            .iter()
            .min_by_key(|(_, entry)| entry.last_used)
            .expect("L2 cache cannot be empty when all slots are occupied");
        let slot = victim_entry.slot;
        self.entries.remove(&victim_block);
        self.slot_to_block[slot as usize] = None;
        slot
    }

    fn slot_offset(&self, slot: u32) -> u64 {
        HEADER_SIZE as u64 + (slot as u64) * (self.block_size as u64)
    }

    fn read_slot(&mut self, slot: u32, out: &mut [u8]) -> io::Result<()> {
        let off = self.slot_offset(slot);
        self.file.seek(SeekFrom::Start(off))?;
        self.file.read_exact(out)
    }

    fn write_slot(&mut self, slot: u32, data: &[u8]) -> io::Result<()> {
        let off = self.slot_offset(slot);
        self.file.seek(SeekFrom::Start(off))?;
        self.file.write_all(data)
    }
}

impl Drop for L2Cache {
    fn drop(&mut self) {
        if self.dirty_metadata {
            let _ = self.flush_metadata();
        }
    }
}

/// Standard IEEE CRC32 (no external crates).
pub(crate) fn crc32(bytes: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for &b in bytes {
        crc ^= b as u32;
        for _ in 0..8 {
            if crc & 1 != 0 {
                crc = (crc >> 1) ^ 0xEDB8_8320;
            } else {
                crc >>= 1;
            }
        }
    }
    !crc
}
