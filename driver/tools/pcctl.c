#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winioctl.h>

#include "../include/pc_ioctl.h"

static void print_usage(const char *prog) {
    printf("Usage: %s <stats|reset|flush|flush-dirty|l2-attach|l2-detach|help>\n", prog);
    printf("  stats                           - Query L1/L2/Defer-Write statistics\n");
    printf("  reset                           - Reset cache counters\n");
    printf("  flush                           - Drain dirty blocks and flush clean L1/L2 metadata\n");
    printf("  flush-dirty [vol|all]           - Drain dirty blocks while keeping clean L1 read cache\n");
    printf("  l2-attach <vol> <mb> <nt_path>  - Attach L2 cache file (e.g. \\\\??\\\\E:\\\\l2.bin)\n");
    printf("  l2-detach <vol|all>             - Detach L2 cache cleanly\n");
    printf("  help                            - Show this help message\n");
}

static void print_open_error(DWORD err) {
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        fprintf(stderr, "Error %lu: control device %ls not found (driver is not loaded).\n",
                (unsigned long)err, PC_WIN32_PATH);
    } else if (err == ERROR_ACCESS_DENIED) {
        fprintf(stderr, "Error %lu: access denied. Run as Administrator.\n",
                (unsigned long)err);
    } else {
        fprintf(stderr, "Error %lu: failed to open %ls.\n",
                (unsigned long)err, PC_WIN32_PATH);
    }
}

static HANDLE open_ctl_device(void) {
    HANDLE h = CreateFileW(
        PC_WIN32_PATH,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );
    if (h == INVALID_HANDLE_VALUE) {
        print_open_error(GetLastError());
    }
    return h;
}

static int cmd_stats(void) {
    HANDLE h = open_ctl_device();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    PC_CACHE_STATS stats;
    memset(&stats, 0, sizeof(stats));
    DWORD returned = 0;

    BOOL ok = DeviceIoControl(
        h,
        IOCTL_PC_GET_STATS,
        NULL,
        0,
        &stats,
        (DWORD)sizeof(stats),
        &returned,
        NULL
    );
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);

    if (!ok || returned < sizeof(stats)) {
        fprintf(stderr, "IOCTL_PC_GET_STATS failed (err=%lu, bytes=%lu, expected=%lu)\n",
                (unsigned long)err, (unsigned long)returned, (unsigned long)sizeof(stats));
        return 1;
    }

    unsigned long long total_hits = (unsigned long long)(stats.l1_read_hits + stats.l2_read_hits);
    unsigned long long total_reads = (unsigned long long)(total_hits + stats.read_misses);
    double hit_rate = (total_reads == 0) ? 0.0 : (100.0 * (double)total_hits / (double)total_reads);

    printf("=== PrimoCache Clone v0.3.0.0 Stats ===\n");
    printf("Block size:          %u bytes\n", (unsigned int)stats.block_size);
    printf("L1 capacity blocks:  %llu\n", (unsigned long long)stats.capacity_blocks);
    printf("L1 valid blocks:     %llu\n", (unsigned long long)stats.valid_blocks);
    printf("Read requests:       %llu\n", (unsigned long long)stats.read_requests);
    printf("Write requests:      %llu\n", (unsigned long long)stats.write_requests);
    printf("L1 read hits:        %llu\n", (unsigned long long)stats.l1_read_hits);
    printf("L2 read hits:        %llu\n", (unsigned long long)stats.l2_read_hits);
    printf("Read misses:         %llu\n", (unsigned long long)stats.read_misses);
    printf("Read hit rate:       %.1f%%\n", hit_rate);
    printf("Write invalidations: %llu\n", (unsigned long long)stats.write_invalidations);
    printf("TRIM invalidations:  %llu\n", (unsigned long long)stats.trim_invalidations);
    printf("Evictions:           %llu\n", (unsigned long long)stats.evictions);
    printf("L2 attached:         %s\n", stats.l2_attached ? "yes" : "no");
    printf("L2 demotions:        %llu\n", (unsigned long long)stats.l2_demotions);
    printf("L2 blocks:           %llu / %llu\n",
           (unsigned long long)stats.l2_valid_blocks,
           (unsigned long long)stats.l2_capacity_blocks);
    printf("Dirty blocks:        %llu\n", (unsigned long long)stats.dirty_blocks);
    printf("Deferred flushes:    %llu\n", (unsigned long long)stats.deferred_flushes);
    printf("Defer latency:       %u ms\n", (unsigned int)stats.defer_latency_ms);
    return 0;
}

static int cmd_simple_ioctl(DWORD code, const char *name) {
    HANDLE h = open_ctl_device();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    DWORD returned = 0;
    BOOL ok = DeviceIoControl(h, code, NULL, 0, NULL, 0, &returned, NULL);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);

    if (!ok) {
        fprintf(stderr, "%s failed (err=%lu)\n", name, (unsigned long)err);
        return 1;
    }

    printf("%s OK\n", name);
    return 0;
}

static int cmd_l2_attach(const char *vol_s, const char *mb_s, const char *path_a) {
    PC_L2_ATTACH_REQUEST req;
    memset(&req, 0, sizeof(req));
    req.volume_id = (pc_u32)strtoul(vol_s, NULL, 10);
    req.capacity_mb = (pc_u32)strtoul(mb_s, NULL, 10);

    int wlen = MultiByteToWideChar(CP_ACP, 0, path_a, -1, req.path, (int)PC_MAX_L2_PATH);
    if (wlen <= 0) {
        fprintf(stderr, "Invalid L2 path.\n");
        return 1;
    }
    req.path[PC_MAX_L2_PATH - 1] = L'\0';

    HANDLE h = open_ctl_device();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }
    DWORD returned = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_PC_ATTACH_L2, &req, (DWORD)sizeof(req), NULL, 0, &returned, NULL);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (!ok) {
        fprintf(stderr, "IOCTL_PC_ATTACH_L2 failed (err=%lu)\n", (unsigned long)err);
        return 1;
    }
    printf("IOCTL_PC_ATTACH_L2 OK\n");
    return 0;
}

static int cmd_l2_detach(const char *vol_s) {
    PC_L2_DETACH_REQUEST req;
    memset(&req, 0, sizeof(req));
    if (strcmp(vol_s, "all") == 0) {
        req.volume_id = 0xFFFFFFFFu;
    } else {
        req.volume_id = (pc_u32)strtoul(vol_s, NULL, 10);
    }

    HANDLE h = open_ctl_device();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }
    DWORD returned = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_PC_DETACH_L2, &req, (DWORD)sizeof(req), NULL, 0, &returned, NULL);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (!ok) {
        fprintf(stderr, "IOCTL_PC_DETACH_L2 failed (err=%lu)\n", (unsigned long)err);
        return 1;
    }
    printf("IOCTL_PC_DETACH_L2 OK\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        print_usage(argc > 0 ? argv[0] : "pcctl");
        return (argc < 2) ? 1 : 0;
    }

    if (strcmp(argv[1], "stats") == 0) {
        return cmd_stats();
    }
    if (strcmp(argv[1], "reset") == 0) {
        return cmd_simple_ioctl(IOCTL_PC_RESET_STATS, "IOCTL_PC_RESET_STATS");
    }
    if (strcmp(argv[1], "flush") == 0) {
        return cmd_simple_ioctl(IOCTL_PC_FLUSH_CACHE, "IOCTL_PC_FLUSH_CACHE");
    }
    if (strcmp(argv[1], "flush-dirty") == 0) {
        PC_FLUSH_DIRTY_REQUEST req;
        req.volume_id = 0xFFFFFFFFu;
        req.reserved = 0u;
        if (argc >= 3 && strcmp(argv[2], "all") != 0) {
            req.volume_id = (pc_u32)strtoul(argv[2], NULL, 10);
        }
        HANDLE h = open_ctl_device();
        if (h == INVALID_HANDLE_VALUE) {
            return 1;
        }
        DWORD returned = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_PC_FLUSH_DIRTY, &req, (DWORD)sizeof(req), NULL, 0, &returned, NULL);
        DWORD err = ok ? 0 : GetLastError();
        CloseHandle(h);
        if (!ok) {
            fprintf(stderr, "IOCTL_PC_FLUSH_DIRTY failed (err=%lu)\n", (unsigned long)err);
            return 1;
        }
        printf("IOCTL_PC_FLUSH_DIRTY OK\n");
        return 0;
    }
    if (strcmp(argv[1], "l2-attach") == 0 && argc >= 5) {
        return cmd_l2_attach(argv[2], argv[3], argv[4]);
    }
    if (strcmp(argv[1], "l2-detach") == 0 && argc >= 3) {
        return cmd_l2_detach(argv[2]);
    }

    fprintf(stderr, "Unknown or incomplete command: %s\n", argv[1]);
    print_usage(argv[0]);
    return 1;
}
