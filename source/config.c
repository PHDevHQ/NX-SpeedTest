#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void trim(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

static void write_default_config(const AppConfig *cfg) {
    mkdir("sdmc:/switch", 0777);
    mkdir(CONFIG_DIR, 0777);
    FILE *f = fopen(CONFIG_PATH, "w");
    if (!f) {
        return;
    }
    fprintf(f,
        "; NX-SpeedTest config (FW 22.1.0 / Atmosphere 1.11.1 + NX-Realtek)\n"
        "; Perfil por defecto: 0=Cloudflare HTTP, 1=Servidor LAN, 2=Solo Ping\n"
        "profile=%d\n"
        "streams=%d\n"
        "duration=%d\n"
        "ping_count=%d\n"
        "tcp_buf_kb=%u\n"
        "save_csv=%d\n"
        "\n"
        "; Servidor remoto HTTP (sin TLS para evitar cuello de botella de CPU en Switch)\n"
        "host=%s\n"
        "port=%u\n"
        "down_path=%s\n"
        "up_path=%s\n"
        "ping_path=%s\n"
        "\n"
        "; Servidor LAN local (ejecuta tools/lan_speed_server.py en tu PC)\n"
        "lan_host=%s\n"
        "lan_port=%u\n",
        cfg->profile, cfg->streams, cfg->duration_idx, cfg->ping_count,
        cfg->tcp_buf_kb, cfg->save_csv ? 1 : 0,
        cfg->host, cfg->port, cfg->down_path, cfg->up_path, cfg->ping_path,
        cfg->lan_host, cfg->lan_port);
    fclose(f);
}

void config_load_defaults(AppConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    strncpy(cfg->host, "speed.cloudflare.com", sizeof(cfg->host) - 1);
    cfg->port = 80;
    strncpy(cfg->down_path, "/__down?bytes=200000000", sizeof(cfg->down_path) - 1);
    strncpy(cfg->up_path, "/__up", sizeof(cfg->up_path) - 1);
    strncpy(cfg->ping_path, "/__down?bytes=0", sizeof(cfg->ping_path) - 1);

    strncpy(cfg->lan_host, "192.168.1.100", sizeof(cfg->lan_host) - 1);
    cfg->lan_port = 8088;

    cfg->streams = 4;
    cfg->profile = PROFILE_CLOUDFLARE_HTTP;
    cfg->duration_idx = DURATION_FAITH;
    cfg->ping_count = 10;
    cfg->tcp_buf_kb = 256;
    cfg->save_csv = true;
}

void config_load_file(AppConfig *cfg) {
    config_load_defaults(cfg);
    FILE *f = fopen(CONFIG_PATH, "r");
    if (!f) {
        write_default_config(cfg);
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        trim(line);
        if (line[0] == '\0' || line[0] == ';' || line[0] == '#' || line[0] == '[') {
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim(key);
        trim(val);

        if (strcmp(key, "profile") == 0) {
            int v = atoi(val);
            if (v >= 0 && v < PROFILE_COUNT) cfg->profile = v;
        } else if (strcmp(key, "streams") == 0) {
            int v = atoi(val);
            if (v == 1 || v == 2 || v == 4) cfg->streams = v;
        } else if (strcmp(key, "duration") == 0) {
            int v = atoi(val);
            if (v >= 0 && v < DURATION_COUNT) cfg->duration_idx = v;
        } else if (strcmp(key, "ping_count") == 0) {
            int v = atoi(val);
            if (v >= 3 && v <= 50) cfg->ping_count = v;
        } else if (strcmp(key, "tcp_buf_kb") == 0) {
            unsigned v = (unsigned)strtoul(val, NULL, 10);
            if (v >= 32 && v <= 512) cfg->tcp_buf_kb = v;
        } else if (strcmp(key, "save_csv") == 0) {
            cfg->save_csv = (atoi(val) != 0);
        } else if (strcmp(key, "host") == 0 && val[0] != '\0') {
            strncpy(cfg->host, val, sizeof(cfg->host) - 1);
            cfg->host[sizeof(cfg->host) - 1] = '\0';
        } else if (strcmp(key, "port") == 0) {
            int v = atoi(val);
            if (v > 0 && v < 65536) cfg->port = (uint16_t)v;
        } else if (strcmp(key, "down_path") == 0 && val[0] == '/') {
            strncpy(cfg->down_path, val, sizeof(cfg->down_path) - 1);
            cfg->down_path[sizeof(cfg->down_path) - 1] = '\0';
        } else if (strcmp(key, "up_path") == 0 && val[0] == '/') {
            strncpy(cfg->up_path, val, sizeof(cfg->up_path) - 1);
            cfg->up_path[sizeof(cfg->up_path) - 1] = '\0';
        } else if (strcmp(key, "ping_path") == 0 && val[0] == '/') {
            strncpy(cfg->ping_path, val, sizeof(cfg->ping_path) - 1);
            cfg->ping_path[sizeof(cfg->ping_path) - 1] = '\0';
        } else if (strcmp(key, "lan_host") == 0 && val[0] != '\0') {
            strncpy(cfg->lan_host, val, sizeof(cfg->lan_host) - 1);
            cfg->lan_host[sizeof(cfg->lan_host) - 1] = '\0';
        } else if (strcmp(key, "lan_port") == 0) {
            int v = atoi(val);
            if (v > 0 && v < 65536) cfg->lan_port = (uint16_t)v;
        }
    }
    fclose(f);
}

const char *config_profile_name(int profile) {
    switch (profile) {
        case PROFILE_CLOUDFLARE_HTTP: return "Cloudflare HTTP";
        case PROFILE_LOCAL_LAN:       return "Servidor LAN";
        case PROFILE_PING_ONLY:       return "Solo Ping/RTT";
        default:                      return "?";
    }
}

const char *config_duration_name(int preset) {
    switch (preset) {
        case DURATION_FAST:   return "Rapido (6s)";
        case DURATION_FAITH:  return "Fiel (12s)";
        case DURATION_STRESS: return "Estres (20s)";
        default:              return "?";
    }
}

double config_warmup_sec(int preset) {
    switch (preset) {
        case DURATION_FAST:   return 1.0;
        case DURATION_FAITH:  return 1.5;
        case DURATION_STRESS: return 2.0;
        default:              return 1.5;
    }
}

double config_measure_sec(int preset) {
    switch (preset) {
        case DURATION_FAST:   return 5.0;
        case DURATION_FAITH:  return 10.5;
        case DURATION_STRESS: return 18.0;
        default:              return 10.5;
    }
}
