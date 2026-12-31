#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <switch.h>
#include "config.h"
#include "nxrtlk_ipc.h"

typedef enum {
    PHASE_IDLE = 0,
    PHASE_PING = 1,
    PHASE_DOWN = 2,
    PHASE_UP   = 3,
    PHASE_DONE = 4
} SpeedPhase;

typedef struct {
    bool     nifm_ok;
    bool     connected;
    bool     is_ethernet;
    u32      wifi_strength;
    u32      ip_addr;
    u32      subnet_mask;
    u32      gateway;
    u32      dns1;
    u32      dns2;
    bool     is_applet_mode;
    u32      hos_major;
    u32      hos_minor;
    u32      hos_micro;
    u32      bsd_tcp_rx_max;
    u32      bsd_tcp_tx_max;
    u32      bsd_sb_eff;
} NetEnvInfo;

typedef struct {
    bool   ok;
    int    sent;
    int    received;
    double min_ms;
    double avg_ms;
    double max_ms;
    double jitter_ms;
} PingResult;

typedef struct {
    bool     ok;
    int      streams_ok;
    int      streams_req;
    double   elapsed_sec;      /* Steady-state measurement window */
    uint64_t app_bytes;        /* Payload bytes during steady window */
    double   app_mbps;         /* Goodput in Megabits/s (10^6) */
    double   app_mBps;         /* Goodput in MB/s (10^6 bytes) */
    /* NX-Realtek L2 delta during the exact steady window */
    bool     l2_valid;
    uint64_t l2_rx_bytes;
    uint64_t l2_tx_bytes;
    uint64_t l2_rx_pkts;
    uint64_t l2_tx_pkts;
    uint64_t l2_rx_drops;
    uint64_t l2_tx_drops;
    double   l2_mbps;          /* Raw Ethernet throughput on target direction */
    double   l2_pps;
    double   overhead_pct;     /* (L2 - App) / App * 100 */
    char     error[96];
} TransferResult;

typedef struct {
    char              target_label[160];
    PingResult        ping;
    TransferResult    down;
    TransferResult    up;
    NxRealtekSnapshot rt_before;
    NxRealtekSnapshot rt_after;
} SpeedTestReport;

/* Live UI progress callback fired ~25 Hz during measurement */
typedef void (*SpeedProgressCb)(int phase, double current_mbps, double l2_mbps,
                                double progress_0_1, bool warming_up,
                                uint64_t drops, void *user);

uint64_t now_ns(void);
void format_ipv4(u32 ip_le, char *out, size_t out_len);

bool net_query_env(NetEnvInfo *out, const SocketInitConfig *sock_cfg);
bool net_test_ping(const char *host, uint16_t port, const char *path, int count,
                   PingResult *out, SpeedProgressCb cb, void *user);
bool net_test_download(const char *host, uint16_t port, const char *path, int streams,
                       uint32_t tcp_buf_kb, double warmup_sec, double measure_sec,
                       TransferResult *out, SpeedProgressCb cb, void *user);
bool net_test_upload(const char *host, uint16_t port, const char *path, int streams,
                     uint32_t tcp_buf_kb, double warmup_sec, double measure_sec,
                     TransferResult *out, SpeedProgressCb cb, void *user);
