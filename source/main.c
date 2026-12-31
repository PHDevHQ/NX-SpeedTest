#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <switch.h>

#include "config.h"
#include "nxrtlk_ipc.h"
#include "speedtest.h"
#include "ui_gfx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* High-throughput bsd:u socket config for FW 22.1.0 / Atmosphere 1.11.1 */
static const SocketInitConfig g_sock_cfg = {
    .tcp_tx_buf_size     = 0x20000, /* 128 KB initial */
    .tcp_rx_buf_size     = 0x20000, /* 128 KB initial */
    .tcp_tx_buf_max_size = 0x80000, /* 512 KB max autotune */
    .tcp_rx_buf_max_size = 0x80000, /* 512 KB max autotune */
    .udp_tx_buf_size     = 0x8000,  /* 32 KB */
    .udp_rx_buf_size     = 0x10000, /* 64 KB */
    .sb_efficiency       = 8,       /* Max standard buffer multiplier */
    .num_bsd_sessions    = 4,       /* Parallel TCP streams */
    .bsd_service_type    = BsdServiceType_User,
};

typedef enum {
    VIEW_MAIN     = 0,
    VIEW_RESULTS  = 1,
    VIEW_SETTINGS = 2
} UiView;

typedef struct {
    Framebuffer       fb;
    AppConfig         cfg;
    NetEnvInfo        env;
    NxRealtekSnapshot rt;
    SpeedTestReport   last_rep;
    bool              has_report;
    UiView            view;
    int               phase;         /* SpeedPhase */
    double            live_mbps;
    double            smooth_mbps;
    double            live_l2_mbps;
    double            live_progress;
    bool              warming_up;
    uint64_t          live_drops;
    double            anim_time;
    bool              quit_requested;
    /* Touch edge-trigger */
    bool              touch_prev;
    /* Recent CSV rows for Results modal */
    char              history[8][128];
    int               history_count;
} AppState;

/* Button hit regions (1280x720) */
static inline bool hit_circle(int tx, int ty, int cx, int cy, int r) {
    int dx = tx - cx, dy = ty - cy;
    return (dx * dx + dy * dy) <= (r * r);
}
static inline bool hit_rect(int tx, int ty, int x, int y, int w, int h) {
    return tx >= x && tx <= x + w && ty >= y && ty <= y + h;
}

/* Gauge non-linear scale: spreads 0..100 Mbps cleanly (Switch AX88772 caps ~94 Mbps) */
static float mbps_to_norm(double mbps) {
    if (mbps <= 0.0) return 0.0f;
    static const double ticks[] = { 0, 5, 10, 25, 50, 75, 100, 150 };
    const int n = 7;
    if (mbps >= ticks[n]) return 1.0f;
    for (int i = 0; i < n; i++) {
        if (mbps <= ticks[i + 1]) {
            double frac = (mbps - ticks[i]) / (ticks[i + 1] - ticks[i]);
            return (float)((i + frac) / (double)n);
        }
    }
    return 1.0f;
}

static void load_history(AppState *app) {
    app->history_count = 0;
    FILE *f = fopen(CSV_LOG_PATH, "r");
    if (!f) return;

    char lines[64][128];
    int total = 0;
    char buf[256];
    /* Skip header */
    if (!fgets(buf, sizeof(buf), f)) {
        fclose(f);
        return;
    }
    while (fgets(buf, sizeof(buf), f)) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
        if (len == 0) continue;
        strncpy(lines[total % 64], buf, 127);
        lines[total % 64][127] = '\0';
        total++;
    }
    fclose(f);

    int show = (total < 8) ? total : 8;
    for (int i = 0; i < show; i++) {
        int idx = (total - 1 - i) % 64;
        strncpy(app->history[i], lines[idx], 127);
        app->history[i][127] = '\0';
    }
    app->history_count = show;
}

static void save_report_to_sd(const AppConfig *cfg, const NetEnvInfo *env,
                              const SpeedTestReport *rep) {
    mkdir("sdmc:/switch", 0777);
    mkdir(CONFIG_DIR, 0777);

    time_t t = time(NULL);
    struct tm *tm_info = localtime(&t);
    char ts[32] = "0000-00-00 00:00";
    if (tm_info) {
        snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d",
                 tm_info->tm_year + 1900, tm_info->tm_mon + 1, tm_info->tm_mday,
                 tm_info->tm_hour, tm_info->tm_min);
    }

    if (cfg->save_csv) {
        FILE *chk = fopen(CSV_LOG_PATH, "r");
        bool exists = (chk != NULL);
        if (chk) fclose(chk);

        FILE *csv = fopen(CSV_LOG_PATH, "a");
        if (csv) {
            if (!exists) {
                fprintf(csv,
                    "timestamp,hos,profile,streams,duration_s,conn,applet,nxrtlk,mem_mode,"
                    "ping_avg_ms,jitter_ms,down_app_mbps,down_l2_mbps,down_drops,down_ovh_pct,"
                    "up_app_mbps,up_l2_mbps,up_drops,up_ovh_pct\n");
            }
            fprintf(csv,
                "%s,%u.%u.%u,%s,%d,%.1f,%s,%d,%d,%u,"
                "%.2f,%.2f,%.2f,%.2f,%llu,%.2f,"
                "%.2f,%.2f,%llu,%.2f\n",
                ts, env->hos_major, env->hos_minor, env->hos_micro,
                config_profile_name(cfg->profile), cfg->streams,
                config_measure_sec(cfg->duration_idx),
                env->is_ethernet ? "ETH" : "WIFI",
                env->is_applet_mode ? 1 : 0,
                rep->rt_after.available ? 1 : 0,
                rep->rt_after.available ? (unsigned)rep->rt_after.status.memory_mode : 0U,
                rep->ping.avg_ms, rep->ping.jitter_ms,
                rep->down.app_mbps, rep->down.l2_mbps,
                (unsigned long long)rep->down.l2_rx_drops, rep->down.overhead_pct,
                rep->up.app_mbps, rep->up.l2_mbps,
                (unsigned long long)rep->up.l2_tx_drops, rep->up.overhead_pct);
            fclose(csv);
        }
    }

    FILE *txt = fopen(LATEST_LOG_PATH, "w");
    if (txt) {
        fprintf(txt,
            "NX-SpeedTest v0.3.0 | %s\n"
            "Horizon OS: %u.%u.%u | Modo: %s | Enlace: %s\n"
            "Objetivo: %s | Streams: %d | Ventana: %.1fs\n"
            "Ping: %.2f ms avg (min %.2f / max %.2f / jitter %.2f ms)\n"
            "Download App: %.2f Mbps (%.2f MB/s) | L2 NX-Realtek: %.2f Mbps | drops=%llu | ovh=%.1f%%\n"
            "Upload   App: %.2f Mbps (%.2f MB/s) | L2 NX-Realtek: %.2f Mbps | drops=%llu | ovh=%.1f%%\n",
            ts, env->hos_major, env->hos_minor, env->hos_micro,
            env->is_applet_mode ? "APPLET" : "TITLE_OVERRIDE",
            env->is_ethernet ? "Ethernet" : "Wi-Fi",
            rep->target_label, cfg->streams,
            config_measure_sec(cfg->duration_idx),
            rep->ping.avg_ms, rep->ping.min_ms, rep->ping.max_ms, rep->ping.jitter_ms,
            rep->down.app_mbps, rep->down.app_mBps, rep->down.l2_mbps,
            (unsigned long long)rep->down.l2_rx_drops, rep->down.overhead_pct,
            rep->up.app_mbps, rep->up.app_mBps, rep->up.l2_mbps,
            (unsigned long long)rep->up.l2_tx_drops, rep->up.overhead_pct);
        fclose(txt);
    }
}

/* ========================================================================= */
/* Drawing                                                                   */
/* ========================================================================= */

static void draw_top_bar(const AppState *app) {
    /* Subtle Switch 2 Joy-Con dual-accent hairline along very top */
    gfx_fill_rect_hgrad(0, 0, UI_WIDTH, 3, COL_SW2_CYAN, COL_SW2_CORAL);

    /* Left: original NX-SpeedTest brand mark */
    gfx_icon_brand_mark(54.0f, 40.0f, 14.0f);
    gfx_draw_text(&font_md, 78, 28, "NX-SPEEDTEST", COL_TEXT_PRI, 255);

    /* Center: RESULTADOS / AJUSTES pills */
    uint32_t res_col = (app->view == VIEW_RESULTS) ? COL_SW2_CYAN : COL_TEXT_SEC;
    gfx_fill_round_rect(470, 22, 152, 36, 18, COL_SURFACE, 255);
    gfx_stroke_round_rect(470, 22, 152, 36, 18, 1.2f, (app->view == VIEW_RESULTS) ? COL_SW2_CYAN : COL_BORDER_SOFT, 255);
    gfx_icon_check(492.0f, 40.0f, res_col);
    gfx_draw_text(&font_sm, 508, 31, "RESULTADOS", res_col, 255);

    uint32_t set_col = (app->view == VIEW_SETTINGS) ? COL_SW2_CYAN : COL_TEXT_SEC;
    gfx_fill_round_rect(634, 22, 126, 36, 18, COL_SURFACE, 255);
    gfx_stroke_round_rect(634, 22, 126, 36, 18, 1.2f, (app->view == VIEW_SETTINGS) ? COL_SW2_CYAN : COL_BORDER_SOFT, 255);
    gfx_icon_sliders(656.0f, 40.0f, set_col);
    gfx_draw_text(&font_sm, 674, 31, "AJUSTES", set_col, 255);

    /* Right: NX-Realtek live status pill */
    bool rt_up = app->rt.available && app->rt.status.link_state == 2;
    uint32_t dot_col = rt_up
        ? ((app->rt.status.memory_mode == 1) ? COL_GREEN : COL_AMBER)
        : COL_TEXT_DIM;
    const char *rt_lbl = app->rt.available
        ? (rt_up ? "NX-REALTEK UP" : "NX-REALTEK IDLE")
        : "MODO BSD";

    gfx_fill_round_rect(1042, 22, 206, 36, 18, COL_SURFACE, 255);
    gfx_stroke_round_rect(1042, 22, 206, 36, 18, 1.5f, rt_up ? COL_BORDER : COL_BORDER_SOFT, 255);
    gfx_fill_circle(1066, 40, 5.0f, dot_col, 255);
    gfx_draw_text(&font_sm, 1080, 31, rt_lbl, COL_TEXT_PRI, 255);

    /* Thin separator */
    gfx_fill_rect(0, 74, UI_WIDTH, 1, COL_BORDER_SOFT, 255);

    /* Subtle Applet warning pill if opened from Album */
    if (app->env.is_applet_mode) {
        gfx_fill_round_rect(438, 86, 404, 28, 14, RGB(34, 26, 8), 255);
        gfx_stroke_round_rect(438, 86, 404, 28, 14, 1.2f, COL_AMBER, 180);
        gfx_draw_text_center(&font_sm, 640, 91, "Modo Applet - usa R + juego para maxima precision", COL_AMBER, 255);
    }
}

static void draw_start_circle(const AppState *app, const char *label, bool compact) {
    float cx = 640.0f;
    float cy = compact ? 314.0f : 292.0f;
    float r  = compact ? 92.0f  : 105.0f;
    float pulse = 0.5f + 0.5f * sinf((float)app->anim_time * 2.6f);

    gfx_stroke_ring(cx, cy, r + 9.0f, r + 21.0f + pulse * 8.0f, COL_SW2_CYAN, (uint8_t)(22 + pulse * 24));
    gfx_stroke_ring(cx, cy, r + 1.0f, r + 5.5f, COL_SW2_CYAN, 240);
    gfx_fill_circle(cx, cy, r, COL_OLED_BLACK, 255);
    gfx_stroke_arc_grad(cx, cy, r + 1.0f, r + 5.5f, 35.0f, 95.0f, COL_SW2_CYAN, COL_SW2_CORAL, 225);

    if (compact) {
        gfx_draw_text_center(&font_md, (int)cx, (int)cy - 13, label, COL_TEXT_PRI, 255);
    } else {
        gfx_draw_text_center(&font_lg, (int)cx, (int)cy - 28, label, COL_TEXT_PRI, 255);
    }
}

static void draw_gauge(const AppState *app) {
    float cx = 640.0f, cy = 304.0f;
    float r_in = 132.0f, r_out = 152.0f;
    float start_deg = 135.0f;
    float sweep_deg = 270.0f;

    uint32_t c0 = (app->phase == PHASE_UP) ? COL_SW2_CORAL : COL_SW2_CYAN;
    uint32_t c1 = (app->phase == PHASE_UP) ? COL_SW2_CORAL_HI : COL_SW2_CYAN_HI;
    if (app->phase == PHASE_PING) {
        c0 = COL_GREEN;
        c1 = COL_SW2_CYAN;
    }

    /* Background track */
    gfx_stroke_arc_grad(cx, cy, r_in, r_out, start_deg, start_deg + sweep_deg,
                        RGB(24, 26, 36), RGB(24, 26, 36), 255);

    /* Active swept value arc */
    float norm = (app->phase == PHASE_PING)
        ? (float)app->live_progress
        : mbps_to_norm(app->smooth_mbps);
    if (norm < 0.01f) norm = 0.01f;
    if (norm > 1.0f)  norm = 1.0f;
    gfx_stroke_arc_grad(cx, cy, r_in, r_out, start_deg, start_deg + sweep_deg * norm, c0, c1, 255);

    /* Scale tick marks & labels */
    static const char *tick_lbls[] = { "0", "5", "10", "25", "50", "75", "100", "150" };
    for (int i = 0; i <= 7; i++) {
        float t = (float)i / 7.0f;
        float ang = (start_deg + sweep_deg * t) * ((float)M_PI / 180.0f);
        float tx0 = cx + cosf(ang) * (r_in - 12.0f);
        float ty0 = cy + sinf(ang) * (r_in - 12.0f);
        float tx1 = cx + cosf(ang) * (r_in - 4.0f);
        float ty1 = cy + sinf(ang) * (r_in - 4.0f);
        gfx_draw_line(tx0, ty0, tx1, ty1, 2.0f, COL_TEXT_DIM, 255);

        float lx = cx + cosf(ang) * (r_in - 32.0f);
        float ly = cy + sinf(ang) * (r_in - 32.0f) - 9.0f;
        gfx_draw_text_center(&font_sm, (int)lx, (int)ly, tick_lbls[i], COL_TEXT_SEC, 255);
    }

    /* Sleek needle */
    float nang = (start_deg + sweep_deg * norm) * ((float)M_PI / 180.0f);
    gfx_draw_line(cx + cosf(nang) * 76.0f, cy + sinf(nang) * 76.0f,
                  cx + cosf(nang) * (r_out + 4.0f), cy + sinf(nang) * (r_out + 4.0f),
                  3.5f, COL_TEXT_PRI, 255);

    /* Center live readout */
    const char *phase_txt = (app->phase == PHASE_PING) ? "LATENCIA RTT"
                          : (app->phase == PHASE_DOWN ? "DESCARGA" : "SUBIDA");
    gfx_draw_text_center(&font_sm, (int)cx, (int)cy - 54,
                         app->warming_up ? "ESTABILIZANDO..." : phase_txt, c1, 255);

    char num[32];
    if (app->phase == PHASE_PING) {
        snprintf(num, sizeof(num), "%.1f", app->smooth_mbps);
        gfx_draw_text_center(&font_lg, (int)cx, (int)cy - 24, num, COL_TEXT_PRI, 255);
        gfx_draw_text_center(&font_sm, (int)cx, (int)cy + 34, "ms", COL_TEXT_SEC, 255);
    } else {
        snprintf(num, sizeof(num), "%.1f", app->smooth_mbps);
        gfx_draw_text_center(&font_lg, (int)cx, (int)cy - 24, num, COL_TEXT_PRI, 255);
        gfx_draw_text_center(&font_sm, (int)cx, (int)cy + 34, "Mbps", COL_TEXT_SEC, 255);

        if (app->live_l2_mbps > 0.1) {
            char l2[64];
            snprintf(l2, sizeof(l2), "L2 NX-Realtek: %.1f Mbps  |  drops %llu",
                     app->live_l2_mbps, (unsigned long long)app->live_drops);
            gfx_draw_text_center(&font_sm, (int)cx, (int)cy + 168, l2, COL_TEXT_SEC, 255);
        }
    }

    /* Progress bar at bottom of gauge */
    float bx = 490.0f, by = 456.0f, bw = 300.0f;
    gfx_fill_round_rect(bx, by, bw, 4.0f, 2.0f, RGB(28, 30, 40), 255);
    gfx_fill_round_rect(bx, by, bw * (float)app->live_progress, 4.0f, 2.0f, c0, 255);
}

static void draw_kpi_strip(const AppState *app) {
    if (!app->has_report) return;
    const SpeedTestReport *r = &app->last_rep;

    /* Clean OLED KPI strip at y=106..168 */
    gfx_fill_round_rect(160, 92, 960, 76, 18, COL_SURFACE, 255);
    gfx_stroke_round_rect(160, 92, 960, 76, 18, 1.4f, COL_BORDER, 255);

    char b_ping[24], b_jit[24], b_down[24], b_up[24];
    snprintf(b_ping, sizeof(b_ping), "%.1f ms", r->ping.avg_ms);
    snprintf(b_jit,  sizeof(b_jit),  "%.1f ms", r->ping.jitter_ms);
    snprintf(b_down, sizeof(b_down), "%.2f", r->down.app_mbps);
    snprintf(b_up,   sizeof(b_up),   "%.2f", r->up.app_mbps);

    gfx_draw_text_center(&font_sm, 290, 108, "PING", COL_TEXT_SEC, 255);
    gfx_draw_text_center(&font_md, 290, 130, r->ping.ok ? b_ping : "--", COL_GREEN, 255);

    gfx_draw_text_center(&font_sm, 500, 108, "JITTER", COL_TEXT_SEC, 255);
    gfx_draw_text_center(&font_md, 500, 130, r->ping.ok ? b_jit : "--", COL_TEXT_PRI, 255);

    gfx_draw_text_center(&font_sm, 740, 108, "DESCARGA (Mbps)", COL_SW2_CYAN, 255);
    gfx_draw_text_center(&font_md, 740, 130, r->down.ok ? b_down : (r->down.error[0] ? r->down.error : "--"), r->down.ok ? COL_TEXT_PRI : COL_AMBER, 255);

    gfx_draw_text_center(&font_sm, 980, 108, "SUBIDA (Mbps)", COL_SW2_CORAL, 255);
    gfx_draw_text_center(&font_md, 980, 130, r->up.ok ? b_up : (r->up.error[0] ? r->up.error : "--"), r->up.ok ? COL_TEXT_PRI : COL_AMBER, 255);

    /* Subtle L2 NX-Realtek fidelity summary right below center button */
    if (r->down.l2_valid || r->up.l2_valid) {
        char l2line[160];
        snprintf(l2line, sizeof(l2line),
                 "L2 NX-Realtek  |  Down %.1f Mbps (drops %llu, ovh %.1f%%)  |  Up %.1f Mbps (drops %llu)  |  mem=%s",
                 r->down.l2_mbps, (unsigned long long)r->down.l2_rx_drops, r->down.overhead_pct,
                 r->up.l2_mbps, (unsigned long long)r->up.l2_tx_drops,
                 nxrtlk_mem_mode_str(r->rt_after.status.memory_mode));
        gfx_draw_text_center(&font_sm, 640, 444, l2line, COL_TEXT_SEC, 255);
    }
}

static void draw_bottom_dock(const AppState *app) {
    char ip[24];
    format_ipv4(app->env.ip_addr, ip, sizeof(ip));

    /* Left: Connection & IP (mirrors screenshot's clean bottom layout) */
    const char *conn_title = app->env.is_ethernet
        ? (app->rt.available ? "Ethernet RTL8152B" : "Ethernet")
        : "Wi-Fi";
    gfx_draw_text_right(&font_md, 578, 502, conn_title, COL_TEXT_PRI, 255);
    gfx_draw_text_right(&font_sm, 578, 530, app->env.connected ? ip : "Sin conexion", COL_TEXT_SEC, 255);
    gfx_icon_nic(610.0f, 526.0f, app->env.is_ethernet ? COL_SW2_CYAN : COL_TEXT_SEC);

    /* Right: Server target */
    bool is_lan = (app->cfg.profile == PROFILE_LOCAL_LAN);
    const char *srv_title = (app->cfg.profile == PROFILE_PING_ONLY) ? "Solo Ping / RTT"
                          : (is_lan ? "Servidor LAN Local" : "Tele2 HTTP (puerto 80)");
    char srv_sub[160];
    snprintf(srv_sub, sizeof(srv_sub), "%s:%u",
             is_lan ? app->cfg.lan_host : app->cfg.host,
             (unsigned)(is_lan ? app->cfg.lan_port : app->cfg.port));

    gfx_icon_server(670.0f, 526.0f, COL_TEXT_PRI);
    gfx_draw_text(&font_md, 702, 502, srv_title, COL_TEXT_PRI, 255);
    gfx_draw_text(&font_sm, 702, 530, srv_sub, COL_TEXT_SEC, 255);
    gfx_draw_text(&font_sm, 702, 554, "Cambiar servidor [Y]", COL_SW2_CYAN, 255);

    /* Connections toggle (Multiple / Single) */
    gfx_draw_text_center(&font_sm, 640, 594, "Conexiones", COL_TEXT_SEC, 255);

    bool is_multi = (app->cfg.streams > 1);
    char multi_lbl[24];
    snprintf(multi_lbl, sizeof(multi_lbl), "Multiple (%d)", app->cfg.streams > 1 ? app->cfg.streams : 4);
    gfx_draw_text_right(&font_md, 606, 622, multi_lbl, is_multi ? COL_SW2_CYAN : COL_TEXT_DIM, 255);
    gfx_icon_streams(640.0f, 634.0f, is_multi, COL_TEXT_PRI);
    gfx_draw_text(&font_md, 674, 622, "Unico", !is_multi ? COL_SW2_CORAL : COL_TEXT_DIM, 255);

    /* Compact key hints footer */
    gfx_draw_text_center(&font_sm, 640, 682,
                         "[A] Inicio   [X] Streams (1/2/4)   [Y] Servidor   [L] Duracion   [R] Refrescar   [+] Salir",
                         COL_TEXT_DIM, 255);
}

static void draw_results_modal(const AppState *app) {
    gfx_fill_round_rect(110, 108, 1060, 512, 22, COL_SURFACE, 255);
    gfx_stroke_round_rect(110, 108, 1060, 512, 22, 1.5f, COL_BORDER, 255);

    gfx_draw_text(&font_md, 152, 134, "HISTORIAL DE PRUEBAS (results.csv)", COL_TEXT_PRI, 255);
    gfx_draw_text_right(&font_sm, 1126, 138, "[B] Cerrar", COL_SW2_CYAN, 255);
    gfx_fill_rect(144, 174, 992, 1, COL_BORDER_SOFT, 255);

    if (app->history_count == 0) {
        gfx_draw_text_center(&font_md, 640, 340, "Aun no hay pruebas guardadas.", COL_TEXT_SEC, 255);
        return;
    }

    int y = 200;
    for (int i = 0; i < app->history_count; i++) {
        gfx_draw_text(&font_sm, 152, y, app->history[i], (i == 0) ? COL_SW2_CYAN_HI : COL_TEXT_SEC, 255);
        y += 42;
    }
}

static void draw_settings_modal(const AppState *app) {
    gfx_fill_round_rect(220, 128, 840, 468, 22, COL_SURFACE, 255);
    gfx_stroke_round_rect(220, 128, 840, 468, 22, 1.5f, COL_BORDER, 255);

    gfx_draw_text(&font_md, 264, 156, "AJUSTES Y DIAGNOSTICO", COL_TEXT_PRI, 255);
    gfx_draw_text_right(&font_sm, 1016, 160, "[B] Cerrar", COL_SW2_CYAN, 255);
    gfx_fill_rect(256, 196, 768, 1, COL_BORDER_SOFT, 255);

    char line[160];
    snprintf(line, sizeof(line), "Horizon OS: %u.%u.%u   |   Modo: %s",
             app->env.hos_major, app->env.hos_minor, app->env.hos_micro,
             app->env.is_applet_mode ? "APPLET (usar R + juego)" : "TITLE OVERRIDE");
    gfx_draw_text(&font_md, 268, 226, line, COL_TEXT_PRI, 255);

    snprintf(line, sizeof(line), "BSD Buffers: RX max %u KB  |  TX max %u KB  |  sb_eff=%u  |  SO=%u KB",
             app->env.bsd_tcp_rx_max / 1024U, app->env.bsd_tcp_tx_max / 1024U,
             app->env.bsd_sb_eff, app->cfg.tcp_buf_kb);
    gfx_draw_text(&font_sm, 268, 274, line, COL_TEXT_SEC, 255);

    snprintf(line, sizeof(line), "Duracion activa [L]: %s   |   Streams [X]: %d   |   Perfil [Y]: %s",
             config_duration_name(app->cfg.duration_idx), app->cfg.streams,
             config_profile_name(app->cfg.profile));
    gfx_draw_text(&font_sm, 268, 314, line, COL_SW2_CYAN, 255);

    if (app->rt.available) {
        const NxRealtekStatus *s = &app->rt.status;
        snprintf(line, sizeof(line), "NX-Realtek v%u.%u.%u (%s)  |  %04X:%04X -> %04X:%04X  |  mem=%s",
                 (unsigned)((s->module_version >> 16) & 0xFF),
                 (unsigned)((s->module_version >> 8) & 0xFF),
                 (unsigned)(s->module_version & 0xFF),
                 nxrtlk_proto_str(s->link_protocol),
                 s->phone_vid, s->phone_pid, s->emu_vid, s->emu_pid,
                 nxrtlk_mem_mode_str(s->memory_mode));
        gfx_draw_text(&font_sm, 268, 368, line, COL_GREEN, 255);

        snprintf(line, sizeof(line), "MAC %02X:%02X:%02X:%02X:%02X:%02X  |  err=0x%X  |  RX drops=%llu  TX drops=%llu",
                 s->mac[0], s->mac[1], s->mac[2], s->mac[3], s->mac[4], s->mac[5],
                 s->last_error, (unsigned long long)s->rx_dropped, (unsigned long long)s->tx_dropped);
        gfx_draw_text(&font_sm, 268, 404, line, COL_TEXT_SEC, 255);
    } else {
        gfx_draw_text(&font_sm, 268, 368, "NX-Realtek: no detectado (servicio 'nxrtlk' ausente).", COL_AMBER, 255);
    }

    gfx_draw_text(&font_sm, 268, 466, "Techo fisico del driver virtual ASIX AX88772: ~94 Mbps (100BASE-TX).", COL_TEXT_DIM, 255);
    gfx_draw_text(&font_sm, 268, 498, "Config editable en: sdmc:/switch/nx-speedtest/config.ini", COL_TEXT_DIM, 255);
}

static void render_frame(AppState *app) {
    u32 stride = 0;
    u32 *fb_ptr = (u32 *)framebufferBegin(&app->fb, &stride);
    gfx_init_surface(fb_ptr, stride / 4U);

    /* Solid pure OLED black canvas */
    gfx_clear(COL_OLED_BLACK);

    draw_top_bar(app);

    if (app->view == VIEW_RESULTS) {
        draw_results_modal(app);
    } else if (app->view == VIEW_SETTINGS) {
        draw_settings_modal(app);
    } else {
        if (app->phase == PHASE_PING || app->phase == PHASE_DOWN || app->phase == PHASE_UP) {
            draw_gauge(app);
        } else if (app->phase == PHASE_DONE && app->has_report) {
            draw_kpi_strip(app);
            draw_start_circle(app, "REPETIR", true);
        } else {
            draw_start_circle(app, "INICIO", false);
        }
        draw_bottom_dock(app);
    }

    framebufferEnd(&app->fb);
}

static void on_speed_progress(int phase, double current_mbps, double l2_mbps,
                              double progress_0_1, bool warming_up,
                              uint64_t drops, void *user) {
    AppState *app = (AppState *)user;
    app->phase = phase;
    app->live_mbps = current_mbps;
    app->smooth_mbps = app->smooth_mbps * 0.65 + current_mbps * 0.35;
    app->live_l2_mbps = l2_mbps;
    app->live_progress = progress_0_1;
    app->warming_up = warming_up;
    app->live_drops = drops;
    app->anim_time += 0.04;
    render_frame(app);
}

static void run_full_test(AppState *app) {
    net_query_env(&app->env, &g_sock_cfg);
    nxrtlk_poll(&app->rt);
    if (!app->env.connected) {
        return;
    }

    const char *host = (app->cfg.profile == PROFILE_LOCAL_LAN) ? app->cfg.lan_host : app->cfg.host;
    uint16_t port    = (app->cfg.profile == PROFILE_LOCAL_LAN) ? app->cfg.lan_port : app->cfg.port;
    const char *dp   = (app->cfg.profile == PROFILE_LOCAL_LAN) ? "/down" : app->cfg.down_path;
    const char *up   = (app->cfg.profile == PROFILE_LOCAL_LAN) ? "/up"   : app->cfg.up_path;
    const char *pp   = (app->cfg.profile == PROFILE_LOCAL_LAN) ? "/ping" : app->cfg.ping_path;

    SpeedTestReport rep;
    memset(&rep, 0, sizeof(rep));
    snprintf(rep.target_label, sizeof(rep.target_label), "%s:%u", host, (unsigned)port);
    rep.rt_before = app->rt;

    double warmup_s  = config_warmup_sec(app->cfg.duration_idx);
    double measure_s = config_measure_sec(app->cfg.duration_idx);

    app->view = VIEW_MAIN;
    app->smooth_mbps = 0.0;
    app->live_l2_mbps = 0.0;
    app->live_drops = 0;
    app->phase = PHASE_PING;
    render_frame(app);
    net_test_ping(host, port, pp, app->cfg.ping_count, &rep.ping, on_speed_progress, app);

    if (app->cfg.profile != PROFILE_PING_ONLY) {
        app->smooth_mbps = 0.0;
        app->live_l2_mbps = 0.0;
        app->live_drops = 0;
        app->phase = PHASE_DOWN;
        render_frame(app);
        net_test_download(host, port, dp, app->cfg.streams, app->cfg.tcp_buf_kb,
                          warmup_s, measure_s, &rep.down, on_speed_progress, app);

        app->smooth_mbps = 0.0;
        app->live_l2_mbps = 0.0;
        app->live_drops = 0;
        app->phase = PHASE_UP;
        render_frame(app);
        net_test_upload(host, port, up, app->cfg.streams, app->cfg.tcp_buf_kb,
                        warmup_s, measure_s, &rep.up, on_speed_progress, app);
    }

    nxrtlk_poll(&rep.rt_after);
    app->rt = rep.rt_after;
    app->last_rep = rep;
    app->has_report = true;
    app->phase = PHASE_DONE;

    save_report_to_sd(&app->cfg, &app->env, &rep);
    load_history(app);
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    NWindow *win = nwindowGetDefault();
    static AppState app;
    memset(&app, 0, sizeof(app));

    framebufferCreate(&app.fb, win, UI_WIDTH, UI_HEIGHT, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&app.fb);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();

    config_load_file(&app.cfg);
    load_history(&app);

    Result sock_rc = socketInitialize(&g_sock_cfg);
    if (R_FAILED(sock_rc)) {
        framebufferClose(&app.fb);
        return 1;
    }

    net_query_env(&app.env, &g_sock_cfg);
    nxrtlk_poll(&app.rt);

    uint64_t t_prev = now_ns();

    while (appletMainLoop() && !app.quit_requested) {
        uint64_t t_cur = now_ns();
        app.anim_time += (double)(t_cur - t_prev) / 1e9;
        t_prev = t_cur;

        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);

        if (kDown & HidNpadButton_Plus) break;

        if (app.view != VIEW_MAIN) {
            if (kDown & (HidNpadButton_B | HidNpadButton_A)) {
                app.view = VIEW_MAIN;
            }
        } else {
            if (kDown & HidNpadButton_A) {
                run_full_test(&app);
            }
            if (kDown & HidNpadButton_X) {
                app.cfg.streams = (app.cfg.streams == 1) ? 2 : (app.cfg.streams == 2 ? 4 : 1);
            }
            if (kDown & HidNpadButton_Y) {
                app.cfg.profile = (app.cfg.profile + 1) % PROFILE_COUNT;
            }
            if (kDown & HidNpadButton_L) {
                app.cfg.duration_idx = (app.cfg.duration_idx + 1) % DURATION_COUNT;
            }
            if (kDown & HidNpadButton_R) {
                net_query_env(&app.env, &g_sock_cfg);
                nxrtlk_poll(&app.rt);
            }
            if (kDown & HidNpadButton_Minus) {
                load_history(&app);
                app.view = VIEW_RESULTS;
            }
        }

        /* Touchscreen tap detection */
        HidTouchScreenState ts = {0};
        if (hidGetTouchScreenStates(&ts, 1) > 0 && ts.count > 0) {
            if (!app.touch_prev) {
                int tx = (int)ts.touches[0].x;
                int ty = (int)ts.touches[0].y;
                if (app.view != VIEW_MAIN) {
                    app.view = VIEW_MAIN;
                } else if (hit_rect(tx, ty, 470, 14, 155, 52)) {
                    load_history(&app);
                    app.view = VIEW_RESULTS;
                } else if (hit_rect(tx, ty, 636, 14, 130, 52)) {
                    app.view = VIEW_SETTINGS;
                } else if (hit_circle(tx, ty, 640, 292, 122)) {
                    run_full_test(&app);
                } else if (hit_rect(tx, ty, 690, 500, 280, 76)) {
                    app.cfg.profile = (app.cfg.profile + 1) % PROFILE_COUNT;
                } else if (hit_rect(tx, ty, 470, 608, 340, 54)) {
                    app.cfg.streams = (app.cfg.streams == 1) ? 4 : 1;
                }
            }
            app.touch_prev = true;
        } else {
            app.touch_prev = false;
        }

        render_frame(&app);
    }

    socketExit();
    framebufferClose(&app.fb);
    return 0;
}
