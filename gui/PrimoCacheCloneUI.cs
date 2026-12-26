using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace PrimoCacheCloneUI
{
    static class Loc
    {
        public static bool IsEn = false;
        public static string T(string ru, string en) { return IsEn ? en : ru; }
    }

    static class Theme
    {
        public static readonly Color BgCanvas  = Color.FromArgb(20, 20, 23);
        public static readonly Color BgBar     = Color.FromArgb(24, 24, 28);
        public static readonly Color CardBg    = Color.FromArgb(30, 30, 36);
        public static readonly Color CardHover = Color.FromArgb(38, 38, 46);
        public static readonly Color Border    = Color.FromArgb(46, 46, 56);
        public static readonly Color TextMain  = Color.FromArgb(236, 238, 242);
        public static readonly Color TextDim   = Color.FromArgb(146, 150, 162);
        public static readonly Color Cyan      = Color.FromArgb(34, 211, 238);
        public static readonly Color Violet    = Color.FromArgb(167, 139, 250);
        public static readonly Color Amber     = Color.FromArgb(251, 191, 36);
        public static readonly Color Emerald   = Color.FromArgb(52, 211, 153);
        public static readonly Color Rose      = Color.FromArgb(251, 113, 133);
    }

    static class NativeMethods
    {
        public const uint GENERIC_READ = 0x80000000;
        public const uint GENERIC_WRITE = 0x40000000;
        public const uint FILE_SHARE_READ = 1;
        public const uint FILE_SHARE_WRITE = 2;
        public const uint FILE_SHARE_DELETE = 4;
        public const uint OPEN_EXISTING = 3;
        public const uint FILE_ATTRIBUTE_NORMAL = 0x80;
        public const uint FILE_FLAG_NO_BUFFERING = 0x20000000;

        public const uint FSCTL_LOOKUP_STREAM_FROM_CLUSTER = 0x000901FC;

        public const string DEVICE_PATH = @"\\.\PrimoCacheCloneCtl";

        public const uint IOCTL_PC_GET_STATS     = (0x22u << 16) | (0x800u << 2);
        public const uint IOCTL_PC_RESET_STATS   = (0x22u << 16) | (0x801u << 2);
        public const uint IOCTL_PC_FLUSH_CACHE   = (0x22u << 16) | (0x802u << 2);
        public const uint IOCTL_PC_LIST_VOLUMES  = (0x22u << 16) | (0x803u << 2);
        public const uint IOCTL_PC_SET_ENABLED   = (0x22u << 16) | (0x804u << 2);
        public const uint IOCTL_PC_CONFIGURE     = (0x22u << 16) | (0x805u << 2);
        public const uint IOCTL_PC_ATTACH_L2     = (0x22u << 16) | (0x806u << 2);
        public const uint IOCTL_PC_DETACH_L2     = (0x22u << 16) | (0x807u << 2);
        public const uint IOCTL_PC_DUMP_L1_INDEX = (0x22u << 16) | (0x808u << 2);
        public const uint IOCTL_PC_SET_READAHEAD = (0x22u << 16) | (0x809u << 2);
        public const uint IOCTL_PC_SET_EXCLUDES  = (0x22u << 16) | (0x80Au << 2);
        [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
        public static extern int SetWindowTheme(IntPtr hWnd, string pszSubAppName, string pszSubIdList);

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

        [DllImport("user32.dll")]
        public static extern bool ReleaseCapture();

        [DllImport("user32.dll")]
        public static extern IntPtr SendMessage(IntPtr hWnd, int Msg, int wParam, int lParam);

        public static void ApplyDarkTitleBar(IntPtr hwnd)
        {
            try
            {
                int val = 1;
                if (DwmSetWindowAttribute(hwnd, 20, ref val, 4) != 0)
                    DwmSetWindowAttribute(hwnd, 19, ref val, 4);
            }
            catch { }
        }

        public const uint IOCTL_PC_RELEASE_L1    = (0x22u << 16) | (0x80Bu << 2);
        public const uint IOCTL_PC_FLUSH_DIRTY   = (0x22u << 16) | (0x80Cu << 2);

        public const uint PC_FLUSH_NATIVE        = 0u;
        public const uint PC_FLUSH_AVERAGING     = 1u;

        public const uint IOCTL_STORAGE_QUERY_PROPERTY = 0x002D1400;
        public const uint FSCTL_GET_RETRIEVAL_POINTERS = 0x00090073;
        public const int StorageDeviceSeekPenaltyProperty = 7;
        public const int PropertyStandardQuery = 0;

        public const int PC_MAX_VOLUMES = 32;
        public const int PC_MAX_L2_PATH = 260;
        public const int PC_MAX_DUMP_ENTRIES = 512;
        public const int PC_MAX_EXCLUDES = 64;

        public const uint PC_MODE_READ_ONLY   = 0u;
        public const uint PC_MODE_READ_WRITE  = 1u;
        public const uint PC_MODE_DEFER_WRITE = 2u;

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_CACHE_STATS
        {
            public ulong read_requests;
            public ulong write_requests;
            public ulong l1_read_hits;
            public ulong read_misses;
            public ulong write_invalidations;
            public ulong trim_invalidations;
            public ulong evictions;
            public ulong valid_blocks;
            public ulong capacity_blocks;
            public uint block_size;
            public uint reserved;
            public ulong l2_read_hits;
            public ulong l2_demotions;
            public ulong l2_valid_blocks;
            public ulong l2_capacity_blocks;
            public ulong dirty_blocks;
            public ulong deferred_flushes;
            public uint l2_attached;
            public uint defer_latency_ms;
            public ulong coalesced_write_blocks;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_VOLUME_INFO
        {
            public uint volume_id;
            public uint enabled;
            public uint mode;
            public uint drive_letter;
            public PC_CACHE_STATS stats;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_VOLUME_LIST
        {
            public uint count;
            public uint fail_safe_triggered;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = PC_MAX_VOLUMES)]
            public PC_VOLUME_INFO[] volumes;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_ENABLE_REQUEST { public uint volume_id; public uint enabled; }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_CONFIG_REQUEST
        {
            public uint volume_id;
            public uint block_size;
            public uint l1_size_mb;
            public uint mode;
            public uint defer_latency_ms;
            public uint acknowledge_defer_risk;
            public uint flush_mode;
            public uint write_quota_pct;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_FLUSH_DIRTY_REQUEST
        {
            public uint volume_id;
            public uint reserved;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        public struct PC_L2_ATTACH_REQUEST
        {
            public uint volume_id;
            public uint capacity_mb;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = PC_MAX_L2_PATH)]
            public string path;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_L2_DETACH_REQUEST { public uint volume_id; public uint reserved; }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_DUMP_REQUEST { public uint volume_id; public uint reserved; }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_DUMP_ENTRY
        {
            public ulong block_id;
            public uint flags;
            public uint reserved;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_DUMP_RESPONSE
        {
            public uint volume_id;
            public uint block_size;
            public uint total_valid;
            public uint returned_count;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = PC_MAX_DUMP_ENTRIES)]
            public PC_DUMP_ENTRY[] entries;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_READAHEAD_REQUEST { public uint volume_id; public uint blocks; }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_EXCLUDE_RANGE { public ulong offset; public ulong length; }

        [StructLayout(LayoutKind.Sequential)]
        public struct PC_EXCLUDES_REQUEST
        {
            public uint volume_id;
            public uint count;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = PC_MAX_EXCLUDES)]
            public PC_EXCLUDE_RANGE[] ranges;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct STORAGE_PROPERTY_QUERY { public int PropertyId; public int QueryType; public byte AdditionalParameters; }

        [StructLayout(LayoutKind.Sequential)]
        public struct DEVICE_SEEK_PENALTY_DESCRIPTOR
        {
            public uint Version;
            public uint Size;
            [MarshalAs(UnmanagedType.U1)]
            public bool IncursSeekPenalty;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern SafeFileHandle CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode,
            IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool DeviceIoControl(SafeFileHandle hDevice, uint dwIoControlCode, IntPtr lpInBuffer,
            uint nInBufferSize, IntPtr lpOutBuffer, uint nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern bool GetDiskFreeSpaceW(string lpRootPathName, out uint lpSectorsPerCluster,
            out uint lpBytesPerSector, out uint lpNumberOfFreeClusters, out uint lpTotalNumberOfClusters);

        public static bool IsAdmin()
        {
            try
            {
                using (WindowsIdentity id = WindowsIdentity.GetCurrent())
                    return new WindowsPrincipal(id).IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch { return false; }
        }

        public static string DetectDriveKind(DriveInfo di)
        {
            if (di.DriveType == DriveType.Removable) return "USB / Флешка";
            if (di.DriveType == DriveType.CDRom) return "CD/DVD";
            if (di.DriveType == DriveType.Network) return "Сетевой";

            string volPath = @"\\.\" + di.Name.TrimEnd('\\');
            using (SafeFileHandle h = CreateFileW(volPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) return "Диск";
                var query = new STORAGE_PROPERTY_QUERY { PropertyId = StorageDeviceSeekPenaltyProperty, QueryType = PropertyStandardQuery };
                int qSize = Marshal.SizeOf(typeof(STORAGE_PROPERTY_QUERY));
                int dSize = Marshal.SizeOf(typeof(DEVICE_SEEK_PENALTY_DESCRIPTOR));
                IntPtr qPtr = Marshal.AllocHGlobal(qSize);
                IntPtr dPtr = Marshal.AllocHGlobal(dSize);
                try
                {
                    Marshal.StructureToPtr(query, qPtr, false);
                    uint ret;
                    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, qPtr, (uint)qSize, dPtr, (uint)dSize, out ret, IntPtr.Zero))
                    {
                        var desc = (DEVICE_SEEK_PENALTY_DESCRIPTOR)Marshal.PtrToStructure(dPtr, typeof(DEVICE_SEEK_PENALTY_DESCRIPTOR));
                        return desc.IncursSeekPenalty ? "HDD" : "SSD / NVMe";
                    }
                }
                finally { Marshal.FreeHGlobal(qPtr); Marshal.FreeHGlobal(dPtr); }
            }
            return "Диск";
        }

        public static List<PC_EXCLUDE_RANGE> GetFileExtents(string filePath)
        {
            var res = new List<PC_EXCLUDE_RANGE>();
            string root = Path.GetPathRoot(filePath);
            uint spc, bps, fc, tc;
            if (!GetDiskFreeSpaceW(root, out spc, out bps, out fc, out tc)) return res;
            ulong clusterSize = (ulong)spc * bps;
            if (clusterSize == 0) return res;

            using (SafeFileHandle h = CreateFileW(filePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) return res;
                IntPtr inPtr = Marshal.AllocHGlobal(8);
                Marshal.WriteInt64(inPtr, 0); // StartingVcn = 0
                int outSize = 4096;
                IntPtr outPtr = Marshal.AllocHGlobal(outSize);
                try
                {
                    uint ret;
                    if (DeviceIoControl(h, FSCTL_GET_RETRIEVAL_POINTERS, inPtr, 8, outPtr, (uint)outSize, out ret, IntPtr.Zero) && ret >= 32)
                    {
                        int count = Marshal.ReadInt32(outPtr, 0);
                        long prevVcn = Marshal.ReadInt64(outPtr, 8);
                        int off = 16;
                        for (int i = 0; i < count && off + 16 <= (int)ret; i++)
                        {
                            long nextVcn = Marshal.ReadInt64(outPtr, off);
                            long lcn = Marshal.ReadInt64(outPtr, off + 8);
                            off += 16;
                            if (lcn >= 0 && nextVcn > prevVcn)
                            {
                                res.Add(new PC_EXCLUDE_RANGE
                                {
                                    offset = (ulong)lcn * clusterSize,
                                    length = (ulong)(nextVcn - prevVcn) * clusterSize
                                });
                            }
                            prevVcn = nextVcn;
                        }
                    }
                }
                finally { Marshal.FreeHGlobal(inPtr); Marshal.FreeHGlobal(outPtr); }
            }
            return res;
        }

        public static Dictionary<ulong, string> ResolveNtfsFiles(string driveLetter, ulong[] blockIds, uint blockSize)
        {
            var result = new Dictionary<ulong, string>();
            if (blockIds == null || blockIds.Length == 0 || blockSize == 0) return result;
            string root = driveLetter.TrimEnd('\\') + @"\";
            uint spc, bps, fc, tc;
            if (!GetDiskFreeSpaceW(root, out spc, out bps, out fc, out tc)) return result;
            ulong clusterSize = (ulong)spc * bps;
            if (clusterSize == 0) return result;

            string volPath = @"\\.\" + driveLetter.TrimEnd('\\');
            using (SafeFileHandle h = CreateFileW(volPath, GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | 0x02000000u, IntPtr.Zero))
            {
                if (h.IsInvalid) return result;
                // LOOKUP_STREAM_FROM_CLUSTER_INPUT: Flags(4) + NumberOfClusters(4) + Cluster(8) = 16 bytes
                IntPtr inPtr = Marshal.AllocHGlobal(16);
                int outSize = 4096;
                IntPtr outPtr = Marshal.AllocHGlobal(outSize);
                try
                {
                    int limit = Math.Min(blockIds.Length, 128);
                    for (int i = 0; i < limit; i++)
                    {
                        ulong bid = blockIds[i];
                        if (result.ContainsKey(bid)) continue;
                        long lcn = (long)((bid * blockSize) / clusterSize);
                        Marshal.WriteInt32(inPtr, 0, 0);
                        Marshal.WriteInt32(inPtr, 4, 1);
                        Marshal.WriteInt64(inPtr, 8, lcn);

                        uint ret;
                        if (DeviceIoControl(h, FSCTL_LOOKUP_STREAM_FROM_CLUSTER, inPtr, 16, outPtr, (uint)outSize, out ret, IntPtr.Zero) && ret >= 16)
                        {
                            int entryOff = Marshal.ReadInt32(outPtr, 0);
                            int matches = Marshal.ReadInt32(outPtr, 4);
                            if (matches > 0 && entryOff >= 8 && entryOff + 24 < (int)ret)
                            {
                                // LOOKUP_STREAM_FROM_CLUSTER_ENTRY: OffsetToNext(4), Flags(4), Reserved(8), Cluster(8), FileName(WCHAR[])
                                string name = Marshal.PtrToStringUni(new IntPtr(outPtr.ToInt64() + entryOff + 24));
                                if (!string.IsNullOrEmpty(name))
                                    result[bid] = driveLetter.TrimEnd('\\') + name;
                            }
                        }
                    }
                }
                finally
                {
                    Marshal.FreeHGlobal(inPtr);
                    Marshal.FreeHGlobal(outPtr);
                }
            }
            return result;
        }

        public static bool SendSimple(uint ioctl, out int err)
        {
            using (SafeFileHandle h = CreateFileW(DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) { err = Marshal.GetLastWin32Error(); return false; }
                uint ret;
                bool ok = DeviceIoControl(h, ioctl, IntPtr.Zero, 0, IntPtr.Zero, 0, out ret, IntPtr.Zero);
                err = ok ? 0 : Marshal.GetLastWin32Error();
                return ok;
            }
        }

        public static bool SendStruct<T>(uint ioctl, T payload, out int err) where T : struct
        {
            using (SafeFileHandle h = CreateFileW(DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) { err = Marshal.GetLastWin32Error(); return false; }
                int size = Marshal.SizeOf(typeof(T));
                IntPtr ptr = Marshal.AllocHGlobal(size);
                try
                {
                    Marshal.StructureToPtr(payload, ptr, false);
                    uint ret;
                    bool ok = DeviceIoControl(h, ioctl, ptr, (uint)size, IntPtr.Zero, 0, out ret, IntPtr.Zero);
                    err = ok ? 0 : Marshal.GetLastWin32Error();
                    return ok;
                }
                finally { Marshal.FreeHGlobal(ptr); }
            }
        }

        public static bool TryDumpL1(uint volumeId, out PC_DUMP_RESPONSE resp, out int err)
        {
            resp = new PC_DUMP_RESPONSE();
            using (SafeFileHandle h = CreateFileW(DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) { err = Marshal.GetLastWin32Error(); return false; }
                var req = new PC_DUMP_REQUEST { volume_id = volumeId };
                int inSize = Marshal.SizeOf(typeof(PC_DUMP_REQUEST));
                int outSize = Marshal.SizeOf(typeof(PC_DUMP_RESPONSE));
                IntPtr inPtr = Marshal.AllocHGlobal(inSize);
                IntPtr outPtr = Marshal.AllocHGlobal(outSize);
                try
                {
                    Marshal.StructureToPtr(req, inPtr, false);
                    uint ret;
                    if (DeviceIoControl(h, IOCTL_PC_DUMP_L1_INDEX, inPtr, (uint)inSize, outPtr, (uint)outSize, out ret, IntPtr.Zero) && ret >= 16)
                    {
                        resp = (PC_DUMP_RESPONSE)Marshal.PtrToStructure(outPtr, typeof(PC_DUMP_RESPONSE));
                        err = 0;
                        return true;
                    }
                    err = Marshal.GetLastWin32Error();
                    return false;
                }
                finally { Marshal.FreeHGlobal(inPtr); Marshal.FreeHGlobal(outPtr); }
            }
        }

        public static bool TryListVolumes(out PC_VOLUME_LIST list, out PC_CACHE_STATS total, out int err)
        {
            list = new PC_VOLUME_LIST();
            total = new PC_CACHE_STATS();
            using (SafeFileHandle h = CreateFileW(DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, IntPtr.Zero))
            {
                if (h.IsInvalid) { err = Marshal.GetLastWin32Error(); return false; }
                int listSize = Marshal.SizeOf(typeof(PC_VOLUME_LIST));
                IntPtr ptr = Marshal.AllocHGlobal(listSize);
                try
                {
                    uint ret;
                    if (DeviceIoControl(h, IOCTL_PC_LIST_VOLUMES, IntPtr.Zero, 0, ptr, (uint)listSize, out ret, IntPtr.Zero) && ret >= 8)
                    {
                        list = (PC_VOLUME_LIST)Marshal.PtrToStructure(ptr, typeof(PC_VOLUME_LIST));
                        for (int i = 0; i < list.count && i < PC_MAX_VOLUMES; i++)
                        {
                            var s = list.volumes[i].stats;
                            total.read_requests += s.read_requests;
                            total.write_requests += s.write_requests;
                            total.l1_read_hits += s.l1_read_hits;
                            total.read_misses += s.read_misses;
                            total.write_invalidations += s.write_invalidations;
                            total.trim_invalidations += s.trim_invalidations;
                            total.evictions += s.evictions;
                            total.valid_blocks += s.valid_blocks;
                            total.capacity_blocks += s.capacity_blocks;
                            total.block_size = s.block_size;
                            total.l2_read_hits += s.l2_read_hits;
                            total.l2_demotions += s.l2_demotions;
                            total.l2_valid_blocks += s.l2_valid_blocks;
                            total.l2_capacity_blocks += s.l2_capacity_blocks;
                            total.dirty_blocks += s.dirty_blocks;
                            total.deferred_flushes += s.deferred_flushes;
                            total.coalesced_write_blocks += s.coalesced_write_blocks;
                            if (s.l2_attached != 0) total.l2_attached = 1;
                            total.defer_latency_ms = s.defer_latency_ms;
                        }
                        err = 0;
                        return true;
                    }
                    err = Marshal.GetLastWin32Error();
                    return false;
                }
                finally { Marshal.FreeHGlobal(ptr); }
            }
        }
    }

    static class DrawUtil
    {
        public static GraphicsPath RoundRect(Rectangle r, int radius)
        {
            var p = new GraphicsPath();
            int d = radius * 2;
            p.AddArc(r.X, r.Y, d, d, 180, 90);
            p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
            p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
            p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
            p.CloseFigure();
            return p;
        }
    }

    class SparkCard : Control
    {
        private readonly List<float> _pts = new List<float>();
        private const int MaxPts = 40;
        public string Title = "";
        public string BigValue = "0";
        public string SubText = "";
        public string CapText = "";
        public Color Accent = Theme.Cyan;

        public SparkCard()
        {
            DoubleBuffered = true;
            BackColor = Theme.BgCanvas;
        }

        public void Push(float v, string big, string sub, string cap)
        {
            BigValue = big;
            SubText = sub;
            CapText = cap;
            if (float.IsNaN(v) || float.IsInfinity(v)) v = 0;
            _pts.Add(v);
            if (_pts.Count > MaxPts) _pts.RemoveAt(0);
            Invalidate();
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var rect = new Rectangle(0, 0, Width - 1, Height - 1);
            using (var gp = DrawUtil.RoundRect(rect, 8))
            using (var bg = new SolidBrush(Theme.CardBg))
            using (var bp = new Pen(Theme.Border, 1))
            {
                g.FillPath(bg, gp);
                g.DrawPath(bp, gp);
            }

            // Colored dot + title + cap
            using (var dot = new SolidBrush(Accent))
                g.FillEllipse(dot, 12, 13, 7, 7);
            using (var ft = new Font("Segoe UI", 8.2f, FontStyle.Bold))
            using (var tb = new SolidBrush(Theme.TextDim))
                g.DrawString(Title, ft, tb, 23, 9);
            if (!string.IsNullOrEmpty(CapText))
            {
                using (var fc = new Font("Segoe UI", 7.8f))
                using (var cb = new SolidBrush(Theme.TextDim))
                {
                    var sz = g.MeasureString(CapText, fc);
                    g.DrawString(CapText, fc, cb, Width - sz.Width - 10, 9);
                }
            }

            using (var fb = new Font("Segoe UI", 19f, FontStyle.Bold))
            using (var mb = new SolidBrush(Theme.TextMain))
                g.DrawString(BigValue, fb, mb, 11, 28);

            using (var fs = new Font("Segoe UI", 7.8f))
            using (var sb = new SolidBrush(Theme.TextDim))
                g.DrawString(SubText, fs, sb, 12, 60);

            // Sparkline at bottom
            var gr = new Rectangle(8, 78, Width - 16, Math.Max(16, Height - 86));
            if (_pts.Count >= 2)
            {
                float maxV = 1f;
                foreach (var x in _pts) if (x > maxV) maxV = x;
                var linePts = new PointF[_pts.Count];
                float dx = (float)gr.Width / (MaxPts - 1);
                int off = MaxPts - _pts.Count;
                for (int i = 0; i < _pts.Count; i++)
                {
                    float x = gr.Left + (off + i) * dx;
                    float y = gr.Bottom - (gr.Height - 2) * (_pts[i] / maxV);
                    linePts[i] = new PointF(x, y);
                }
                var fillPts = new PointF[linePts.Length + 2];
                Array.Copy(linePts, fillPts, linePts.Length);
                fillPts[linePts.Length] = new PointF(linePts[linePts.Length - 1].X, gr.Bottom);
                fillPts[linePts.Length + 1] = new PointF(linePts[0].X, gr.Bottom);
                using (var fb2 = new LinearGradientBrush(
                    new Rectangle(gr.Left, gr.Top, Math.Max(1, gr.Width), Math.Max(1, gr.Height)),
                    Color.FromArgb(78, Accent), Color.FromArgb(4, Accent), LinearGradientMode.Vertical))
                    g.FillPolygon(fb2, fillPts);
                using (var lp = new Pen(Accent, 1.8f))
                    g.DrawLines(lp, linePts);
            }
            else
            {
                using (var lp = new Pen(Color.FromArgb(90, Accent), 1.2f))
                    g.DrawLine(lp, gr.Left, gr.Bottom - 2, gr.Right, gr.Bottom - 2);
            }
        }
    }

    class HeatMapControl : Control
    {
        public NativeMethods.PC_DUMP_ENTRY[] Entries = new NativeMethods.PC_DUMP_ENTRY[0];
        public int ReturnedCount = 0;

        public HeatMapControl()
        {
            DoubleBuffered = true;
            BackColor = Theme.CardBg;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.Clear(Theme.CardBg);
            int cols = Math.Max(16, (Width - 16) / 14);
            int cell = 11, gap = 3;
            int total = 512;
            for (int i = 0; i < total; i++)
            {
                int r = i / cols;
                int c = i % cols;
                int x = 8 + c * (cell + gap);
                int y = 8 + r * (cell + gap);
                if (y + cell > Height - 4) break;
                Color col = Color.FromArgb(38, 38, 46);
                if (i < ReturnedCount)
                {
                    uint flags = Entries[i].flags;
                    if ((flags & 2u) != 0) col = Theme.Amber;          // dirty
                    else if ((flags & 1u) != 0) col = Theme.Cyan;      // hot/referenced
                    else col = Color.FromArgb(20, 120, 136);           // clean valid
                }
                using (var b = new SolidBrush(col))
                    g.FillRectangle(b, x, y, cell, cell);
            }
        }
    }

    class ConfigDialog : Form
    {
        public uint SelectedVolumeId { get; private set; }
        public uint SelectedBlockSize { get; private set; }
        public uint SelectedL1Mb { get; private set; }
        public uint SelectedMode { get; private set; }
        public uint SelectedDeferMs { get; private set; }
        public uint SelectedFlushMode { get; private set; }
        public uint SelectedWriteQuotaPct { get; private set; }
        public uint SelectedReadAhead { get; private set; }
        public bool AcknowledgeRisk { get; private set; }

        private readonly uint[] _sizesMb = { 32, 64, 128, 256, 512, 1024, 2048, 4096 };
        private readonly uint[] _blocks = { 4096, 8192, 16384, 32768, 65536, 131072 };
        private readonly uint[] _defers = { 500, 1000, 2000, 5000, 10000 };
        private readonly uint[] _quotas = { 30, 50, 70, 100 };

        public ConfigDialog(List<uint> volumeIds, uint defaultVolId, Dictionary<uint, string> volLabels, int defaultReadAhead)
        {
            Text = Loc.T("Настройка L1-кэша и режима записи", "Configure L1 Cache & Write Mode");
            Size = new Size(495, 548);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false; MinimizeBox = false;
            StartPosition = FormStartPosition.CenterParent;
            BackColor = Theme.BgBar; ForeColor = Theme.TextMain;
            Font = new Font("Segoe UI", 9.3f);
            HandleCreated += (s, e) => NativeMethods.ApplyDarkTitleBar(Handle);

            var cmbVol = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 19), Width = 260 };
            cmbVol.Items.Add(Loc.T("Все тома", "All volumes"));
            foreach (uint id in volumeIds)
            {
                string lbl;
                cmbVol.Items.Add(volLabels != null && volLabels.TryGetValue(id, out lbl) ? lbl : (Loc.T("Том ", "Volume ") + id));
            }
            cmbVol.SelectedIndex = 0;
            int vIdx = volumeIds.IndexOf(defaultVolId);
            if (defaultVolId != 0xFFFFFFFFu && vIdx >= 0) cmbVol.SelectedIndex = vIdx + 1;

            var cmbSize = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 59), Width = 260 };
            foreach (uint mb in _sizesMb) cmbSize.Items.Add(mb >= 1024 ? (mb / 1024) + " ГБ (" + mb + " МБ)" : mb + " МБ");
            cmbSize.SelectedIndex = 2;

            var cmbBlock = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 99), Width = 260 };
            foreach (uint b in _blocks) cmbBlock.Items.Add((b / 1024) + " КБ");
            cmbBlock.SelectedIndex = 2;

            var cmbMode = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 139), Width = 260 };
            cmbMode.Items.Add(Loc.T("ReadOnly (только чтение)", "ReadOnly (read only)"));
            cmbMode.Items.Add("ReadWrite (Write-Through)");
            cmbMode.Items.Add("Defer-Write (M5, Write-Back)");
            cmbMode.SelectedIndex = 1;

            var cmbDefer = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 179), Width = 260, Enabled = false };
            foreach (uint ms in _defers) cmbDefer.Items.Add((ms / 1000.0).ToString("0.0") + " сек (" + ms + " мс)");
            cmbDefer.SelectedIndex = 2;

            var cmbFlushMode = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 217), Width = 260, Enabled = false };
            cmbFlushMode.Items.Add(Loc.T("Native (залпом по таймеру)", "Native (burst on timer)"));
            cmbFlushMode.Items.Add(Loc.T("Averaging (плавно малыми порциями)", "Averaging (smooth small batches)"));
            cmbFlushMode.SelectedIndex = 1;

            var cmbQuota = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(195, 255), Width = 260, Enabled = false };
            cmbQuota.Items.Add(Loc.T("30% L1 (беречь чтение)", "30% L1 (protect reads)"));
            cmbQuota.Items.Add(Loc.T("50% L1 (баланс)", "50% L1 (balanced)"));
            cmbQuota.Items.Add(Loc.T("70% L1 (больше записи)", "70% L1 (more writes)"));
            cmbQuota.Items.Add(Loc.T("100% L1 (без ограничения)", "100% L1 (unlimited)"));
            cmbQuota.SelectedIndex = 0;

            var tbRa = new TrackBar
            {
                Minimum = 0, Maximum = 16, TickFrequency = 2,
                Value = Math.Max(0, Math.Min(16, defaultReadAhead)),
                AutoSize = false, Location = new Point(191, 292), Size = new Size(148, 26),
                BackColor = Theme.BgBar
            };
            var lblRaStatus = new Label
            {
                Location = new Point(346, 297), Size = new Size(120, 20),
                Font = new Font("Segoe UI", 8.6f, FontStyle.Bold)
            };
            Action updateRaStatus = () =>
            {
                if (tbRa.Value == 0)
                {
                    lblRaStatus.Text = Loc.T("Выключено", "Disabled");
                    lblRaStatus.ForeColor = Theme.TextDim;
                }
                else
                {
                    uint kb = (uint)tbRa.Value * (_blocks[cmbBlock.SelectedIndex] / 1024u);
                    lblRaStatus.Text = tbRa.Value + Loc.T(" бл. (", " blk (") + kb + Loc.T(" КБ)", " KB)");
                    lblRaStatus.ForeColor = Theme.Violet;
                }
            };
            tbRa.Scroll += (s, e) => updateRaStatus();
            cmbBlock.SelectedIndexChanged += (s, e) => updateRaStatus();
            updateRaStatus();

            var chkAck = new CheckBox
            {
                Text = Loc.T("Я понимаю риск Defer-Write (только для тестового тома!)", "I understand Defer-Write risks (test volume only!)"),
                ForeColor = Theme.Amber, Font = new Font("Segoe UI", 8.4f, FontStyle.Bold),
                Location = new Point(20, 336), Size = new Size(445, 24), Enabled = false
            };
            cmbMode.SelectedIndexChanged += (s, e) =>
            {
                bool d = cmbMode.SelectedIndex == 2;
                cmbDefer.Enabled = d; cmbFlushMode.Enabled = d; cmbQuota.Enabled = d; chkAck.Enabled = d;
                if (!d) chkAck.Checked = false;
            };

            var tip = new Label
            {
                Text = Loc.T(
                    "Подсказка:\n• ReadWrite (Write-Through) безопасен: запись идёт сразу на диск и обновляет L1.\n• Для HDD лучше 1–4 ГБ RAM и блок 16–64 КБ. Для SSD/NTFS — 4 КБ.\n• Averaging и квота записи предотвращают фризы и вытеснение горячего чтения.",
                    "Tips:\n• ReadWrite (Write-Through) is safe: writes go directly to disk and update L1.\n• HDD: 1–4 GB RAM, 16–64 KB blocks. SSD/NTFS: 4 KB blocks.\n• Averaging and write quota prevent stalls and read-cache thrashing."),
                ForeColor = Theme.TextDim, Location = new Point(20, 370), Size = new Size(445, 76), Font = new Font("Segoe UI", 8.2f)
            };

            var btnOk = new Button { Text = Loc.T("Применить", "Apply"), DialogResult = DialogResult.OK, Location = new Point(268, 462), Size = new Size(95, 32), BackColor = Theme.Cyan, ForeColor = Color.Black, FlatStyle = FlatStyle.Flat };
            var btnCancel = new Button { Text = Loc.T("Отмена", "Cancel"), DialogResult = DialogResult.Cancel, Location = new Point(370, 462), Size = new Size(88, 32), BackColor = Theme.CardBg, ForeColor = Color.White, FlatStyle = FlatStyle.Flat };
            btnOk.Click += (s, e) =>
            {
                if (cmbMode.SelectedIndex == 2 && !chkAck.Checked)
                {
                    MessageBox.Show("Для Defer-Write отметьте подтверждение риска.", "Defer-Write", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    DialogResult = DialogResult.None; return;
                }
                SelectedVolumeId = cmbVol.SelectedIndex == 0 ? 0xFFFFFFFFu : volumeIds[cmbVol.SelectedIndex - 1];
                SelectedL1Mb = _sizesMb[cmbSize.SelectedIndex];
                SelectedBlockSize = _blocks[cmbBlock.SelectedIndex];
                SelectedMode = (uint)cmbMode.SelectedIndex;
                SelectedDeferMs = _defers[cmbDefer.SelectedIndex];
                SelectedFlushMode = (uint)cmbFlushMode.SelectedIndex;
                SelectedWriteQuotaPct = _quotas[cmbQuota.SelectedIndex];
                SelectedReadAhead = (uint)tbRa.Value;
                AcknowledgeRisk = chkAck.Checked;
            };

            Controls.AddRange(new Control[]
            {
                new Label { Text = Loc.T("Целевой том:", "Target volume:"), Location = new Point(20, 22), AutoSize = true }, cmbVol,
                new Label { Text = Loc.T("Размер L1 (RAM):", "L1 size (RAM):"), Location = new Point(20, 62), AutoSize = true }, cmbSize,
                new Label { Text = Loc.T("Размер блока:", "Block size:"), Location = new Point(20, 102), AutoSize = true }, cmbBlock,
                new Label { Text = Loc.T("Режим кэша:", "Cache mode:"), Location = new Point(20, 142), AutoSize = true }, cmbMode,
                new Label { Text = Loc.T("Задержка сброса:", "Flush latency:"), Location = new Point(20, 182), AutoSize = true }, cmbDefer,
                new Label { Text = Loc.T("Режим сброса:", "Flush mode:"), Location = new Point(20, 220), AutoSize = true }, cmbFlushMode,
                new Label { Text = Loc.T("Квота записи L1:", "L1 write quota:"), Location = new Point(20, 258), AutoSize = true }, cmbQuota,
                new Label { Text = "Read-Ahead:", Location = new Point(20, 297), AutoSize = true }, tbRa, lblRaStatus,
                chkAck, tip, btnOk, btnCancel
            });
            AcceptButton = btnOk; CancelButton = btnCancel;
        }
    }

    class L2AttachDialog : Form
    {
        public uint SelectedVolumeId { get; private set; }
        public uint SelectedCapacityMb { get; private set; }
        public string SelectedNtPath { get; private set; }
        private readonly uint[] _sizesMb = { 64, 128, 256, 512, 1024, 2048, 4096 };

        public L2AttachDialog(List<uint> volumeIds, uint defaultVolId, Dictionary<uint, string> volLabels)
        {
            Text = "Подключение L2-кэша (M4, PCL2CACH)";
            Size = new Size(490, 285);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false; MinimizeBox = false;
            StartPosition = FormStartPosition.CenterParent;
            BackColor = Theme.BgBar; ForeColor = Theme.TextMain;
            Font = new Font("Segoe UI", 9.3f);
            HandleCreated += (s, e) => NativeMethods.ApplyDarkTitleBar(Handle);

            var cmbVol = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(175, 19), Width = 280 };
            foreach (uint id in volumeIds)
            {
                string lbl;
                cmbVol.Items.Add(volLabels != null && volLabels.TryGetValue(id, out lbl) ? lbl : ("Том " + id));
            }
            if (cmbVol.Items.Count > 0) cmbVol.SelectedIndex = 0;
            int idx = volumeIds.IndexOf(defaultVolId);
            if (idx >= 0) cmbVol.SelectedIndex = idx;

            string defaultL2Path = @"D:\l2_cache.bin";
            try
            {
                foreach (DriveInfo di in DriveInfo.GetDrives())
                {
                    if (di.IsReady && di.DriveType == DriveType.Fixed &&
                        !di.Name.StartsWith("C:", StringComparison.OrdinalIgnoreCase))
                    {
                        defaultL2Path = di.Name.TrimEnd('\\') + @"\l2_cache.bin";
                        break;
                    }
                }
            }
            catch { }

            var txtPath = new TextBox { Location = new Point(175, 59), Width = 242, Text = defaultL2Path, BackColor = Theme.CardBg, ForeColor = Theme.TextMain };
            var btnBrowse = new Button { Text = "…", Location = new Point(422, 58), Size = new Size(33, 25), BackColor = Theme.CardBg, ForeColor = Theme.TextMain, FlatStyle = FlatStyle.Flat };
            btnBrowse.Click += (s, e) =>
            {
                using (var sfd = new SaveFileDialog { FileName = "l2_cache.bin", Filter = "L2 Cache (*.bin)|*.bin|Все файлы (*.*)|*.*", OverwritePrompt = false })
                {
                    if (sfd.ShowDialog(this) == DialogResult.OK) txtPath.Text = sfd.FileName;
                }
            };
            var cmbSize = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(175, 99), Width = 280 };
            foreach (uint mb in _sizesMb) cmbSize.Items.Add(mb >= 1024 ? (mb / 1024) + " ГБ (" + mb + " МБ)" : mb + " МБ");
            cmbSize.SelectedIndex = 2;

            var tip = new Label
            {
                Text = "ВАЖНО: указывай ОТДЕЛЬНЫЙ диск/раздел (SSD/NVMe), НЕ тот же том!\nОбычную USB-флешку для L2 использовать НЕ рекомендуется.",
                ForeColor = Theme.Amber, Location = new Point(20, 140), Size = new Size(440, 44), Font = new Font("Segoe UI", 8.4f)
            };
            var btnOk = new Button { Text = "Подключить", DialogResult = DialogResult.OK, Location = new Point(255, 196), Size = new Size(105, 32), BackColor = Theme.Emerald, ForeColor = Color.Black, FlatStyle = FlatStyle.Flat };
            var btnCancel = new Button { Text = "Отмена", DialogResult = DialogResult.Cancel, Location = new Point(367, 196), Size = new Size(88, 32), BackColor = Theme.CardBg, ForeColor = Color.White, FlatStyle = FlatStyle.Flat };
            btnOk.Click += (s, e) =>
            {
                string p = txtPath.Text.Trim();
                if (string.IsNullOrEmpty(p) || volumeIds.Count == 0) { DialogResult = DialogResult.None; return; }
                if (!p.StartsWith(@"\")) p = @"\??\" + p;
                SelectedVolumeId = volumeIds[cmbVol.SelectedIndex];
                SelectedCapacityMb = _sizesMb[cmbSize.SelectedIndex];
                SelectedNtPath = p;
            };
            Controls.AddRange(new Control[]
            {
                new Label { Text = "Том:", Location = new Point(20, 22), AutoSize = true }, cmbVol,
                new Label { Text = "Файл L2-кэша:", Location = new Point(20, 62), AutoSize = true }, txtPath, btnBrowse,
                new Label { Text = "Размер L2:", Location = new Point(20, 102), AutoSize = true }, cmbSize,
                tip, btnOk, btnCancel
            });
            AcceptButton = btnOk; CancelButton = btnCancel;
        }
    }

    class DarkSlimScrollHost : Panel, IMessageFilter
    {
        private readonly Panel _content;
        private readonly Panel _track;
        private int _scrollY = 0;
        private int _contentHeight = 0;
        private bool _dragging = false;
        private bool _hovering = false;
        private int _dragStartY = 0;
        private int _dragStartScroll = 0;

        public Panel Content { get { return _content; } }

        public DarkSlimScrollHost(int contentHeight)
        {
            _contentHeight = contentHeight;
            BackColor = Theme.BgBar;
            Padding = new Padding(0);
            DoubleBuffered = true;

            _track = new Panel { Dock = DockStyle.Right, Width = 10, BackColor = Theme.BgBar };
            var dbProp = typeof(Control).GetProperty("DoubleBuffered",
                System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic);
            if (dbProp != null) dbProp.SetValue(_track, true, null);

            _content = new Panel
            {
                Location = new Point(0, 0),
                Size = new Size(304, contentHeight),
                BackColor = Theme.BgBar,
                AutoScroll = false
            };

            Controls.Add(_content);
            Controls.Add(_track);

            _track.Paint += OnTrackPaint;
            _track.MouseEnter += (s, e) => { _hovering = true; _track.Invalidate(); };
            _track.MouseLeave += (s, e) => { _hovering = false; _track.Invalidate(); };
            _track.MouseDown += OnTrackMouseDown;
            _track.MouseMove += OnTrackMouseMove;
            _track.MouseUp += (s, e) => { _dragging = false; _track.Invalidate(); };

            Paint += (s, e) =>
            {
                using (var p = new Pen(Theme.Border))
                    e.Graphics.DrawLine(p, 0, 0, 0, Height);
            };
            Resize += (s, e) => { UpdateLayout(); };

            Application.AddMessageFilter(this);
            Disposed += (s, e) => Application.RemoveMessageFilter(this);
        }

        private int MaxScroll { get { return Math.Max(0, _contentHeight - ClientSize.Height); } }

        private void UpdateLayout()
        {
            int cw = Math.Max(1, ClientSize.Width - _track.Width);
            if (_content.Width != cw) _content.Width = cw;
            if (_content.Height != _contentHeight) _content.Height = _contentHeight;
            if (_scrollY > MaxScroll) _scrollY = MaxScroll;
            if (_scrollY < 0) _scrollY = 0;
            _content.Top = -_scrollY;
            _track.Invalidate();
        }

        private Rectangle GetThumbRect()
        {
            if (MaxScroll <= 0 || _track.Height <= 24) return Rectangle.Empty;
            int pad = 6;
            int avail = _track.Height - pad * 2;
            int thumbH = Math.Max(34, (int)((double)ClientSize.Height / _contentHeight * avail));
            int travel = Math.Max(1, avail - thumbH);
            int thumbY = pad + (int)((double)_scrollY / MaxScroll * travel);
            return new Rectangle(2, thumbY, 5, thumbH);
        }

        private void OnTrackPaint(object sender, PaintEventArgs e)
        {
            e.Graphics.Clear(Theme.BgBar);
            Rectangle r = GetThumbRect();
            if (r.IsEmpty) return;
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            Color c = (_dragging || _hovering) ? Color.FromArgb(148, 148, 166) : Color.FromArgb(96, 96, 112);
            using (var path = new GraphicsPath())
            {
                int d = r.Width;
                path.AddArc(r.X, r.Y, d, d, 180, 180);
                path.AddArc(r.X, r.Bottom - d, d, d, 0, 180);
                path.CloseFigure();
                using (var br = new SolidBrush(c))
                    e.Graphics.FillPath(br, path);
            }
        }

        private void OnTrackMouseDown(object sender, MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left || MaxScroll <= 0) return;
            Rectangle r = GetThumbRect();
            if (r.Contains(e.Location))
            {
                _dragging = true;
                _dragStartY = e.Y;
                _dragStartScroll = _scrollY;
            }
            else if (!r.IsEmpty)
            {
                int pad = 6;
                int avail = Math.Max(1, _track.Height - pad * 2 - r.Height);
                double frac = (double)(e.Y - pad - r.Height / 2) / avail;
                _scrollY = (int)Math.Round(Math.Max(0.0, Math.Min(1.0, frac)) * MaxScroll);
                UpdateLayout();
            }
            _track.Invalidate();
        }

        private void OnTrackMouseMove(object sender, MouseEventArgs e)
        {
            if (!_dragging || MaxScroll <= 0) return;
            Rectangle r = GetThumbRect();
            int avail = Math.Max(1, _track.Height - 12 - r.Height);
            int dy = e.Y - _dragStartY;
            _scrollY = _dragStartScroll + (int)Math.Round((double)dy / avail * MaxScroll);
            UpdateLayout();
        }

        public bool PreFilterMessage(ref Message m)
        {
            const int WM_MOUSEWHEEL = 0x020A;
            if (m.Msg == WM_MOUSEWHEEL && Visible && IsHandleCreated && MaxScroll > 0)
            {
                Point pt = PointToClient(Cursor.Position);
                if (ClientRectangle.Contains(pt))
                {
                    int delta = (short)((m.WParam.ToInt64() >> 16) & 0xFFFF);
                    int step = delta > 0 ? -42 : 42;
                    _scrollY = Math.Max(0, Math.Min(MaxScroll, _scrollY + step));
                    UpdateLayout();
                    return true;
                }
            }
            return false;
        }
    }

    class MainForm : Form
    {
        private readonly SparkCard _cardHit = new SparkCard { Title = Loc.T("Попадания L1", "L1 Hit Rate"), Accent = Theme.Cyan };
        private readonly SparkCard _cardRam = new SparkCard { Title = Loc.T("Занято L1 RAM", "L1 RAM Used"), Accent = Theme.Violet };
        private readonly SparkCard _cardL2  = new SparkCard { Title = "L2 / Dirty", Accent = Theme.Amber };
        private readonly SparkCard _cardRd  = new SparkCard { Title = Loc.T("Чтение (IOPS/с)", "Read (IOPS/s)"), Accent = Theme.Emerald };
        private readonly SparkCard _cardWr  = new SparkCard { Title = Loc.T("Запись (IOPS/с)", "Write (IOPS/s)"), Accent = Theme.Rose };

        private readonly Panel _tabOverview = new Panel();
        private readonly Panel _tabExplorer = new Panel();
        private readonly Panel _tabPrefetch = new Panel();

        private readonly ListView _volList = new ListView();
        private readonly ListView _diskList = new ListView();
        private readonly ListView _dumpList = new ListView();
        private readonly HeatMapControl _heatMap = new HeatMapControl();

        private readonly TextBox _txtSearch = new TextBox();
        private readonly ListBox _lstPrefetchDirs = new ListBox();
        private readonly TextBox _txtExcludeMask = new TextBox();
        private readonly NumericUpDown _numMaxFileMb = new NumericUpDown();
        private readonly ProgressBar _barPrefetch = new ProgressBar();
        private readonly Label _lblPrefetchStatus = new Label();
        private readonly ComboBox _cmbNtfsDrive = new ComboBox();
        private readonly Label _lblLegendCounts = new Label();
        private volatile bool _cancelPrefetch = false;
        private readonly Dictionary<ulong, string> _ntfsNames = new Dictionary<ulong, string>();
        private bool _ntfsQueried = false;
        private static readonly string PrefetchStorePath = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "prefetch_folders.txt");
        private static readonly string SettingsStorePath = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "settings.txt");
        private const string AutoRunRegKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
        private const string AutoRunValueName = "PrimoCacheClone";
        private readonly CheckBox _chkBatteryGuard = new CheckBox();
        private readonly CheckBox _chkPrefetchAtBoot = new CheckBox();
        private PowerLineStatus _lastPowerLine = PowerLineStatus.Online;
        private bool _batteryGuardAlerted = false;
        private bool _startMinimized = false;
        private bool _startPrefetch = false;

        private readonly Label _inspTitle = new Label();
        private readonly Label _inspStats = new Label();
        private readonly Label _inspHw = new Label();
        private readonly Panel _tipCard = new Panel();
        private readonly Label _lblVolHeader = new Label();
        private readonly CheckBox _chkHideHidden = new CheckBox();
        private readonly List<uint> _hiddenVolIds = new List<uint>();

        private readonly Label _sbStatus = new Label();
        private readonly Label _sbMeta = new Label();
        private readonly Label _sbAdmin = new Label();

        private readonly Button _btnTabOv, _btnTabEx, _btnTabPr, _btnPause;
        private readonly NotifyIcon _tray = new NotifyIcon();
        private readonly System.Windows.Forms.Timer _timer = new System.Windows.Forms.Timer();

        private bool _connected = false;
        private bool _allPaused = false;
        private bool _reallyExit = false;
        private int _lastBlacklistCount = 0;
        private int _lastReadAhead = 0;
        private ulong _prevReads = 0, _prevWrites = 0;
        private readonly List<uint> _lastVolIds = new List<uint>();
        private readonly Dictionary<uint, string> _volLabels = new Dictionary<uint, string>();
        private bool _failSafeShown = false;

        public MainForm(bool startMinimized = false, bool startPrefetch = false)
        {
            _startMinimized = startMinimized;
            _startPrefetch = startPrefetch;
            Text = "AnyCache";
            Size = new Size(1180, 760);
            FormBorderStyle = FormBorderStyle.None;
            MinimumSize = new Size(1020, 660);
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Theme.BgCanvas;
            ForeColor = Theme.TextMain;
            Font = new Font("Segoe UI", 9.2f);
            Padding = new Padding(1);
            Paint += (s, e) =>
            {
                using (var p = new Pen(Theme.Border, 1))
                    e.Graphics.DrawRectangle(p, 0, 0, Width - 1, Height - 1);
            };
            HandleCreated += (s, e) => NativeMethods.ApplyDarkTitleBar(Handle);

            Icon appIcon = null;
            try { appIcon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
            if (appIcon != null) Icon = appIcon;

            // System Tray setup
            _tray.Icon = appIcon ?? SystemIcons.Shield;
            _tray.Text = "AnyCache v0.8.0.0";
            _tray.Visible = true;
            var trayMenu = new ContextMenu();
            trayMenu.MenuItems.Add(Loc.T("Открыть", "Open"), (s, e) => RestoreFromTray());
            trayMenu.MenuItems.Add(Loc.T("Пауза / Включить кэш", "Pause / Resume cache"), (s, e) => OnTogglePause());
            trayMenu.MenuItems.Add(Loc.T("Сбросить запись (Flush Dirty)", "Flush Dirty"), (s, e) => OnFlushDirty());
            trayMenu.MenuItems.Add(Loc.T("Сбросить кэш", "Flush Cache"), (s, e) => OnSimpleAction(NativeMethods.IOCTL_PC_FLUSH_CACHE, Loc.T("Сброс кэша", "Flush Cache")));
            trayMenu.MenuItems.Add(Loc.T("Прогреть папку (Prefetch)…", "Prefetch folder…"), (s, e) => { RestoreFromTray(); SwitchTab(2); });
            trayMenu.MenuItems.Add("-");
            trayMenu.MenuItems.Add(Loc.T("Выход", "Exit"), (s, e) => { _reallyExit = true; _tray.Visible = false; Close(); });
            _tray.ContextMenu = trayMenu;
            _tray.DoubleClick += (s, e) => RestoreFromTray();

            Resize += (s, e) => { if (WindowState == FormWindowState.Minimized) HideToTray(); };
            FormClosing += (s, e) =>
            {
                if (!_reallyExit && e.CloseReason == CloseReason.UserClosing)
                {
                    e.Cancel = true;
                    HideToTray();
                }
            };

            // 0. Custom Dark Title Bar (Argus style: icon, title, pin, min, max, close)
            var titleBar = new Panel { Dock = DockStyle.Top, Height = 32, BackColor = Color.FromArgb(18, 18, 22) };
            titleBar.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawLine(p, 0, titleBar.Height - 1, titleBar.Width, titleBar.Height - 1); };
            var picTb = new PictureBox { Location = new Point(10, 7), Size = new Size(18, 18), SizeMode = PictureBoxSizeMode.Zoom, Image = appIcon != null ? appIcon.ToBitmap() : null };
            var lblTb = new Label { Text = "AnyCache", ForeColor = Theme.TextDim, Font = new Font("Segoe UI", 8.8f), Location = new Point(34, 7), AutoSize = true };

            var tbBtns = new Panel { Dock = DockStyle.Right, Width = 220, BackColor = Color.Transparent };
            Action<Button, Color> wireHover = (bt, hbg) =>
            {
                bt.FlatAppearance.MouseOverBackColor = hbg;
                bt.FlatAppearance.MouseDownBackColor = Color.FromArgb(52, 52, 64);
            };
            Func<string, int, Button> makeTbBtn = (glyph, x) =>
            {
                var bt = new Button
                {
                    Text = glyph, Location = new Point(x, 0), Size = new Size(44, 31),
                    FlatStyle = FlatStyle.Flat, BackColor = Color.Transparent, ForeColor = Theme.TextDim,
                    Font = new Font("Segoe UI", 9.5f), TabStop = false, Cursor = Cursors.Hand
                };
                bt.FlatAppearance.BorderSize = 0;
                return bt;
            };
            var btnLang = makeTbBtn(Loc.IsEn ? "EN" : "RU", 0);
            btnLang.Font = new Font("Segoe UI", 8.0f, FontStyle.Bold);
            btnLang.ForeColor = Theme.Cyan;
            btnLang.Click += (s, e) =>
            {
                SaveSettings(_chkBatteryGuard.Checked, !Loc.IsEn);
                _reallyExit = true;
                _tray.Visible = false;
                Application.Restart();
            };
            var btnPin = makeTbBtn("\uE718", 44);
            btnPin.Font = new Font("Segoe MDL2 Assets", 9f);
            var btnMin = makeTbBtn("\u2013", 88);
            var btnMax = makeTbBtn("\u25A1", 132);
            var btnCls = makeTbBtn("\u2715", 176);
            wireHover(btnLang, Theme.CardHover);
            wireHover(btnPin, Theme.CardHover);
            wireHover(btnMin, Theme.CardHover);
            wireHover(btnMax, Theme.CardHover);
            wireHover(btnCls, Color.FromArgb(196, 43, 28));

            btnPin.Click += (s, e) =>
            {
                TopMost = !TopMost;
                btnPin.ForeColor = TopMost ? Theme.Cyan : Theme.TextDim;
            };
            btnMin.Click += (s, e) => HideToTray();
            Action toggleMax = () =>
            {
                MaximizedBounds = Screen.FromHandle(Handle).WorkingArea;
                WindowState = (WindowState == FormWindowState.Maximized) ? FormWindowState.Normal : FormWindowState.Maximized;
                btnMax.Text = (WindowState == FormWindowState.Maximized) ? "\u29C9" : "\u25A1";
                Padding = (WindowState == FormWindowState.Maximized) ? new Padding(0) : new Padding(1);
            };
            btnMax.Click += (s, e) => toggleMax();
            btnCls.Click += (s, e) => Close();

            MouseEventHandler dragStart = (s, e) =>
            {
                if (e.Button == MouseButtons.Left)
                {
                    if (e.Clicks == 2) toggleMax();
                    else
                    {
                        NativeMethods.ReleaseCapture();
                        NativeMethods.SendMessage(Handle, 0xA1, 2, 0);
                    }
                }
            };
            titleBar.MouseDown += dragStart;
            lblTb.MouseDown += dragStart;
            picTb.MouseDown += dragStart;

            tbBtns.Controls.AddRange(new Control[] { btnLang, btnPin, btnMin, btnMax, btnCls });
            titleBar.Controls.AddRange(new Control[] { picTb, lblTb, tbBtns });

            // 1. Top Header Bar (Argus style)
            var topBar = new Panel { Dock = DockStyle.Top, Height = 48, BackColor = Theme.BgBar };
            var picLogo = new PictureBox { Location = new Point(12, 10), Size = new Size(26, 26), SizeMode = PictureBoxSizeMode.Zoom, Image = appIcon != null ? appIcon.ToBitmap() : null };
            var lblBrand = new Label { Text = "AnyCache", Font = new Font("Segoe UI", 10.5f, FontStyle.Bold), ForeColor = Theme.TextMain, Location = new Point(42, 13), AutoSize = true };

            var searchWrap = new Panel { Location = new Point(194, 9), Size = new Size(196, 30), BackColor = Theme.CardBg };
            searchWrap.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawRectangle(p, 0, 0, searchWrap.Width - 1, searchWrap.Height - 1); };
            _txtSearch.BorderStyle = BorderStyle.None;
            _txtSearch.BackColor = Theme.CardBg;
            _txtSearch.ForeColor = Theme.TextMain;
            _txtSearch.Location = new Point(8, 7);
            _txtSearch.Width = 180;
            _txtSearch.TextChanged += (s, e) => { PollDriver(); LoadSystemDisks(); };
            searchWrap.Controls.Add(_txtSearch);

            _btnTabOv = MakeTabBtn(Loc.T("Обзор", "Overview"), 402, true);
            _btnTabEx = MakeTabBtn(Loc.T("Карта кэша", "Cache Map"), 476, false);
            _btnTabPr = MakeTabBtn(Loc.T("Prefetch / Поток", "Prefetch / Stream"), 584, false);
            _btnTabOv.Click += (s, e) => SwitchTab(0);
            _btnTabEx.Click += (s, e) => { SwitchTab(1); RefreshExplorer(); };
            _btnTabPr.Click += (s, e) => SwitchTab(2);

            var rightBtns = new Panel { Dock = DockStyle.Right, Width = 280, BackColor = Theme.BgBar };
            _btnPause = MakePillBtn(Loc.T("Пауза", "Pause"), Theme.Amber, 4, 74);
            var btnCfg = MakePillBtn(Loc.T("Настроить L1…", "Configure L1…"), Theme.Cyan, 84, 118);
            var btnTray = MakePillBtn(Loc.T("В трей", "To Tray"), Theme.Border, 208, 64);
            _btnPause.Location = new Point(4, 10);
            btnCfg.Location = new Point(84, 10);
            btnTray.Location = new Point(208, 10);
            _btnPause.Click += (s, e) => OnTogglePause();
            btnCfg.Click += (s, e) => OnConfigure();
            btnTray.Click += (s, e) => HideToTray();
            rightBtns.Controls.AddRange(new Control[] { _btnPause, btnCfg, btnTray });

            topBar.Controls.AddRange(new Control[] { picLogo, lblBrand, searchWrap, _btnTabOv, _btnTabEx, _btnTabPr, rightBtns });

            // 2. Top 5 Sparkline KPI Cards (Argus strip)
            var kpiStrip = new TableLayoutPanel
            {
                Dock = DockStyle.Top, Height = 128, ColumnCount = 5, RowCount = 1,
                Padding = new Padding(10, 8, 10, 6), BackColor = Theme.BgCanvas
            };
            for (int i = 0; i < 5; i++) kpiStrip.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 20f));
            foreach (var c in new[] { _cardHit, _cardRam, _cardL2, _cardRd, _cardWr })
            {
                c.Dock = DockStyle.Fill;
                c.Margin = new Padding(4, 0, 4, 0);
            }
            kpiStrip.Controls.Add(_cardHit, 0, 0);
            kpiStrip.Controls.Add(_cardRam, 1, 0);
            kpiStrip.Controls.Add(_cardL2, 2, 0);
            kpiStrip.Controls.Add(_cardRd, 3, 0);
            kpiStrip.Controls.Add(_cardWr, 4, 0);

            // 3. Bottom Status Bar (Argus style)
            var statusBar = new Panel { Dock = DockStyle.Bottom, Height = 28, BackColor = Theme.BgBar };
            statusBar.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawLine(p, 0, 0, statusBar.Width, 0); };
            var sbVer = new Label { Text = " v0.8.0.0 ", BackColor = Theme.CardBg, ForeColor = Theme.TextDim, Font = new Font("Consolas", 8.2f), Location = new Point(10, 6), AutoSize = true };
            _sbMeta.Location = new Point(92, 6); _sbMeta.AutoSize = true; _sbMeta.ForeColor = Theme.TextDim; _sbMeta.Font = new Font("Segoe UI", 8.2f);
            _sbMeta.Text = "Томов: 0   Dirty: 0   Blacklist: 0   Read-Ahead: 0 бл.";

            _sbAdmin.Dock = DockStyle.Right; _sbAdmin.Width = 132; _sbAdmin.TextAlign = ContentAlignment.MiddleCenter;
            _sbAdmin.Font = new Font("Segoe UI", 8.2f, FontStyle.Bold);
            bool isAdm = NativeMethods.IsAdmin();
            _sbAdmin.Text = isAdm ? Loc.T("Администратор", "Admin") : Loc.T("Не Админ!", "Not Admin!");
            _sbAdmin.ForeColor = isAdm ? Theme.Cyan : Theme.Rose;

            _sbStatus.Dock = DockStyle.Right; _sbStatus.Width = 220; _sbStatus.TextAlign = ContentAlignment.MiddleRight;
            _sbStatus.Font = new Font("Segoe UI", 8.2f); _sbStatus.ForeColor = Theme.Emerald;
            _sbStatus.Text = Loc.T("● Проверка драйвера...", "● Checking driver...");

            statusBar.Controls.AddRange(new Control[] { sbVer, _sbMeta, _sbStatus, _sbAdmin });

            // 4. Right Inspector Panel with slim dark rounded scrollbar (no white WinForms bars)
            var rightScroll = new DarkSlimScrollHost(608) { Dock = DockStyle.Right, Width = 318 };
            var rightPanel = rightScroll.Content;

            _inspTitle.Text = Loc.T("Выбранный том", "Selected volume"); _inspTitle.Font = new Font("Segoe UI", 12.5f, FontStyle.Bold);
            _inspTitle.Location = new Point(14, 10); _inspTitle.AutoSize = true;

            _tipCard.Location = new Point(14, 42); _tipCard.Size = new Size(282, 96); _tipCard.BackColor = Theme.CardBg;
            _tipCard.Paint += (s, e) => { e.Graphics.SmoothingMode = SmoothingMode.AntiAlias; using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, _tipCard.Width - 1, _tipCard.Height - 1), 8)) using (var p = new Pen(Theme.Border)) e.Graphics.DrawPath(p, gp); };
            var lblTipH = new Label { Text = Loc.T("Подсказки", "Tips"), ForeColor = Theme.Cyan, Font = new Font("Segoe UI", 8.5f, FontStyle.Bold), Location = new Point(12, 8), AutoSize = true };
            var btnTipX = new Label { Text = "×", ForeColor = Theme.TextDim, Cursor = Cursors.Hand, Location = new Point(260, 6), AutoSize = true, Font = new Font("Segoe UI", 11f) };
            btnTipX.Click += (s, e) => _tipCard.Visible = false;
            var lblTipB = new Label
            {
                Text = Loc.T(
                    "• Двойной клик по тому открывает настройки.\n• Для HDD: L1 1–4 ГБ RAM и блок 16–64 КБ.\n• Вкладка «Prefetch / Поток» — прогрев и ReTrim.",
                    "• Double-click a volume to configure it.\n• HDD: L1 1–4 GB RAM, 16–64 KB blocks.\n• Use «Prefetch / Stream» for prefetch & ReTrim."),
                ForeColor = Theme.TextDim, Font = new Font("Segoe UI", 8.0f), Location = new Point(12, 28), Size = new Size(258, 60)
            };
            _tipCard.Controls.AddRange(new Control[] { lblTipH, btnTipX, lblTipB });

            var hwCard = new Panel { Location = new Point(14, 148), Size = new Size(282, 162), BackColor = Theme.CardBg };
            hwCard.Paint += (s, e) => { e.Graphics.SmoothingMode = SmoothingMode.AntiAlias; using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, hwCard.Width - 1, hwCard.Height - 1), 8)) using (var p = new Pen(Theme.Border)) e.Graphics.DrawPath(p, gp); };
            _inspStats.Location = new Point(12, 8); _inspStats.Size = new Size(258, 146); _inspStats.ForeColor = Theme.TextMain; _inspStats.Font = new Font("Consolas", 8.8f);
            hwCard.Controls.Add(_inspStats);

            var drvCard = new Panel { Location = new Point(14, 320), Size = new Size(282, 86), BackColor = Theme.CardBg };
            drvCard.Paint += (s, e) => { e.Graphics.SmoothingMode = SmoothingMode.AntiAlias; using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, drvCard.Width - 1, drvCard.Height - 1), 8)) using (var p = new Pen(Theme.Border)) e.Graphics.DrawPath(p, gp); };
            _inspHw.Location = new Point(12, 8); _inspHw.Size = new Size(258, 70); _inspHw.ForeColor = Theme.TextDim; _inspHw.Font = new Font("Segoe UI", 8.2f);
            drvCard.Controls.Add(_inspHw);

            var bCfg = MakePillBtn(Loc.T("Настроить L1…", "Configure L1…"), Theme.Cyan, 14, 136); bCfg.Location = new Point(14, 416);
            var bVolToggle = MakePillBtn(Loc.T("Пауза / Вкл. том", "Pause / Resume"), Theme.Amber, 160, 136); bVolToggle.Location = new Point(160, 416);
            var bL2On = MakePillBtn(Loc.T("Подкл. L2…", "Attach L2…"), Theme.Emerald, 14, 136); bL2On.Location = new Point(14, 452);
            var bL2Off = MakePillBtn(Loc.T("Откл. L2", "Detach L2"), Theme.Border, 160, 136); bL2Off.Location = new Point(160, 452);
            var bFlush = MakePillBtn(Loc.T("Сбросить кэш", "Flush Cache"), Theme.Rose, 14, 136); bFlush.Location = new Point(14, 488);
            var bReset = MakePillBtn(Loc.T("Сброс стат.", "Reset Stats"), Theme.Violet, 160, 136); bReset.Location = new Point(160, 488);
            var bFlushDirty = MakePillBtn(Loc.T("Сбросить запись (Flush Dirty)", "Flush Dirty (keep read cache)"), Theme.Amber, 14, 282); bFlushDirty.Location = new Point(14, 524);
            var bRelease = MakePillBtn(Loc.T("Откл. кэш и освоб. RAM (0 МБ)", "Disable & Free RAM (0 MB)"), Theme.Rose, 14, 282); bRelease.Location = new Point(14, 560);
            bCfg.Click += (s, e) => OnConfigure();
            bVolToggle.Click += (s, e) => OnTogglePause();
            bL2On.Click += (s, e) => OnAttachL2();
            bL2Off.Click += (s, e) => OnDetachL2();
            bFlush.Click += (s, e) => OnSimpleAction(NativeMethods.IOCTL_PC_FLUSH_CACHE, "Сброс кэша");
            bReset.Click += (s, e) => OnSimpleAction(NativeMethods.IOCTL_PC_RESET_STATS, "Сброс статистики");
            bFlushDirty.Click += (s, e) => OnFlushDirty();
            bRelease.Click += (s, e) => OnReleaseL1();

            rightPanel.Controls.AddRange(new Control[] { _inspTitle, _tipCard, hwCard, drvCard, bCfg, bVolToggle, bL2On, bL2Off, bFlush, bReset, bFlushDirty, bRelease });

            // 5. Left Main Tabs Area
            var mainHost = new Panel { Dock = DockStyle.Fill, BackColor = Theme.BgCanvas, Padding = new Padding(12, 4, 8, 8) };
            BuildOverviewTab();
            BuildExplorerTab();
            BuildPrefetchTab();
            mainHost.Controls.AddRange(new Control[] { _tabOverview, _tabExplorer, _tabPrefetch });

            Controls.Add(mainHost);
            Controls.Add(rightScroll);
            Controls.Add(kpiStrip);
            Controls.Add(topBar);
            Controls.Add(titleBar);
            Controls.Add(statusBar);

            SwitchTab(0);

            _timer.Interval = 1000;
            _timer.Tick += (s, e) => PollDriver();
            _timer.Start();

            LoadSystemDisks();
            PollDriver();
        }

        private Button MakeTabBtn(string text, int x, bool active)
        {
            var b = new Button
            {
                Text = text, Location = new Point(x, 9), Size = new Size(text.Length * 7 + 26, 30),
                FlatStyle = FlatStyle.Flat, BackColor = active ? Theme.CardHover : Color.Transparent,
                ForeColor = active ? Theme.Cyan : Theme.TextDim, Font = new Font("Segoe UI", 8.6f, FontStyle.Bold),
                Cursor = Cursors.Hand
            };
            b.FlatAppearance.BorderSize = active ? 1 : 0;
            b.FlatAppearance.BorderColor = Theme.Border;
            return b;
        }

        private Button MakePillBtn(string text, Color border, int x, int w)
        {
            var b = new Button
            {
                Text = text, Location = new Point(x, 9), Size = new Size(w, 28),
                FlatStyle = FlatStyle.Flat, BackColor = Theme.CardBg, ForeColor = Theme.TextMain,
                Font = new Font("Segoe UI", 8.3f, FontStyle.Bold), Cursor = Cursors.Hand
            };
            b.FlatAppearance.BorderColor = border;
            b.FlatAppearance.BorderSize = 0;
            b.FlatAppearance.MouseOverBackColor = Theme.CardHover;
            b.Paint += (s, e) =>
            {
                e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
                using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, b.Width - 1, b.Height - 1), 6))
                using (var p = new Pen(border, 1.1f))
                    e.Graphics.DrawPath(p, gp);
            };
            b.Resize += (s, e) =>
            {
                using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, b.Width, b.Height), 6))
                    b.Region = new Region(gp);
            };
            using (var gp = DrawUtil.RoundRect(new Rectangle(0, 0, b.Width, b.Height), 6))
                b.Region = new Region(gp);
            return b;
        }

        private void SwitchTab(int idx)
        {
            _tabOverview.Visible = idx == 0;
            _tabExplorer.Visible = idx == 1;
            _tabPrefetch.Visible = idx == 2;
            var btns = new[] { _btnTabOv, _btnTabEx, _btnTabPr };
            for (int i = 0; i < 3; i++)
            {
                bool a = i == idx;
                btns[i].BackColor = a ? Theme.CardHover : Color.Transparent;
                btns[i].ForeColor = a ? Theme.Cyan : Theme.TextDim;
                btns[i].FlatAppearance.BorderSize = a ? 1 : 0;
            }
        }

        private void BuildOverviewTab()
        {
            _tabOverview.Dock = DockStyle.Fill;
            var volHdr = new Panel { Dock = DockStyle.Top, Height = 30, BackColor = Theme.BgCanvas, Padding = new Padding(0, 2, 0, 2) };
            _lblVolHeader.Text = "ТОМА В ЯДРЕ";
            _lblVolHeader.Dock = DockStyle.Fill;
            _lblVolHeader.TextAlign = ContentAlignment.MiddleLeft;
            _lblVolHeader.ForeColor = Theme.Cyan;
            _lblVolHeader.Font = new Font("Segoe UI", 8.1f, FontStyle.Bold);

            var volHdrRight = new Panel { Dock = DockStyle.Right, Width = 290, BackColor = Theme.BgCanvas };
            _chkHideHidden.Text = Loc.T("Скрыть служебные", "Hide service");
            _chkHideHidden.Checked = true;
            _chkHideHidden.AutoSize = true;
            _chkHideHidden.ForeColor = Theme.TextDim;
            _chkHideHidden.Font = new Font("Segoe UI", 8.0f);
            _chkHideHidden.Location = new Point(4, 6);
            _chkHideHidden.CheckedChanged += (s, e) => PollDriver();

            var btnPauseHidden = MakePillBtn(Loc.T("Пауза скрытых", "Pause hidden"), Theme.Amber, 156, 130);
            btnPauseHidden.Height = 23;
            btnPauseHidden.Location = new Point(156, 2);
            btnPauseHidden.Font = new Font("Segoe UI", 7.8f, FontStyle.Bold);
            btnPauseHidden.Click += (s, e) => OnPauseHiddenVolumes();
            volHdrRight.Controls.AddRange(new Control[] { _chkHideHidden, btnPauseHidden });
            volHdr.Controls.Add(_lblVolHeader);
            volHdr.Controls.Add(volHdrRight);

            StyleListView(_volList, Theme.Cyan, true, false);
            _volList.Dock = DockStyle.Top; _volList.Height = 226;
            _volList.Columns.Add(Loc.T("Том", "Volume"), 110);
            _volList.Columns.Add(Loc.T("Статус", "Status"), 80);
            _volList.Columns.Add(Loc.T("Режим", "Mode"), 112);
            _volList.Columns.Add(Loc.T("Блок", "Block"), 62);
            _volList.Columns.Add(Loc.T("L1 кэш", "L1 cache"), 80);
            _volList.Columns.Add(Loc.T("Занято", "Used"), 80);
            _volList.Columns.Add(Loc.T("L2 кэш", "L2 cache"), 96);
            _volList.Columns.Add("Dirty", 58);
            _volList.Columns.Add(Loc.T("Попадания", "Hit rate"), 98);
            _volList.SelectedIndexChanged += (s, e) => UpdateInspector();
            _volList.DoubleClick += (s, e) => OnConfigure();

            var spacer = new Panel { Dock = DockStyle.Top, Height = 12, BackColor = Theme.BgCanvas };
            var lblD = new Label { Text = Loc.T("НАКОПИТЕЛИ СИСТЕМЫ (SSD / HDD / USB / ФС)", "SYSTEM DRIVES (SSD / HDD / USB / FS)"), Dock = DockStyle.Top, Height = 22, ForeColor = Theme.Emerald, Font = new Font("Segoe UI", 8.1f, FontStyle.Bold) };
            StyleListView(_diskList, Theme.Emerald, false, true);
            _diskList.Dock = DockStyle.Fill;
            _diskList.Columns.Add(Loc.T("Диск", "Drive"), 64);
            _diskList.Columns.Add(Loc.T("Метка", "Label"), 130);
            _diskList.Columns.Add(Loc.T("Тип", "Type"), 112);
            _diskList.Columns.Add(Loc.T("ФС", "FS"), 88);
            _diskList.Columns.Add(Loc.T("Объём", "Size"), 88);
            _diskList.Columns.Add(Loc.T("Свободно", "Free"), 88);
            _diskList.Columns.Add(Loc.T("Рекомендация", "Recommendation"), 240);

            _tabOverview.Controls.Add(_diskList);
            _tabOverview.Controls.Add(lblD);
            _tabOverview.Controls.Add(spacer);
            _tabOverview.Controls.Add(_volList);
            _tabOverview.Controls.Add(volHdr);
        }

        private void BuildExplorerTab()
        {
            _tabExplorer.Dock = DockStyle.Fill;
            var bar = new Panel { Dock = DockStyle.Top, Height = 38, BackColor = Theme.BgCanvas };
            var btnRef = MakePillBtn(Loc.T("Обновить карту", "Refresh map"), Theme.Cyan, 0, 122);
            btnRef.Location = new Point(0, 4);
            btnRef.Click += (s, e) => RefreshExplorer();

            _cmbNtfsDrive.DropDownStyle = ComboBoxStyle.DropDownList;
            _cmbNtfsDrive.Location = new Point(130, 6);
            _cmbNtfsDrive.Width = 56;
            foreach (DriveInfo di in DriveInfo.GetDrives())
            {
                try { if (di.IsReady && di.DriveFormat == "NTFS") _cmbNtfsDrive.Items.Add(di.Name.TrimEnd('\\')); } catch { }
            }
            if (_cmbNtfsDrive.Items.Count > 0) _cmbNtfsDrive.SelectedIndex = 0;

            var btnNtfs = MakePillBtn(Loc.T("Показать файлы (NTFS)", "Show files (NTFS)"), Theme.Emerald, 192, 162);
            btnNtfs.Location = new Point(192, 4);
            btnNtfs.Click += (s, e) => ResolveExplorerFiles();

            // Custom colored legend swatches (real colors instead of grey text)
            var legendPanel = new Panel { Location = new Point(364, 4), Size = new Size(460, 28), BackColor = Theme.BgCanvas };
            legendPanel.Paint += (s, e) =>
            {
                var g = e.Graphics;
                var items = new[]
                {
                    Tuple.Create(Theme.Cyan, Loc.T("Горячий", "Hot")),
                    Tuple.Create(Color.FromArgb(20, 120, 136), Loc.T("Чистый", "Clean")),
                    Tuple.Create(Theme.Amber, "Dirty"),
                    Tuple.Create(Color.FromArgb(38, 38, 46), Loc.T("Пусто", "Empty"))
                };
                int x = 2;
                using (var f = new Font("Segoe UI", 8.2f))
                using (var tb = new SolidBrush(Theme.TextDim))
                {
                    foreach (var it in items)
                    {
                        using (var sb = new SolidBrush(it.Item1))
                            g.FillRectangle(sb, x, 8, 10, 10);
                        g.DrawString(it.Item2, f, tb, x + 14, 6);
                        x += (int)g.MeasureString(it.Item2, f).Width + 26;
                    }
                }
            };
            bar.Controls.AddRange(new Control[] { btnRef, _cmbNtfsDrive, btnNtfs, legendPanel });

            _lblLegendCounts.Dock = DockStyle.Top; _lblLegendCounts.Height = 22;
            _lblLegendCounts.TextAlign = ContentAlignment.MiddleLeft;
            _lblLegendCounts.ForeColor = Theme.TextDim; _lblLegendCounts.Font = new Font("Segoe UI", 8f);
            _lblLegendCounts.Text = "Нажмите «Обновить карту» или «Показать файлы (NTFS)».";

            _heatMap.Dock = DockStyle.Top; _heatMap.Height = 155;
            var spacer = new Panel { Dock = DockStyle.Top, Height = 8 };
            var lblT = new Label { Text = "БЛОКИ И ФАЙЛЫ В L1 RAM (ДО 512 ЗАПИСЕЙ)", Dock = DockStyle.Top, Height = 20, ForeColor = Theme.Violet, Font = new Font("Segoe UI", 8.1f, FontStyle.Bold) };
            StyleListView(_dumpList, Theme.Violet, false, false);
            _dumpList.Dock = DockStyle.Fill;
            _dumpList.Columns.Add("Block ID", 90);
            _dumpList.Columns.Add("Смещение", 100);
            _dumpList.Columns.Add("Статус", 105);
            _dumpList.Columns.Add("Файл (NTFS)", 440);

            _tabExplorer.Controls.Add(_dumpList);
            _tabExplorer.Controls.Add(lblT);
            _tabExplorer.Controls.Add(spacer);
            _tabExplorer.Controls.Add(_heatMap);
            _tabExplorer.Controls.Add(_lblLegendCounts);
            _tabExplorer.Controls.Add(bar);
        }

        private void BuildPrefetchTab()
        {
            _tabPrefetch.Dock = DockStyle.Fill;
            _tabPrefetch.AutoScroll = true;

            // Card 1: Multi-folder Prefetch
            var cPref = new Panel { Location = new Point(0, 4), Size = new Size(790, 226), BackColor = Theme.CardBg, Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right };
            cPref.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawRectangle(p, 0, 0, cPref.Width - 1, cPref.Height - 1); };
            var lpTitle = new Label { Text = Loc.T("ПРОГРЕВ ПАПОК (PREFETCH В L1 / L2 — НЕ ЗАПУСКАЕТ ПРОГРАММЫ, ТОЛЬКО КЭШИРУЕТ)", "FOLDER PREFETCH (WARM L1 / L2 — CACHES FILES ONLY, DOES NOT LAUNCH APPS)"), ForeColor = Theme.Cyan, Font = new Font("Segoe UI", 8.6f, FontStyle.Bold), Location = new Point(14, 10), AutoSize = true };

            _lstPrefetchDirs.Location = new Point(14, 34);
            _lstPrefetchDirs.Size = new Size(632, 92);
            _lstPrefetchDirs.BackColor = Theme.BgBar;
            _lstPrefetchDirs.ForeColor = Theme.TextMain;
            _lstPrefetchDirs.BorderStyle = BorderStyle.FixedSingle;
            LoadPrefetchFolders();

            var btnAddDir = MakePillBtn(Loc.T("+ Добавить…", "+ Add…"), Theme.Cyan, 658, 116); btnAddDir.Location = new Point(658, 34);
            var btnRemDir = MakePillBtn(Loc.T("Убрать", "Remove"), Theme.Border, 658, 116); btnRemDir.Location = new Point(658, 66);
            var btnClrDir = MakePillBtn(Loc.T("Очистить", "Clear"), Theme.Rose, 658, 116); btnClrDir.Location = new Point(658, 98);
            btnAddDir.Click += (s, e) =>
            {
                using (var fbd = new FolderBrowserDialog())
                {
                    if (fbd.ShowDialog() == DialogResult.OK)
                    {
                        if (!_lstPrefetchDirs.Items.Contains(fbd.SelectedPath))
                        {
                            _lstPrefetchDirs.Items.Add(fbd.SelectedPath);
                            SavePrefetchFolders();
                        }
                    }
                }
            };
            btnRemDir.Click += (s, e) =>
            {
                if (_lstPrefetchDirs.SelectedIndex >= 0)
                {
                    _lstPrefetchDirs.Items.RemoveAt(_lstPrefetchDirs.SelectedIndex);
                    SavePrefetchFolders();
                }
            };
            btnClrDir.Click += (s, e) => { _lstPrefetchDirs.Items.Clear(); SavePrefetchFolders(); };

            var lpMask = new Label { Text = Loc.T("Исключить:", "Exclude:"), ForeColor = Theme.TextDim, Location = new Point(14, 138), AutoSize = true };
            _txtExcludeMask.Location = new Point(92, 135); _txtExcludeMask.Width = 220; _txtExcludeMask.Text = "*.mp3;*.mp4;*.mkv;*.avi;*.iso;*.zip";
            _txtExcludeMask.BackColor = Theme.BgBar; _txtExcludeMask.ForeColor = Theme.TextMain;
            var lpMaxMb = new Label { Text = Loc.T("Порог МБ:", "Max MB:"), ForeColor = Theme.TextDim, Location = new Point(322, 138), AutoSize = true };
            _numMaxFileMb.Minimum = 0; _numMaxFileMb.Maximum = 65536; _numMaxFileMb.Value = 100; _numMaxFileMb.Increment = 10;
            _numMaxFileMb.Location = new Point(392, 135); _numMaxFileMb.Width = 64;
            _numMaxFileMb.BackColor = Theme.BgBar; _numMaxFileMb.ForeColor = Theme.TextMain;
            var lpMaxHint = new Label { Text = Loc.T("(0=выкл)", "(0=off)"), ForeColor = Theme.TextDim, Location = new Point(460, 138), AutoSize = true, Font = new Font("Segoe UI", 7.8f) };
            var btnRunPref = MakePillBtn(Loc.T("Прогреть все", "Prefetch All"), Theme.Emerald, 535, 112); btnRunPref.Location = new Point(535, 133);
            var btnStopPref = MakePillBtn(Loc.T("Стоп", "Stop"), Theme.Rose, 658, 116); btnStopPref.Location = new Point(658, 133);
            btnRunPref.Click += (s, e) => StartPrefetch();
            btnStopPref.Click += (s, e) => { _cancelPrefetch = true; _lblPrefetchStatus.Text = "Остановка прогрева..."; };

            _barPrefetch.Location = new Point(14, 174); _barPrefetch.Size = new Size(760, 14);
            _lblPrefetchStatus.Location = new Point(14, 194); _lblPrefetchStatus.Size = new Size(760, 22);
            _lblPrefetchStatus.ForeColor = Theme.TextDim; _lblPrefetchStatus.Text = "Добавь 1 или несколько папок (например, hermes) и нажми «Прогреть все». Файлы > порога пропускаются.";
            cPref.Controls.AddRange(new Control[] { lpTitle, _lstPrefetchDirs, btnAddDir, btnRemDir, btnClrDir, lpMask, _txtExcludeMask, lpMaxMb, _numMaxFileMb, lpMaxHint, btnRunPref, btnStopPref, _barPrefetch, _lblPrefetchStatus });

            // Card 2: Exclude extensions (LBA Blacklist) — Read-Ahead moved into ConfigDialog
            var cEx = new Panel { Location = new Point(0, 242), Size = new Size(790, 118), BackColor = Theme.CardBg, Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right };
            cEx.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawRectangle(p, 0, 0, cEx.Width - 1, cEx.Height - 1); };
            var leTitle = new Label { Text = Loc.T("ИСКЛЮЧЕНИЕ ФОРМАТОВ ИЗ КЭША (LBA BLACKLIST)", "FORMAT EXCLUSION FROM CACHE (LBA BLACKLIST)"), ForeColor = Theme.Amber, Font = new Font("Segoe UI", 8.8f, FontStyle.Bold), Location = new Point(14, 10), AutoSize = true };
            var leDesc = new Label { Text = Loc.T("Сканирует добавленные папки на файлы по маске выше (например, *.mp3) и отправляет их LBA-диапазоны в чёрный список ядра (до 64 диапазонов).\nПотоковый Read-Ahead теперь настраивается в окне «Настроить L1…» (двойной клик по тому).", "Scans added folders matching the mask above (e.g. *.mp3) or size threshold and sends their LBA ranges to the kernel blacklist (up to 64 ranges).\nStreaming Read-Ahead is now configured inside «Configure L1…» (double-click a volume)."), ForeColor = Theme.TextDim, Location = new Point(14, 34), Size = new Size(756, 36), Font = new Font("Segoe UI", 8.1f) };
            var btnExClr = MakePillBtn(Loc.T("Очистить список", "Clear list"), Theme.Border, 456, 146); btnExClr.Location = new Point(456, 76);
            var btnEx = MakePillBtn(Loc.T("В чёрный список", "Add to blacklist"), Theme.Amber, 614, 160); btnEx.Location = new Point(614, 76);
            btnExClr.Click += (s, e) => ClearBlacklist();
            btnEx.Click += (s, e) => ApplyBlacklist();
            cEx.Controls.AddRange(new Control[] { leTitle, leDesc, btnExClr, btnEx });

            // Card 3: Laptop Battery Guard, Prefetch at Boot & SSD ReTrim
            var cAuto = new Panel { Location = new Point(0, 372), Size = new Size(790, 142), BackColor = Theme.CardBg, Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right };
            cAuto.Paint += (s, e) => { using (var p = new Pen(Theme.Border)) e.Graphics.DrawRectangle(p, 0, 0, cAuto.Width - 1, cAuto.Height - 1); };
            var laTitle = new Label { Text = Loc.T("АВТОМАТИЗАЦИЯ И ЗАЩИТА НОУТБУКА / SSD", "AUTOMATION & LAPTOP / SSD PROTECTION"), ForeColor = Theme.Cyan, Font = new Font("Segoe UI", 8.8f, FontStyle.Bold), Location = new Point(14, 10), AutoSize = true };
            _chkBatteryGuard.Text = Loc.T("Защита батареи (авто-Flush и выход из Defer-Write при отключении питания или заряде < 20%)", "Battery Guard (auto-Flush & revert Defer-Write on unplug or battery < 20%)");
            _chkBatteryGuard.ForeColor = Theme.TextMain; _chkBatteryGuard.Location = new Point(14, 34); _chkBatteryGuard.Size = new Size(760, 22);
            _chkBatteryGuard.Checked = LoadBatteryGuardSetting();
            _chkBatteryGuard.CheckedChanged += (s, e) => SaveSettings(_chkBatteryGuard.Checked, Loc.IsEn);

            _chkPrefetchAtBoot.Text = Loc.T("Авто-прогрев папок при старте Windows (добавляет --prefetch --minimized в автозагрузку)", "Prefetch at boot (adds --prefetch --minimized to Windows startup)");
            _chkPrefetchAtBoot.ForeColor = Theme.TextMain; _chkPrefetchAtBoot.Location = new Point(14, 62); _chkPrefetchAtBoot.Size = new Size(760, 22);
            _chkPrefetchAtBoot.Checked = IsAutoRunEnabled();
            _chkPrefetchAtBoot.CheckedChanged += (s, e) => SetAutoRunEnabled(_chkPrefetchAtBoot.Checked);

            var lblTrim = new Label { Text = Loc.T("SSD ReTrim (освободить удалённые блоки):", "SSD ReTrim (free deleted blocks):"), ForeColor = Theme.TextDim, Location = new Point(14, 96), AutoSize = true };
            var cmbTrimDrive = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Location = new Point(286, 93), Width = 66, BackColor = Theme.BgBar, ForeColor = Theme.TextMain };
            try
            {
                foreach (var di in DriveInfo.GetDrives())
                {
                    if (di.DriveType == DriveType.Fixed && di.IsReady && di.Name.Length >= 2)
                        cmbTrimDrive.Items.Add(di.Name.Substring(0, 2));
                }
            }
            catch { }
            if (cmbTrimDrive.Items.Count > 0) cmbTrimDrive.SelectedIndex = 0;
            var btnReTrim = MakePillBtn(Loc.T("Запустить ReTrim", "Run ReTrim"), Theme.Emerald, 364, 152); btnReTrim.Location = new Point(364, 90);
            var lblTrimHint = new Label { Text = Loc.T("Полезно после удаления больших файлов (Windows запускает раз в неделю).", "Useful after deleting large files (Windows runs weekly by default)."), ForeColor = Theme.TextDim, Location = new Point(526, 96), Size = new Size(254, 34), Font = new Font("Segoe UI", 7.8f) };
            btnReTrim.Click += (s, e) =>
            {
                if (cmbTrimDrive.SelectedItem == null) return;
                string drv = cmbTrimDrive.SelectedItem.ToString();
                if (drv.Length < 1) return;
                char letter = char.ToUpperInvariant(drv[0]);
                if (letter < 'A' || letter > 'Z') return;
                btnReTrim.Enabled = false;
                _lblPrefetchStatus.Text = "Выполняется ReTrim для " + letter + ": ...";
                ThreadPool.QueueUserWorkItem(_ =>
                {
                    int code = -1;
                    string errText = "";
                    try
                    {
                        var psi = new System.Diagnostics.ProcessStartInfo
                        {
                            FileName = "powershell.exe",
                            Arguments = "-NoProfile -NonInteractive -Command \"Optimize-Volume -DriveLetter " + letter + " -ReTrim\"",
                            UseShellExecute = false,
                            CreateNoWindow = true,
                            RedirectStandardError = true,
                            RedirectStandardOutput = true
                        };
                        using (var p = System.Diagnostics.Process.Start(psi))
                        {
                            errText = p.StandardError.ReadToEnd();
                            p.WaitForExit(120000);
                            code = p.ExitCode;
                        }
                    }
                    catch (Exception ex) { errText = ex.Message; }
                    BeginInvoke(new Action(() =>
                    {
                        btnReTrim.Enabled = true;
                        if (code == 0)
                            _lblPrefetchStatus.Text = "ReTrim для " + letter + ": завершён успешно.";
                        else
                        {
                            _lblPrefetchStatus.Text = "ReTrim для " + letter + ": ошибка (код " + code + ").";
                            if (!string.IsNullOrEmpty(errText))
                                MessageBox.Show(errText.Trim(), "SSD ReTrim", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                        }
                    }));
                });
            };
            cAuto.Controls.AddRange(new Control[] { laTitle, _chkBatteryGuard, _chkPrefetchAtBoot, lblTrim, cmbTrimDrive, btnReTrim, lblTrimHint });

            _tabPrefetch.Controls.AddRange(new Control[] { cPref, cEx, cAuto });

            Shown += (s, e) =>
            {
                if (_startMinimized) HideToTray();
                if (_startPrefetch && _lstPrefetchDirs.Items.Count > 0)
                {
                    var bootTimer = new System.Windows.Forms.Timer { Interval = 3000 };
                    bootTimer.Tick += (ts, te) => { bootTimer.Stop(); bootTimer.Dispose(); StartPrefetch(); };
                    bootTimer.Start();
                }
            };
        }

        private static bool LoadLangIsEn()
        {
            try
            {
                if (File.Exists(SettingsStorePath))
                {
                    foreach (var line in File.ReadAllLines(SettingsStorePath))
                    {
                        if (line.StartsWith("Lang="))
                            return string.Equals(line.Substring("Lang=".Length).Trim(), "en", StringComparison.OrdinalIgnoreCase);
                    }
                }
            }
            catch { }
            return false;
        }

        private static void SaveSettings(bool batteryGuard, bool isEn)
        {
            try
            {
                File.WriteAllText(SettingsStorePath,
                    "BatteryGuard=" + (batteryGuard ? "1" : "0") + Environment.NewLine +
                    "Lang=" + (isEn ? "en" : "ru") + Environment.NewLine);
            }
            catch { }
        }

        private static bool LoadBatteryGuardSetting()
        {
            try
            {
                if (File.Exists(SettingsStorePath))
                {
                    foreach (var line in File.ReadAllLines(SettingsStorePath))
                    {
                        if (line.StartsWith("BatteryGuard="))
                            return line.Substring("BatteryGuard=".Length).Trim() != "0";
                    }
                }
            }
            catch { }
            return true;
        }

        private static void SaveBatteryGuardSetting(bool enabled)
        {
            try { File.WriteAllText(SettingsStorePath, "BatteryGuard=" + (enabled ? "1" : "0") + Environment.NewLine); } catch { }
        }

        private static bool IsAutoRunEnabled()
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(AutoRunRegKey, false))
                {
                    return key != null && key.GetValue(AutoRunValueName) != null;
                }
            }
            catch { return false; }
        }

        private static void SetAutoRunEnabled(bool enabled)
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(AutoRunRegKey, true))
                {
                    if (key == null) return;
                    if (enabled)
                    {
                        string exe = Application.ExecutablePath;
                        key.SetValue(AutoRunValueName, "\"" + exe + "\" --prefetch --minimized");
                    }
                    else
                    {
                        key.DeleteValue(AutoRunValueName, false);
                    }
                }
            }
            catch (Exception ex)
            {
                MessageBox.Show("Не удалось обновить автозагрузку: " + ex.Message, "Авто-прогрев", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }

        private void LoadPrefetchFolders()
        {
            try
            {
                if (File.Exists(PrefetchStorePath))
                {
                    foreach (var line in File.ReadAllLines(PrefetchStorePath))
                    {
                        string p = line.Trim();
                        if (p.Length > 0 && !_lstPrefetchDirs.Items.Contains(p))
                            _lstPrefetchDirs.Items.Add(p);
                    }
                }
            }
            catch { }
        }

        private void SavePrefetchFolders()
        {
            try
            {
                var lines = new List<string>();
                foreach (var it in _lstPrefetchDirs.Items) lines.Add(it.ToString());
                File.WriteAllLines(PrefetchStorePath, lines.ToArray());
            }
            catch { }
        }

        private void StyleListView(ListView lv, Color accent, bool isVolTable, bool isDiskTable)
        {
            lv.View = View.Details;
            lv.FullRowSelect = true;
            lv.GridLines = false;
            lv.OwnerDraw = true;
            lv.BackColor = Theme.CardBg;
            lv.ForeColor = Theme.TextMain;
            lv.BorderStyle = BorderStyle.FixedSingle;
            lv.SmallImageList = new ImageList { ImageSize = new Size(1, 26) };

            try
            {
                var prop = typeof(Control).GetProperty("DoubleBuffered",
                    System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic);
                if (prop != null) prop.SetValue(lv, true, null);
            }
            catch { }

            Color lineCol = Color.FromArgb(65, accent.R, accent.G, accent.B);
            Color selBg = Color.FromArgb(46, accent.R, accent.G, accent.B);
            Color stripeBg = Color.FromArgb(24, 24, 30);
            int hoverIdx = -1;

            Action applyDarkScroll = () =>
            {
                try { if (lv.IsHandleCreated) NativeMethods.SetWindowTheme(lv.Handle, "DarkMode_Explorer", null); } catch { }
            };
            lv.HandleCreated += (s, e) => applyDarkScroll();
            applyDarkScroll();

            lv.MouseMove += (s, e) =>
            {
                var info = lv.HitTest(e.Location);
                int idx = info.Item != null ? info.Item.Index : -1;
                if (idx != hoverIdx)
                {
                    int old = hoverIdx;
                    hoverIdx = idx;
                    if (old >= 0 && old < lv.Items.Count) lv.Invalidate(lv.Items[old].Bounds);
                    if (hoverIdx >= 0 && hoverIdx < lv.Items.Count) lv.Invalidate(lv.Items[hoverIdx].Bounds);
                }
            };
            lv.MouseLeave += (s, e) =>
            {
                if (hoverIdx >= 0 && hoverIdx < lv.Items.Count)
                {
                    int old = hoverIdx;
                    hoverIdx = -1;
                    lv.Invalidate(lv.Items[old].Bounds);
                }
                else hoverIdx = -1;
            };

            lv.DrawColumnHeader += (s, e) =>
            {
                using (var bg = new SolidBrush(Theme.BgBar))
                    e.Graphics.FillRectangle(bg, e.Bounds);
                using (var sep = new Pen(Theme.Border, 1))
                    e.Graphics.DrawLine(sep, e.Bounds.Right - 1, e.Bounds.Top + 4, e.Bounds.Right - 1, e.Bounds.Bottom - 4);
                using (var acc = new Pen(accent, 2))
                    e.Graphics.DrawLine(acc, e.Bounds.Left, e.Bounds.Bottom - 1, e.Bounds.Right, e.Bounds.Bottom - 1);
                var tr = new Rectangle(e.Bounds.X + 8, e.Bounds.Y, Math.Max(1, e.Bounds.Width - 12), e.Bounds.Height);
                TextRenderer.DrawText(e.Graphics, e.Header.Text,
                    new Font("Segoe UI", 8.2f, FontStyle.Bold), tr, Theme.TextDim,
                    TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            };

            lv.DrawItem += (s, e) =>
            {
                // Intentionally empty in Details view: DrawSubItem paints each cell
                // so Windows hover partial-repaints never erase subitem text.
            };

            lv.DrawSubItem += (s, e) =>
            {
                Color rowBg = e.Item.Selected ? selBg : ((e.ItemIndex == hoverIdx) ? Theme.CardHover : ((e.ItemIndex % 2 == 1) ? stripeBg : Theme.CardBg));
                using (var bg = new SolidBrush(rowBg))
                    e.Graphics.FillRectangle(bg, e.Bounds);
                if (e.ColumnIndex == 0 && e.Item.Selected)
                {
                    using (var bar = new SolidBrush(accent))
                        e.Graphics.FillRectangle(bar, e.Bounds.Left, e.Bounds.Top + 1, 3, e.Bounds.Height - 2);
                }
                using (var lp = new Pen(lineCol, 1))
                    e.Graphics.DrawLine(lp, e.Bounds.Left, e.Bounds.Bottom - 1, e.Bounds.Right, e.Bounds.Bottom - 1);

                string txt = e.SubItem.Text ?? "";
                Color fg = e.Item.ForeColor;
                var tr = new Rectangle(e.Bounds.X + 8, e.Bounds.Y, Math.Max(1, e.Bounds.Width - 12), e.Bounds.Height);

                if (isVolTable)
                {
                    if (e.ColumnIndex == 0) fg = Theme.TextMain;
                    else if (e.ColumnIndex == 1) fg = (txt == "Активен") ? Theme.Emerald : Theme.Amber;
                    else if (e.ColumnIndex == 2) fg = txt.StartsWith("Defer") ? Theme.Amber : (txt.StartsWith("ReadWrite") ? Theme.Violet : Theme.Cyan);
                    else if (e.ColumnIndex == 6) fg = (txt == "Нет") ? Theme.TextDim : Theme.Emerald;
                    else if (e.ColumnIndex == 7) fg = (txt != "0") ? Theme.Amber : Theme.TextDim;
                    else if (e.ColumnIndex == 8)
                    {
                        double pct = 0;
                        string num = txt.Replace("%", "").Replace(",", ".").Trim();
                        double.TryParse(num, System.Globalization.NumberStyles.Any, System.Globalization.CultureInfo.InvariantCulture, out pct);
                        if (pct < 0) pct = 0; if (pct > 100) pct = 100;
                        int bw = (int)((e.Bounds.Width - 10) * (pct / 100.0));
                        var barRect = new Rectangle(e.Bounds.X + 4, e.Bounds.Y + 5, Math.Max(2, bw), Math.Max(4, e.Bounds.Height - 11));
                        using (var bb = new SolidBrush(Color.FromArgb(48, Theme.Cyan)))
                            e.Graphics.FillRectangle(bb, barRect);
                        fg = pct >= 25 ? Theme.Cyan : Theme.TextMain;
                    }
                }
                else if (isDiskTable)
                {
                    if (e.ColumnIndex == 2 || e.ColumnIndex == 6)
                    {
                        if (txt.StartsWith("SSD") || txt.Contains("L2)")) fg = Theme.Emerald;
                        else if (txt.StartsWith("HDD") || txt.Contains("L1:")) fg = Theme.Amber;
                        else if (txt.StartsWith("USB") || txt.StartsWith("НЕ")) fg = Theme.Rose;
                        else fg = Theme.TextDim;
                    }
                }

                TextRenderer.DrawText(e.Graphics, txt, lv.Font, tr, fg,
                    TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            };

            lv.Resize += (s, e) => FitLastColumn(lv);
            lv.VisibleChanged += (s, e) => FitLastColumn(lv);
        }

        private static void FitLastColumn(ListView lv)
        {
            if (lv == null || lv.Columns.Count == 0 || lv.ClientSize.Width <= 0) return;
            int used = 0;
            for (int i = 0; i < lv.Columns.Count - 1; i++) used += lv.Columns[i].Width;
            int rem = lv.ClientSize.Width - used;
            int target = Math.Max(60, rem);
            if (lv.Columns[lv.Columns.Count - 1].Width != target)
                lv.Columns[lv.Columns.Count - 1].Width = target;
        }

        private void HideToTray()
        {
            Hide();
            _tray.ShowBalloonTip(1500, "AnyCache", "Свёрнуто в трей. Двойной клик для открытия.", ToolTipIcon.Info);
        }

        private void RestoreFromTray()
        {
            Show();
            WindowState = FormWindowState.Normal;
            Activate();
        }

        private HashSet<string> ParseExcludeExts()
        {
            var set = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var raw in _txtExcludeMask.Text.Split(new[] { ';', ',', ' ' }, StringSplitOptions.RemoveEmptyEntries))
            {
                string t = raw.Trim();
                if (t.StartsWith("*")) t = t.Substring(1);
                if (!t.StartsWith(".")) t = "." + t;
                set.Add(t);
            }
            return set;
        }

        private void StartPrefetch()
        {
            if (_lstPrefetchDirs.Items.Count == 0)
            {
                MessageBox.Show("Добавь хотя бы одну папку кнопкой «+ Добавить…».", "Prefetch", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            var dirs = new List<string>();
            foreach (var it in _lstPrefetchDirs.Items) dirs.Add(it.ToString());
            var excl = ParseExcludeExts();
            long maxBytes = (long)_numMaxFileMb.Value * 1048576L;
            _cancelPrefetch = false;
            _barPrefetch.Value = 0;
            _lblPrefetchStatus.Text = "Сканирование файлов...";

            ThreadPool.QueueUserWorkItem(_ =>
            {
                var files = new List<string>();
                int skippedLarge = 0;
                foreach (var dir in dirs)
                {
                    if (!Directory.Exists(dir)) continue;
                    try
                    {
                        foreach (var f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories))
                        {
                            if (excl.Contains(Path.GetExtension(f))) continue;
                            if (maxBytes > 0)
                            {
                                try { if (new FileInfo(f).Length > maxBytes) { skippedLarge++; continue; } } catch { }
                            }
                            files.Add(f);
                        }
                    }
                    catch { }
                }

                long totalBytes = 0;
                int done = 0;
                byte[] buf = new byte[512 * 1024];
                foreach (var f in files)
                {
                    if (_cancelPrefetch) break;
                    bool readOk = false;
                    // Try unbuffered read with full sharing (never blocks running executables!)
                    try
                    {
                        using (var h = NativeMethods.CreateFileW(f, NativeMethods.GENERIC_READ,
                            NativeMethods.FILE_SHARE_READ | NativeMethods.FILE_SHARE_WRITE | NativeMethods.FILE_SHARE_DELETE,
                            IntPtr.Zero, NativeMethods.OPEN_EXISTING, NativeMethods.FILE_FLAG_NO_BUFFERING, IntPtr.Zero))
                        {
                            if (!h.IsInvalid)
                            {
                                using (var fs = new FileStream(h, FileAccess.Read, buf.Length, false))
                                {
                                    int n;
                                    while (!_cancelPrefetch && (n = fs.Read(buf, 0, buf.Length)) > 0) totalBytes += n;
                                    readOk = true;
                                }
                            }
                        }
                    }
                    catch { }

                    // Fallback for small / non-sector-aligned files
                    if (!readOk && !_cancelPrefetch)
                    {
                        try
                        {
                            using (var fs = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                            {
                                int n;
                                while (!_cancelPrefetch && (n = fs.Read(buf, 0, buf.Length)) > 0) totalBytes += n;
                            }
                        }
                        catch { }
                    }

                    done++;
                    if (done % 5 == 0 || done == files.Count)
                    {
                        int pct = files.Count == 0 ? 100 : (done * 100 / files.Count);
                        long tb = totalBytes; int dd = done; int tot = files.Count;
                        BeginInvoke(new Action(() =>
                        {
                            _barPrefetch.Value = Math.Min(100, pct);
                            _lblPrefetchStatus.Text = string.Format("Прогрето {0}/{1} файлов ({2:0.0} МБ)", dd, tot, tb / 1048576.0);
                        }));
                    }
                }
                bool cancelled = _cancelPrefetch;
                BeginInvoke(new Action(() =>
                {
                    _barPrefetch.Value = cancelled ? _barPrefetch.Value : 100;
                    _lblPrefetchStatus.Text = cancelled
                        ? string.Format("Остановлено: прогрето {0}/{1} файлов ({2:0.0} МБ).", done, files.Count, totalBytes / 1048576.0)
                        : string.Format("Готово: прогрето {0} файлов из {1} папок ({2:0.0} МБ){3}.",
                            files.Count, dirs.Count, totalBytes / 1048576.0,
                            skippedLarge > 0 ? (", пропущено > порога: " + skippedLarge) : "");
                }));
            });
        }

        private void ApplyBlacklist()
        {
            if (_lstPrefetchDirs.Items.Count == 0)
            {
                MessageBox.Show("Сначала добавь хотя бы одну папку выше.", "Blacklist", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            var excl = ParseExcludeExts();
            long maxBytes = (long)_numMaxFileMb.Value * 1048576L;
            var ranges = new List<NativeMethods.PC_EXCLUDE_RANGE>();
            int matchedFiles = 0;
            foreach (var it in _lstPrefetchDirs.Items)
            {
                string dir = it.ToString();
                if (!Directory.Exists(dir)) continue;
                try
                {
                    foreach (var f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories))
                    {
                        bool byExt = excl.Contains(Path.GetExtension(f));
                        bool bySize = false;
                        if (!byExt && maxBytes > 0)
                        {
                            try { bySize = new FileInfo(f).Length >= maxBytes; } catch { }
                        }
                        if (!byExt && !bySize) continue;
                        matchedFiles++;
                        foreach (var r in NativeMethods.GetFileExtents(f))
                        {
                            ranges.Add(r);
                            if (ranges.Count >= NativeMethods.PC_MAX_EXCLUDES) break;
                        }
                        if (ranges.Count >= NativeMethods.PC_MAX_EXCLUDES) break;
                    }
                }
                catch { }
                if (ranges.Count >= NativeMethods.PC_MAX_EXCLUDES) break;
            }

            var req = new NativeMethods.PC_EXCLUDES_REQUEST
            {
                volume_id = _volList.SelectedItems.Count > 0 ? (uint)_volList.SelectedItems[0].Tag : 0xFFFFFFFFu,
                count = (uint)ranges.Count,
                ranges = new NativeMethods.PC_EXCLUDE_RANGE[NativeMethods.PC_MAX_EXCLUDES]
            };
            for (int i = 0; i < ranges.Count; i++) req.ranges[i] = ranges[i];

            int err;
            if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_SET_EXCLUDES, req, out err))
            {
                MessageBox.Show("Ошибка IOCTL_PC_SET_EXCLUDES (код " + err + ").\nНужен драйвер v0.4.0.0.", "Blacklist", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            _lastBlacklistCount = ranges.Count;
            _lblPrefetchStatus.Text = string.Format("Blacklist обновлён: {0} файлов → {1} LBA-диапазонов исключено из кэша.", matchedFiles, ranges.Count);
        }

        private void ClearBlacklist()
        {
            var req = new NativeMethods.PC_EXCLUDES_REQUEST
            {
                volume_id = 0xFFFFFFFFu,
                count = 0,
                ranges = new NativeMethods.PC_EXCLUDE_RANGE[NativeMethods.PC_MAX_EXCLUDES]
            };
            int err;
            if (NativeMethods.SendStruct(NativeMethods.IOCTL_PC_SET_EXCLUDES, req, out err))
            {
                _lastBlacklistCount = 0;
                _lblPrefetchStatus.Text = "Blacklist очищен.";
            }
        }

        private uint GetActiveVolumeId()
        {
            if (_volList.SelectedItems.Count > 0) return (uint)_volList.SelectedItems[0].Tag;
            if (_volList.Items.Count > 0) return (uint)_volList.Items[0].Tag;
            return _lastVolIds.Count > 0 ? _lastVolIds[0] : 0u;
        }

        private void ResolveExplorerFiles()
        {
            if (!_connected || _lastVolIds.Count == 0 || _cmbNtfsDrive.SelectedItem == null) return;
            uint vol = GetActiveVolumeId();
            string drv = _cmbNtfsDrive.SelectedItem.ToString();
            _lblLegendCounts.Text = "Определение файлов NTFS на " + drv + " ...";

            ThreadPool.QueueUserWorkItem(_ =>
            {
                NativeMethods.PC_DUMP_RESPONSE resp;
                int err;
                if (!NativeMethods.TryDumpL1(vol, out resp, out err) || resp.returned_count == 0)
                {
                    BeginInvoke(new Action(() => _lblLegendCounts.Text = "Нет блоков в L1 для сопоставления."));
                    return;
                }
                var ids = new ulong[resp.returned_count];
                for (int i = 0; i < resp.returned_count; i++) ids[i] = resp.entries[i].block_id;
                var map = NativeMethods.ResolveNtfsFiles(drv, ids, resp.block_size);
                BeginInvoke(new Action(() =>
                {
                    _ntfsNames.Clear();
                    _ntfsQueried = true;
                    foreach (var kv in map) _ntfsNames[kv.Key] = kv.Value;
                    _lblLegendCounts.Text = string.Format("Определено файлов NTFS ({0}): {1} совпадений из {2} блоков.", drv, map.Count, Math.Min((int)resp.returned_count, 128));
                    RefreshExplorer();
                }));
            });
        }

        private void RefreshExplorer()
        {
            if (!_connected || _lastVolIds.Count == 0) return;
            uint vol = GetActiveVolumeId();
            NativeMethods.PC_DUMP_RESPONSE resp;
            int err;
            if (!NativeMethods.TryDumpL1(vol, out resp, out err))
            {
                _heatMap.ReturnedCount = 0;
                _heatMap.Invalidate();
                return;
            }
            _heatMap.Entries = resp.entries ?? new NativeMethods.PC_DUMP_ENTRY[0];
            _heatMap.ReturnedCount = (int)resp.returned_count;
            _heatMap.Invalidate();

            int hot = 0, clean = 0, dirty = 0;
            _dumpList.BeginUpdate();
            _dumpList.Items.Clear();
            for (int i = 0; i < resp.returned_count && i < NativeMethods.PC_MAX_DUMP_ENTRIES; i++)
            {
                var en = resp.entries[i];
                if ((en.flags & 2u) != 0) dirty++;
                else if ((en.flags & 1u) != 0) hot++;
                else clean++;

                ulong off = en.block_id * (ulong)resp.block_size;
                string st = ((en.flags & 2u) != 0 ? "Dirty " : "Clean ") + ((en.flags & 1u) != 0 ? "(Hot)" : "(Cold)");
                string fname;
                if (!_ntfsNames.TryGetValue(en.block_id, out fname))
                    fname = _ntfsQueried ? "— (служебный кластер / не в первых 128)" : "— (нажми «Показать файлы»)";

                var item = new ListViewItem(en.block_id.ToString("N0"));
                item.SubItems.Add((off / 1048576.0).ToString("0.00") + " МБ");
                item.SubItems.Add(st);
                item.SubItems.Add(fname);
                if ((en.flags & 2u) != 0) item.ForeColor = Theme.Amber;
                else if ((en.flags & 1u) != 0) item.ForeColor = Theme.Cyan;
                else item.ForeColor = Color.FromArgb(45, 212, 191);
                _dumpList.Items.Add(item);
            }
            _dumpList.EndUpdate();
            if (!_lblLegendCounts.Text.StartsWith("Определено файлов"))
            {
                _lblLegendCounts.Text = string.Format("Том {0}: показано {1} из {2} блоков — горячих {3}, чистых {4}, dirty {5}.",
                    vol, resp.returned_count, resp.total_valid, hot, clean, dirty);
            }
        }

        private void LoadSystemDisks()
        {
            string filter = _txtSearch.Text.Trim();
            _diskList.BeginUpdate();
            _diskList.Items.Clear();
            string hwText = "";
            foreach (DriveInfo di in DriveInfo.GetDrives())
            {
                try
                {
                    if (!di.IsReady) continue;
                    string kind = NativeMethods.DetectDriveKind(di);
                    string line = di.Name + " " + di.VolumeLabel + " " + kind + " " + di.DriveFormat;
                    if (filter.Length > 0 && line.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0) continue;

                    double totalGb = di.TotalSize / 1073741824.0;
                    double freeGb = di.AvailableFreeSpace / 1073741824.0;
                    string rec = kind == "HDD" ? "L1: 1–4 ГБ, блок 16–64 КБ"
                               : kind == "SSD / NVMe" ? "Блок 4 КБ (подходит для L2)"
                               : kind.StartsWith("USB") ? "НЕ для L2-кэша"
                               : "Блок 4 КБ";
                    var item = new ListViewItem(di.Name.TrimEnd('\\'));
                    item.SubItems.Add(string.IsNullOrEmpty(di.VolumeLabel) ? "(без метки)" : di.VolumeLabel);
                    item.SubItems.Add(kind);
                    item.SubItems.Add(di.DriveFormat);
                    item.SubItems.Add(totalGb.ToString("0.0") + " ГБ");
                    item.SubItems.Add(freeGb.ToString("0.0") + " ГБ");
                    item.SubItems.Add(rec);
                    if (kind.StartsWith("USB")) item.ForeColor = Theme.Rose;
                    else if (kind == "SSD / NVMe") item.ForeColor = Theme.Emerald;
                    _diskList.Items.Add(item);
                    hwText += string.Format("{0}  {1}  •  {2}  •  {3:0.0} ГБ\n", di.Name.TrimEnd('\\'), kind, di.DriveFormat, totalGb);
                }
                catch { }
            }
            _diskList.EndUpdate();
            _inspHw.Text = "НАКОПИТЕЛИ:\n" + (hwText.Length > 0 ? hwText : "Нет данных");
        }

        private void OnConfigure()
        {
            if (!_connected) { MessageBox.Show("Драйвер не загружен.", "AnyCache"); return; }
            var vols = new List<uint>();
            foreach (uint id in _lastVolIds)
            {
                if (_chkHideHidden.Checked && _hiddenVolIds.Contains(id)) continue;
                vols.Add(id);
            }
            if (vols.Count == 0) vols.AddRange(_lastVolIds);

            uint defVol = _volList.SelectedItems.Count > 0
                ? (uint)_volList.SelectedItems[0].Tag
                : (vols.Count > 0 ? vols[0] : 0xFFFFFFFFu);
            using (var dlg = new ConfigDialog(vols, defVol, _volLabels, _lastReadAhead))
            {
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    int err;
                    if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_CONFIGURE, new NativeMethods.PC_CONFIG_REQUEST
                    {
                        volume_id = dlg.SelectedVolumeId, block_size = dlg.SelectedBlockSize,
                        l1_size_mb = dlg.SelectedL1Mb, mode = dlg.SelectedMode,
                        defer_latency_ms = dlg.SelectedDeferMs, acknowledge_defer_risk = dlg.AcknowledgeRisk ? 1u : 0u,
                        flush_mode = dlg.SelectedFlushMode, write_quota_pct = dlg.SelectedWriteQuotaPct
                    }, out err))
                        MessageBox.Show("Ошибка настройки (код " + err + ").", "AnyCache", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    else
                    {
                        int raErr;
                        if (NativeMethods.SendStruct(NativeMethods.IOCTL_PC_SET_READAHEAD,
                            new NativeMethods.PC_READAHEAD_REQUEST { volume_id = dlg.SelectedVolumeId, blocks = dlg.SelectedReadAhead }, out raErr))
                            _lastReadAhead = (int)dlg.SelectedReadAhead;
                        else
                            MessageBox.Show("Ошибка Read-Ahead (код " + raErr + ").", "Read-Ahead", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    }
                    PollDriver();
                }
            }
        }

        private void OnAttachL2()
        {
            if (!_connected || _lastVolIds.Count == 0) return;
            var vols = new List<uint>();
            foreach (uint id in _lastVolIds)
            {
                if (_chkHideHidden.Checked && _hiddenVolIds.Contains(id)) continue;
                vols.Add(id);
            }
            if (vols.Count == 0) vols.AddRange(_lastVolIds);

            uint defVol = GetActiveVolumeId();
            using (var dlg = new L2AttachDialog(vols, defVol, _volLabels))
            {
                if (dlg.ShowDialog(this) == DialogResult.OK)
                {
                    int err;
                    if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_ATTACH_L2, new NativeMethods.PC_L2_ATTACH_REQUEST
                    {
                        volume_id = dlg.SelectedVolumeId, capacity_mb = dlg.SelectedCapacityMb, path = dlg.SelectedNtPath
                    }, out err))
                        MessageBox.Show("Ошибка подключения L2 (код " + err + ")." + (err == 3 ? "\nПуть не найден — проверь букву диска (например, D:\\l2_cache.bin)." : ""), "L2-кэш", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    PollDriver();
                }
            }
        }

        private void OnFlushDirty()
        {
            if (!_connected) return;
            uint vol = _volList.SelectedItems.Count > 0 ? (uint)_volList.SelectedItems[0].Tag : 0xFFFFFFFFu;
            int err;
            if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_FLUSH_DIRTY,
                new NativeMethods.PC_FLUSH_DIRTY_REQUEST { volume_id = vol }, out err))
            {
                MessageBox.Show("Ошибка Flush Dirty (код " + err + ").\nНужен драйвер v0.8.0.0.", "Flush Dirty", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            _sbStatus.Text = "● Dirty-блоки сброшены на диск (кэш чтения сохранён)";
            PollDriver();
        }

        private void OnReleaseL1()
        {
            if (!_connected) return;
            if (_volList.SelectedItems.Count == 0)
            {
                MessageBox.Show("Сначала выбери том в таблице.", "Выгрузка кэша", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            uint vol = (uint)_volList.SelectedItems[0].Tag;
            var res = MessageBox.Show(
                "Отключить кэш на Том " + vol + ", сбросить все Dirty-блоки и полностью освободить L1 RAM (0 МБ)?\n\nВернуть можно в любой момент кнопкой «Настроить L1…».",
                "Отключить кэш (0 МБ)",
                MessageBoxButtons.YesNo,
                MessageBoxIcon.Question
            );
            if (res != DialogResult.Yes) return;
            int err;
            if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_RELEASE_L1,
                new NativeMethods.PC_L2_DETACH_REQUEST { volume_id = vol }, out err))
            {
                MessageBox.Show("Ошибка выгрузки L1 (код " + err + ").\nНужен драйвер v0.6.2.0.", "Выгрузка кэша", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
            PollDriver();
        }

        private void OnDetachL2()
        {
            if (!_connected) return;
            uint vol = _volList.SelectedItems.Count > 0 ? (uint)_volList.SelectedItems[0].Tag : 0xFFFFFFFFu;
            int err;
            if (!NativeMethods.SendStruct(NativeMethods.IOCTL_PC_DETACH_L2, new NativeMethods.PC_L2_DETACH_REQUEST { volume_id = vol }, out err))
                MessageBox.Show("Ошибка отключения L2 (код " + err + ").", "L2-кэш", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            PollDriver();
        }

        private void OnPauseHiddenVolumes()
        {
            if (!_connected) return;
            if (_hiddenVolIds.Count == 0)
            {
                MessageBox.Show("Служебных томов не найдено.", "AnyCache", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            int ok = 0;
            foreach (uint vid in _hiddenVolIds)
            {
                int err;
                if (NativeMethods.SendStruct(NativeMethods.IOCTL_PC_SET_ENABLED,
                    new NativeMethods.PC_ENABLE_REQUEST { volume_id = vid, enabled = 0u }, out err))
                    ok++;
            }
            MessageBox.Show(string.Format("Поставлено на паузу служебных томов: {0} из {1}.", ok, _hiddenVolIds.Count),
                "AnyCache", MessageBoxButtons.OK, MessageBoxIcon.Information);
            PollDriver();
        }

        private void OnTogglePause()
        {
            if (!_connected) return;
            uint vol = 0xFFFFFFFFu; bool enable = _allPaused;
            if (_volList.SelectedItems.Count > 0)
            {
                vol = (uint)_volList.SelectedItems[0].Tag;
                enable = _volList.SelectedItems[0].SubItems[1].Text == "Пауза";
            }
            int err;
            NativeMethods.SendStruct(NativeMethods.IOCTL_PC_SET_ENABLED, new NativeMethods.PC_ENABLE_REQUEST { volume_id = vol, enabled = enable ? 1u : 0u }, out err);
            PollDriver();
        }

        private void OnSimpleAction(uint ioctl, string name)
        {
            if (!_connected) return;
            int err;
            if (!NativeMethods.SendSimple(ioctl, out err))
                MessageBox.Show(name + " — ошибка " + err + ".", "AnyCache", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            PollDriver();
        }

        private void UpdateInspector()
        {
            if (_volList.SelectedItems.Count == 0) { _inspTitle.Text = "Все тома"; return; }
            var it = _volList.SelectedItems[0];
            _inspTitle.Text = it.Text + " — " + it.SubItems[2].Text;
            _inspStats.Text =
                "Статус:    " + it.SubItems[1].Text + "\n" +
                "Блок:      " + it.SubItems[3].Text + "\n" +
                "L1 кэш:    " + it.SubItems[4].Text + "\n" +
                "Занято L1: " + it.SubItems[5].Text + "\n" +
                "L2 кэш:    " + it.SubItems[6].Text + "\n" +
                "Dirty:     " + it.SubItems[7].Text + "\n" +
                "Попадания: " + it.SubItems[8].Text + "\n" +
                "ReadAhead: " + _lastReadAhead + " бл.\n" +
                "Blacklist: " + _lastBlacklistCount + " диап.";
        }

        private static string ModeLabel(uint mode)
        {
            if (mode == NativeMethods.PC_MODE_READ_WRITE) return "ReadWrite WT";
            if (mode == NativeMethods.PC_MODE_DEFER_WRITE) return "Defer-Write";
            return "ReadOnly L1";
        }

        private void PollDriver()
        {
            NativeMethods.PC_VOLUME_LIST list;
            NativeMethods.PC_CACHE_STATS total;
            int err;
            if (!NativeMethods.TryListVolumes(out list, out total, out err))
            {
                _connected = false;
                _sbStatus.ForeColor = Theme.Rose;
                _sbStatus.Text = "● Драйвер не загружен (" + err + ")";
                _tray.Text = "AnyCache — не подключён";
                return;
            }

            _connected = true;
            _sbStatus.ForeColor = Theme.Emerald;
            _sbStatus.Text = "● Обновление каждые 1 с";

            string filter = _txtSearch.Text.Trim();
            bool anyEnabled = false;
            int selIdx = _volList.SelectedIndices.Count > 0 ? _volList.SelectedIndices[0] : -1;
            _lastVolIds.Clear();
            _hiddenVolIds.Clear();
            _volLabels.Clear();

            if (list.fail_safe_triggered != 0 && !_failSafeShown)
            {
                _failSafeShown = true;
                MessageBox.Show(
                    "Обнаружено аварийное выключение (DirtyBoot).\nРежим Defer-Write автоматически откатился в безопасный ReadWrite (Write-Through).",
                    "Fail-Safe защита",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Warning
                );
            }

            // Battery Guard: flush dirty blocks and revert Defer-Write to safe Write-Through on AC->Battery or < 20%
            var pwr = SystemInformation.PowerStatus;
            bool onBattery = (pwr.PowerLineStatus == PowerLineStatus.Offline);
            bool transitionedOffline = (_lastPowerLine != PowerLineStatus.Offline && onBattery);
            bool lowBattery = onBattery && pwr.BatteryLifePercent >= 0f && pwr.BatteryLifePercent < 0.20f;
            _lastPowerLine = pwr.PowerLineStatus;
            if (!onBattery) _batteryGuardAlerted = false;
            if (_chkBatteryGuard.Checked && (transitionedOffline || (lowBattery && !_batteryGuardAlerted)))
            {
                bool revertedAny = false;
                for (int i = 0; i < list.count && i < NativeMethods.PC_MAX_VOLUMES; i++)
                {
                    var bv = list.volumes[i];
                    if (bv.mode == NativeMethods.PC_MODE_DEFER_WRITE && bv.stats.block_size > 0 && bv.stats.capacity_blocks > 0)
                    {
                        int bErr;
                        NativeMethods.SendStruct(NativeMethods.IOCTL_PC_FLUSH_DIRTY,
                            new NativeMethods.PC_FLUSH_DIRTY_REQUEST { volume_id = bv.volume_id }, out bErr);
                        uint mb = (uint)((bv.stats.capacity_blocks * bv.stats.block_size) / 1048576UL);
                        if (mb < 4u) mb = 4u;
                        NativeMethods.SendStruct(NativeMethods.IOCTL_PC_CONFIGURE, new NativeMethods.PC_CONFIG_REQUEST
                        {
                            volume_id = bv.volume_id, block_size = bv.stats.block_size,
                            l1_size_mb = mb, mode = NativeMethods.PC_MODE_READ_WRITE,
                            defer_latency_ms = bv.stats.defer_latency_ms, acknowledge_defer_risk = 0u,
                            flush_mode = NativeMethods.PC_FLUSH_NATIVE, write_quota_pct = 30u
                        }, out bErr);
                        revertedAny = true;
                    }
                }
                if (revertedAny)
                {
                    _batteryGuardAlerted = true;
                    _tray.ShowBalloonTip(4000, "Battery Guard",
                        "Питание от батареи — выполнен Flush Dirty и перевод Defer-Write в безопасный ReadWrite WT.",
                        ToolTipIcon.Warning);
                }
            }

            ulong maxIo = 0;
            for (int i = 0; i < list.count && i < NativeMethods.PC_MAX_VOLUMES; i++)
            {
                var s0 = list.volumes[i].stats;
                ulong io0 = s0.read_requests + s0.write_requests;
                if (io0 > maxIo) maxIo = io0;
            }

            NativeMethods.PC_CACHE_STATS shownTotal = new NativeMethods.PC_CACHE_STATS();
            bool hasShown = false;

            _volList.BeginUpdate();
            _volList.Items.Clear();
            for (int i = 0; i < list.count && i < NativeMethods.PC_MAX_VOLUMES; i++)
            {
                var v = list.volumes[i];
                var s = v.stats;
                _lastVolIds.Add(v.volume_id);
                bool en = v.enabled != 0;

                double capMb = (s.capacity_blocks * s.block_size) / 1048576.0;
                double usedMb = (s.valid_blocks * s.block_size) / 1048576.0;
                ulong io = s.read_requests + s.write_requests;
                bool isService = (list.count > 1) && (v.drive_letter == 0) && (s.l2_attached == 0) && (s.dirty_blocks == 0)
                    && (s.capacity_blocks == 0 || (!en && s.valid_blocks == 0));
                if (isService)
                {
                    _hiddenVolIds.Add(v.volume_id);
                    if (_chkHideHidden.Checked) continue;
                }

                if (en) anyEnabled = true;

                string vName = v.drive_letter >= (uint)'A' && v.drive_letter <= (uint)'Z'
                    ? string.Format("Том {0} ({1}:)", v.volume_id, (char)v.drive_letter)
                    : ("Том " + v.volume_id);
                _volLabels[v.volume_id] = vName;
                if (isService) vName += " (служ.)";
                if (filter.Length > 0 && vName.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0 && ModeLabel(v.mode).IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0)
                    continue;

                ulong hits = s.l1_read_hits + s.l2_read_hits;
                ulong denom = hits + s.read_misses;
                double hr = denom == 0 ? 0.0 : (100.0 * hits / denom);
                string l2Txt = s.l2_attached != 0
                    ? string.Format("{0:0}/{1:0} МБ", (s.l2_valid_blocks * s.block_size) / 1048576.0, (s.l2_capacity_blocks * s.block_size) / 1048576.0)
                    : "Нет";

                var item = new ListViewItem(vName) { Tag = v.volume_id };
                item.SubItems.Add(en ? "Активен" : "Пауза");
                item.SubItems.Add(ModeLabel(v.mode));
                item.SubItems.Add((s.block_size / 1024) + " КБ");
                item.SubItems.Add(capMb.ToString("0.0") + " МБ");
                item.SubItems.Add(usedMb.ToString("0.0") + " МБ");
                item.SubItems.Add(l2Txt);
                item.SubItems.Add(s.dirty_blocks.ToString("N0"));
                item.SubItems.Add(hr.ToString("0.0") + "%");
                if (!en) item.ForeColor = Theme.Amber;
                else if (isService) item.ForeColor = Theme.TextDim;
                else if (v.mode == NativeMethods.PC_MODE_DEFER_WRITE) item.ForeColor = Theme.Rose;
                _volList.Items.Add(item);

                hasShown = true;
                shownTotal.read_requests += s.read_requests;
                shownTotal.write_requests += s.write_requests;
                shownTotal.l1_read_hits += s.l1_read_hits;
                shownTotal.read_misses += s.read_misses;
                shownTotal.write_invalidations += s.write_invalidations;
                shownTotal.trim_invalidations += s.trim_invalidations;
                shownTotal.evictions += s.evictions;
                shownTotal.valid_blocks += s.valid_blocks;
                shownTotal.capacity_blocks += s.capacity_blocks;
                shownTotal.block_size = s.block_size;
                shownTotal.l2_read_hits += s.l2_read_hits;
                shownTotal.l2_demotions += s.l2_demotions;
                shownTotal.l2_valid_blocks += s.l2_valid_blocks;
                shownTotal.l2_capacity_blocks += s.l2_capacity_blocks;
                shownTotal.dirty_blocks += s.dirty_blocks;
                shownTotal.deferred_flushes += s.deferred_flushes;
                shownTotal.coalesced_write_blocks += s.coalesced_write_blocks;
                if (s.l2_attached != 0) shownTotal.l2_attached = 1;
            }
            if (selIdx >= 0 && selIdx < _volList.Items.Count) _volList.Items[selIdx].Selected = true;
            _volList.EndUpdate();
            FitLastColumn(_volList);

            _lblVolHeader.Text = _hiddenVolIds.Count > 0 && _chkHideHidden.Checked
                ? string.Format("ТОМА В ЯДРЕ  •  скрыто служебных: {0}", _hiddenVolIds.Count)
                : "ТОМА В ЯДРЕ";

            var statsSrc = (_chkHideHidden.Checked && hasShown) ? shownTotal : total;

            _allPaused = !anyEnabled;
            _btnPause.Text = _allPaused ? "Вкл." : "Пауза";

            ulong totalHits = statsSrc.l1_read_hits + statsSrc.l2_read_hits;
            ulong totalDenom = totalHits + statsSrc.read_misses;
            double totalHr = totalDenom == 0 ? 0.0 : (100.0 * totalHits / totalDenom);
            double totalCapMb = (statsSrc.capacity_blocks * statsSrc.block_size) / 1048576.0;
            double totalUsedMb = (statsSrc.valid_blocks * statsSrc.block_size) / 1048576.0;
            double rdRate = statsSrc.read_requests >= _prevReads ? (statsSrc.read_requests - _prevReads) : 0;
            double wrRate = statsSrc.write_requests >= _prevWrites ? (statsSrc.write_requests - _prevWrites) : 0;
            _prevReads = statsSrc.read_requests;
            _prevWrites = statsSrc.write_requests;

            double tbwSavedMb = (statsSrc.coalesced_write_blocks * statsSrc.block_size) / 1048576.0;
            _cardHit.Push((float)totalHr, totalHr.ToString("0.0") + "%", "Hits: " + totalHits.ToString("N0"), "100%");
            _cardRam.Push((float)totalUsedMb, totalUsedMb.ToString("0.0") + " MB", totalCapMb.ToString("0") + " MB всего", totalCapMb.ToString("0") + " MB");
            _cardL2.Push((float)(statsSrc.l2_read_hits + statsSrc.dirty_blocks), statsSrc.l2_attached != 0 ? "L2 ON" : "L2 OFF", "Dirty: " + statsSrc.dirty_blocks + "  L2 hits: " + statsSrc.l2_read_hits, "M4/M5");
            _cardRd.Push((float)rdRate, rdRate.ToString("0") + "/s", "Всего: " + statsSrc.read_requests.ToString("N0"), "Чтение");
            _cardWr.Push((float)wrRate, wrRate.ToString("0") + "/s", string.Format("TBW −{0:0.0} MB • Выт.: {1:N0}", tbwSavedMb, statsSrc.evictions), "Запись");

            _sbMeta.Text = string.Format("Томов: {0} (скрыто: {1})   Dirty: {2}   TBW −{3:0.0} MB   Blacklist: {4}   RA: {5} бл.",
                _volList.Items.Count, _chkHideHidden.Checked ? _hiddenVolIds.Count : 0, statsSrc.dirty_blocks, tbwSavedMb, _lastBlacklistCount, _lastReadAhead);
            _tray.Text = string.Format("AnyCache — {0:0.0}% hit", totalHr);
            if (_volList.SelectedItems.Count > 0) UpdateInspector();
            else
            {
                _inspStats.Text =
                    "Всего чтений:  " + statsSrc.read_requests.ToString("N0") + "\n" +
                    "Попаданий L1:  " + statsSrc.l1_read_hits.ToString("N0") + "\n" +
                    "Попаданий L2:  " + statsSrc.l2_read_hits.ToString("N0") + "\n" +
                    "Промахов:      " + statsSrc.read_misses.ToString("N0") + "\n" +
                    "Всего записей: " + statsSrc.write_requests.ToString("N0") + "\n" +
                    "Сбросов TRIM:  " + statsSrc.trim_invalidations.ToString("N0") + "\n" +
                    "Dirty / Flush: " + statsSrc.dirty_blocks + " / " + statsSrc.deferred_flushes + "\n" +
                    "Сэкономл. TBW: " + tbwSavedMb.ToString("0.0") + " МБ";
            }
        }

        protected override void WndProc(ref Message m)
        {
            const int WM_NCHITTEST = 0x84;
            const int HTLEFT = 10, HTRIGHT = 11, HTTOP = 12, HTTOPLEFT = 13, HTTOPRIGHT = 14, HTBOTTOM = 15, HTBOTTOMLEFT = 16, HTBOTTOMRIGHT = 17;
            base.WndProc(ref m);
            if (m.Msg == WM_NCHITTEST && WindowState == FormWindowState.Normal)
            {
                Point pt = PointToClient(new Point(m.LParam.ToInt32()));
                int g = 6;
                bool l = pt.X <= g, r = pt.X >= ClientSize.Width - g, t = pt.Y <= g, b = pt.Y >= ClientSize.Height - g;
                if (t && l) m.Result = (IntPtr)HTTOPLEFT;
                else if (t && r) m.Result = (IntPtr)HTTOPRIGHT;
                else if (b && l) m.Result = (IntPtr)HTBOTTOMLEFT;
                else if (b && r) m.Result = (IntPtr)HTBOTTOMRIGHT;
                else if (l) m.Result = (IntPtr)HTLEFT;
                else if (r) m.Result = (IntPtr)HTRIGHT;
                else if (t) m.Result = (IntPtr)HTTOP;
                else if (b) m.Result = (IntPtr)HTBOTTOM;
            }
        }

        [STAThread]
        static void Main(string[] args)
        {
            Loc.IsEn = LoadLangIsEn();
            bool min = false, pref = false;
            if (args != null)
            {
                foreach (var a in args)
                {
                    if (string.Equals(a, "--minimized", StringComparison.OrdinalIgnoreCase)) min = true;
                    else if (string.Equals(a, "--prefetch", StringComparison.OrdinalIgnoreCase)) pref = true;
                }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm(min, pref));
        }
    }
}
