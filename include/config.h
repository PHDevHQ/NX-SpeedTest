#pragma once
#include <stdbool.h>
#include <stdint.h>

#define APP_NAME        "NX-SpeedTest"
#define APP_VERSION     "0.1.0"
#define CONFIG_DIR      "sdmc:/switch/nx-speedtest"
#define CONFIG_PATH     CONFIG_DIR "/config.ini"
#define CSV_LOG_PATH    CONFIG_DIR "/results.csv"
#define LATEST_LOG_PATH CONFIG_DIR "/latest.txt"

typedef enum {
    PROFILE_CLOUDFLARE_HTTP = 0,
    PROFILE_LOCAL_LAN       = 1,
    PROFILE_PING_ONLY       = 2,
    PROFILE_COUNT           = 3
} TestProfile;

typedef enum {
    DURATION_FAST   = 0, /* 6s steady (1s warmup + 5s sample) */
    DURATION_FAITH  = 1, /* 12s steady (1.5s warmup + 10.5s sample) */
    DURATION_STRESS = 2, /* 20s steady (2s warmup + 18s sample) */
    DURATION_COUNT  = 3
} TestDurationPreset;

typedef struct {
    char     host[128];
    uint16_t port;
    char     down_path[128];
    char     up_path[128];
    char     ping_path[128];
    /* Local LAN server (tools/lan_speed_server.py) */
    char     lan_host[128];
    uint16_t lan_port;
    /* Runtime parameters */
    int      streams;        /* 1, 2, or 4 parallel TCP streams */
    int      profile;        /* TestProfile */
    int      duration_idx;   /* TestDurationPreset */
    int      ping_count;     /* ICMP-free TCP/HTTP RTT probes */
    uint32_t tcp_buf_kb;     /* SO_RCVBUF / SO_SNDBUF request in KB */
    bool     save_csv;
} AppConfig;

void config_load_defaults(AppConfig *cfg);
void config_load_file(AppConfig *cfg);
const char *config_profile_name(int profile);
const char *config_duration_name(int preset);
double config_warmup_sec(int preset);
double config_measure_sec(int preset);
