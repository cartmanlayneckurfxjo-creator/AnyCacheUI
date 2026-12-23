use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::Path;

/// Abstract block-addressable backing storage device.
///
/// Maps conceptually to a lower Windows volume/disk device object in kernel mode.
pub trait BlockDevice {
    fn size(&self) -> u64;
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()>;
    fn write_at(&mut self, offset: u64, data: &[u8]) -> io::Result<()>;
    fn flush(&mut self) -> io::Result<()>;
    fn trim(&mut self, offset: u64, len: u64) -> io::Result<()>;
}

pub(crate) fn check_bounds(size: u64, offset: u64, len: u64) -> io::Result<()> {
    let end = offset.checked_add(len).ok_or_else(|| {
        io::Error::new(io::ErrorKind::InvalidInput, "offset + length overflow")
    })?;
    if end > size {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            format!("I/O out of bounds: end={end} > size={size}"),
        ));
    }
    Ok(())
}

/// In-memory backing device for deterministic tests and micro-benchmarks.
#[derive(Debug, Clone)]
pub struct MemoryDevice {
    data: Vec<u8>,
    pub reads: u64,
    pub writes: u64,
    pub flushes: u64,
    pub trims: u64,
    pub bytes_read: u64,
    pub bytes_written: u64,
}

impl MemoryDevice {
    pub fn new(size: usize) -> Self {
        Self {
            data: vec![0u8; size],
            reads: 0,
            writes: 0,
            flushes: 0,
            trims: 0,
            bytes_read: 0,
            bytes_written: 0,
        }
    }

    pub fn as_slice(&self) -> &[u8] {
        &self.data
    }

    pub fn reset_counters(&mut self) {
        self.reads = 0;
        self.writes = 0;
        self.flushes = 0;
        self.trims = 0;
        self.bytes_read = 0;
        self.bytes_written = 0;
    }
}

impl BlockDevice for MemoryDevice {
    fn size(&self) -> u64 {
        self.data.len() as u64
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        check_bounds(self.size(), offset, buf.len() as u64)?;
        let start = offset as usize;
        let end = start + buf.len();
        buf.copy_from_slice(&self.data[start..end]);
        self.reads += 1;
        self.bytes_read += buf.len() as u64;
        Ok(())
    }

    fn write_at(&mut self, offset: u64, data: &[u8]) -> io::Result<()> {
        check_bounds(self.size(), offset, data.len() as u64)?;
        let start = offset as usize;
        let end = start + data.len();
        self.data[start..end].copy_from_slice(data);
        self.writes += 1;
        self.bytes_written += data.len() as u64;
        Ok(())
    }

    fn flush(&mut self) -> io::Result<()> {
        self.flushes += 1;
        Ok(())
    }

    fn trim(&mut self, offset: u64, len: u64) -> io::Result<()> {
        check_bounds(self.size(), offset, len)?;
        let start = offset as usize;
        let end = start + len as usize;
        self.data[start..end].fill(0);
        self.trims += 1;
        Ok(())
    }
}

/// File-backed virtual disk device for user-mode experiments.
pub struct FileDevice {
    file: File,
    size: u64,
}

impl FileDevice {
    pub fn open_or_create<P: AsRef<Path>>(path: P, size: u64) -> io::Result<Self> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)?;
        let current = file.metadata()?.len();
        if current < size {
            file.set_len(size)?;
        }
        let actual_size = file.metadata()?.len();
        Ok(Self {
            file,
            size: actual_size,
        })
    }
}

impl BlockDevice for FileDevice {
    fn size(&self) -> u64 {
        self.size
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        check_bounds(self.size, offset, buf.len() as u64)?;
        self.file.seek(SeekFrom::Start(offset))?;
        self.file.read_exact(buf)
    }

    fn write_at(&mut self, offset: u64, data: &[u8]) -> io::Result<()> {
        check_bounds(self.size, offset, data.len() as u64)?;
        self.file.seek(SeekFrom::Start(offset))?;
        self.file.write_all(data)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.file.sync_data()
    }

    fn trim(&mut self, offset: u64, len: u64) -> io::Result<()> {
        check_bounds(self.size, offset, len)?;
        // Portable zero-fill stub for regular files; kernel mode sends
        // IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES (TRIM).
        let zeros = vec![0u8; 4096];
        let mut remaining = len;
        let mut pos = offset;
        self.file.seek(SeekFrom::Start(pos))?;
        while remaining > 0 {
            let chunk = remaining.min(zeros.len() as u64) as usize;
            self.file.write_all(&zeros[..chunk])?;
            pos += chunk as u64;
            remaining -= chunk as u64;
        }
        let _ = pos;
        Ok(())
    }
}
