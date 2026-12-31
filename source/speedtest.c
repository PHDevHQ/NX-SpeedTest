#include "speedtest.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_STREAMS       4
#define IO_CHUNK_SIZE     (32 * 1024)
#define UPLOAD_PAYLOAD_SZ (16ULL * 1024ULL * 1024ULL * 4ULL)
#define UI_TICK_NS        40000000ULL /* 25 Hz UI redraw during transfer */

uint64_t now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

void format_ipv4(u32 ip_le, char *out, size_t out_len) {
    snprintf(out, out_len, "%u.%u.%u.%u",
             (unsigned)(ip_le & 0xFF),
             (unsigned)((ip_le >> 8) & 0xFF),
             (unsigned)((ip_le >> 16) & 0xFF),
             (unsigned)((ip_le >> 24) & 0xFF));
}

bool net_query_env(NetEnvInfo *out, const SocketInitConfig *sock_cfg) {
    memset(out, 0, sizeof(*out));

    u32 hos = hosversionGet();
    out->hos_major = HOSVER_MAJOR(hos);
    out->hos_minor = HOSVER_MINOR(hos);
    out->hos_micro = HOSVER_MICRO(hos);

    AppletType at = appletGetAppletType();
    out->is_applet_mode = (at != AppletType_Application && at != AppletType_SystemApplication);

    if (sock_cfg) {
        out->bsd_tcp_rx_max = sock_cfg->tcp_rx_buf_max_size ? sock_cfg->tcp_rx_buf_max_size : sock_cfg->tcp_rx_buf_size;
        out->bsd_tcp_tx_max = sock_cfg->tcp_tx_buf_max_size ? sock_cfg->tcp_tx_buf_max_size : sock_cfg->tcp_tx_buf_size;
        out->bsd_sb_eff     = sock_cfg->sb_efficiency;
    }

    Result rc = nifmInitialize(NifmServiceType_User);
    if (R_FAILED(rc)) {
        return false;
    }
    out->nifm_ok = true;

    NifmInternetConnectionType ctype = NifmInternetConnectionType_WiFi;
    u32 wifi_str = 0;
    NifmInternetConnectionStatus cstatus = NifmInternetConnectionStatus_ConnectingUnknown1;
    if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&ctype, &wifi_str, &cstatus))) {
        out->is_ethernet   = (ctype == NifmInternetConnectionType_Ethernet);
        out->wifi_strength = wifi_str;
        out->connected     = (cstatus == NifmInternetConnectionStatus_Connected);
    }

    nifmGetCurrentIpConfigInfo(&out->ip_addr, &out->subnet_mask, &out->gateway, &out->dns1, &out->dns2);
    nifmExit();
    return out->connected;
}

static bool resolve_host(const char *host, uint16_t port, struct sockaddr_in *out_addr) {
    memset(out_addr, 0, sizeof(*out_addr));
    out_addr->sin_family = AF_INET;
    out_addr->sin_port   = htons(port);

    if (inet_pton(AF_INET, host, &out_addr->sin_addr) == 1) {
        return true;
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return false;
    }
    memcpy(out_addr, res->ai_addr, sizeof(*out_addr));
    freeaddrinfo(res);
    return true;
}

static int connect_tcp(const struct sockaddr_in *addr, bool nodelay, uint32_t buf_kb, bool nonblock) {
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;

    int one = 1;
    if (nodelay) {
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    if (buf_kb > 0) {
        int bsz = (int)(buf_kb * 1024U);
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bsz, sizeof(bsz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bsz, sizeof(bsz));
    }

    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, (const struct sockaddr *)addr, sizeof(*addr)) < 0) {
        close(fd);
        return -1;
    }

    if (nonblock) {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    return fd;
}

static bool send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

bool net_test_ping(const char *host, uint16_t port, const char *path, int count,
                   PingResult *out, SpeedProgressCb cb, void *user) {
    memset(out, 0, sizeof(*out));
    struct sockaddr_in addr;
    if (!resolve_host(host, port, &addr)) return false;

    int fd = connect_tcp(&addr, true, 64, false);
    if (fd < 0) return false;

    char req[512];
    int req_len = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "User-Agent: NX-SpeedTest/0.2.0\r\n"
        "Connection: keep-alive\r\n\r\n",
        path, host);

    char rx[2048];
    double samples[50];
    if (count > 50) count = 50;
    if (count < 1)  count = 1;

    if (send_all(fd, req, (size_t)req_len)) {
        recv(fd, rx, sizeof(rx) - 1, 0);
    }

    double sum = 0.0, min_v = 1e9, max_v = 0.0, jitter_sum = 0.0;
    int got = 0;

    for (int i = 0; i < count; i++) {
        out->sent++;
        uint64_t t0 = now_ns();
        if (!send_all(fd, req, (size_t)req_len)) {
            close(fd);
            fd = connect_tcp(&addr, true, 64, false);
            if (fd < 0) break;
            t0 = now_ns();
            if (!send_all(fd, req, (size_t)req_len)) break;
        }
        ssize_t n = recv(fd, rx, sizeof(rx) - 1, 0);
        uint64_t t1 = now_ns();
        if (n <= 0) continue;

        double ms = (double)(t1 - t0) / 1e6;
        samples[got] = ms;
        sum += ms;
        if (ms < min_v) min_v = ms;
        if (ms > max_v) max_v = ms;
        if (got > 0) jitter_sum += fabs(ms - samples[got - 1]);
        got++;

        if (cb) {
            cb(PHASE_PING, ms, 0.0, (double)(i + 1) / (double)count, false, 0, user);
        }
        svcSleepThread(30000000ULL);
    }

    close(fd);
    out->received = got;
    if (got > 0) {
        out->ok        = true;
        out->min_ms    = min_v;
        out->max_ms    = max_v;
        out->avg_ms    = sum / (double)got;
        out->jitter_ms = (got > 1) ? (jitter_sum / (double)(got - 1)) : 0.0;
        return true;
    }
    return false;
}

typedef struct {
    int  fd;
    bool active;
    bool header_done;
    char hdr_tail[4];
    int  hdr_tail_len;
} StreamState;

static void fill_l2_metrics(bool is_download, double elapsed_sec, uint64_t app_bytes,
                            const NxRealtekSnapshot *b, const NxRealtekSnapshot *a,
                            TransferResult *out) {
    out->l2_valid = (b->available && a->available && elapsed_sec > 0.0);
    if (!out->l2_valid) return;

    out->l2_rx_bytes = (a->status.rx_bytes   >= b->status.rx_bytes)   ? (a->status.rx_bytes   - b->status.rx_bytes)   : 0;
    out->l2_tx_bytes = (a->status.tx_bytes   >= b->status.tx_bytes)   ? (a->status.tx_bytes   - b->status.tx_bytes)   : 0;
    out->l2_rx_pkts  = (a->status.rx_packets >= b->status.rx_packets) ? (a->status.rx_packets - b->status.rx_packets) : 0;
    out->l2_tx_pkts  = (a->status.tx_packets >= b->status.tx_packets) ? (a->status.tx_packets - b->status.tx_packets) : 0;
    out->l2_rx_drops = (a->status.rx_dropped >= b->status.rx_dropped) ? (a->status.rx_dropped - b->status.rx_dropped) : 0;
    out->l2_tx_drops = (a->status.tx_dropped >= b->status.tx_dropped) ? (a->status.tx_dropped - b->status.tx_dropped) : 0;

    uint64_t dir_bytes = is_download ? out->l2_rx_bytes : out->l2_tx_bytes;
    uint64_t dir_pkts  = is_download ? out->l2_rx_pkts  : out->l2_tx_pkts;
    out->l2_mbps = ((double)dir_bytes * 8.0) / (elapsed_sec * 1e6);
    out->l2_pps  = (double)dir_pkts / elapsed_sec;
    if (app_bytes > 0 && dir_bytes >= app_bytes) {
        out->overhead_pct = ((double)(dir_bytes - app_bytes) * 100.0) / (double)app_bytes;
    }
}

static uint64_t strip_http_header(StreamState *s, const uint8_t *buf, size_t n) {
    if (s->header_done) return n;
    for (size_t i = 0; i < n; i++) {
        char c = (char)buf[i];
        if (s->hdr_tail_len < 4) {
            s->hdr_tail[s->hdr_tail_len++] = c;
        } else {
            s->hdr_tail[0] = s->hdr_tail[1];
            s->hdr_tail[1] = s->hdr_tail[2];
            s->hdr_tail[2] = s->hdr_tail[3];
            s->hdr_tail[3] = c;
        }
        if (s->hdr_tail_len == 4 &&
            s->hdr_tail[0] == '\r' && s->hdr_tail[1] == '\n' &&
            s->hdr_tail[2] == '\r' && s->hdr_tail[3] == '\n') {
            s->header_done = true;
            return (uint64_t)(n - i - 1);
        }
    }
    return 0;
}

static bool start_download_stream(StreamState *s, const struct sockaddr_in *addr,
                                  const char *host, const char *path, uint32_t tcp_buf_kb) {
    memset(s, 0, sizeof(*s));
    int fd = connect_tcp(addr, false, tcp_buf_kb, false);
    if (fd < 0) return false;
    char req[512];
    int req_len = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "User-Agent: NX-SpeedTest/0.2.0\r\n"
        "Connection: close\r\n\r\n",
        path, host);
    if (!send_all(fd, req, (size_t)req_len)) {
        close(fd);
        return false;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    s->fd = fd;
    s->active = true;
    return true;
}

bool net_test_download(const char *host, uint16_t port, const char *path, int streams,
                       uint32_t tcp_buf_kb, double warmup_sec, double measure_sec,
                       TransferResult *out, SpeedProgressCb cb, void *user) {
    memset(out, 0, sizeof(*out));
    if (streams < 1) streams = 1;
    if (streams > MAX_STREAMS) streams = MAX_STREAMS;
    out->streams_req = streams;

    struct sockaddr_in addr;
    if (!resolve_host(host, port, &addr)) {
        snprintf(out->error, sizeof(out->error), "DNS fallo para %s", host);
        return false;
    }

    static uint8_t rx_buf[IO_CHUNK_SIZE];
    StreamState st[MAX_STREAMS];
    memset(st, 0, sizeof(st));

    int opened = 0;
    for (int i = 0; i < streams; i++) {
        if (start_download_stream(&st[i], &addr, host, path, tcp_buf_kb)) opened++;
    }
    out->streams_ok = opened;
    if (opened == 0) {
        snprintf(out->error, sizeof(out->error), "Sin conexion con %s:%u", host, (unsigned)port);
        return false;
    }

    uint64_t t_start   = now_ns();
    uint64_t warmup_ns = (uint64_t)(warmup_sec * 1e9);
    uint64_t total_ns  = (uint64_t)((warmup_sec + measure_sec) * 1e9);
    uint64_t last_ui   = t_start;
    uint64_t last_rt   = t_start;
    uint64_t win_bytes = 0;

    bool measuring = false;
    uint64_t t_meas_start = 0;
    uint64_t app_bytes = 0;
    NxRealtekSnapshot rt_b = {0}, rt_a = {0}, rt_cur = {0};
    double live_l2_mbps = 0.0;
    uint64_t live_drops = 0;

    while (true) {
        uint64_t now = now_ns();
        if (!measuring && (now - t_start) >= warmup_ns) {
            measuring = true;
            t_meas_start = now;
            nxrtlk_poll(&rt_b);
            rt_cur = rt_b;
        }
        if ((now - t_start) >= total_ns) break;

        if (cb && (now - last_ui) >= UI_TICK_NS) {
            double dt = (double)(now - last_ui) / 1e9;
            double inst_mbps = (dt > 0.0) ? (((double)win_bytes * 8.0) / (dt * 1e6)) : 0.0;
            win_bytes = 0;
            last_ui = now;

            if (measuring && (now - last_rt) >= 200000000ULL) {
                last_rt = now;
                if (nxrtlk_poll(&rt_cur) && rt_b.available) {
                    double me = (double)(now - t_meas_start) / 1e9;
                    uint64_t db = (rt_cur.status.rx_bytes >= rt_b.status.rx_bytes)
                                ? (rt_cur.status.rx_bytes - rt_b.status.rx_bytes) : 0;
                    live_l2_mbps = (me > 0.0) ? (((double)db * 8.0) / (me * 1e6)) : 0.0;
                    live_drops   = (rt_cur.status.rx_dropped >= rt_b.status.rx_dropped)
                                 ? (rt_cur.status.rx_dropped - rt_b.status.rx_dropped) : 0;
                }
            }

            double prog = measuring
                        ? ((double)(now - t_meas_start) / (measure_sec * 1e9))
                        : ((double)(now - t_start) / (warmup_sec * 1e9)) * 0.10;
            if (prog > 1.0) prog = 1.0;
            cb(PHASE_DOWN, inst_mbps, live_l2_mbps, prog, !measuring, live_drops, user);
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        int max_fd = -1, active_cnt = 0;
        for (int i = 0; i < streams; i++) {
            if (st[i].active) {
                FD_SET(st[i].fd, &rfds);
                if (st[i].fd > max_fd) max_fd = st[i].fd;
                active_cnt++;
            }
        }
        if (active_cnt == 0) {
            for (int i = 0; i < streams; i++) {
                start_download_stream(&st[i], &addr, host, path, tcp_buf_kb);
            }
            continue;
        }

        struct timeval tv = { 0, 25000 };
        if (select(max_fd + 1, &rfds, NULL, NULL, &tv) <= 0) continue;

        for (int i = 0; i < streams; i++) {
            if (!st[i].active || !FD_ISSET(st[i].fd, &rfds)) continue;
            for (int burst = 0; burst < 16; burst++) {
                ssize_t n = recv(st[i].fd, rx_buf, sizeof(rx_buf), 0);
                if (n > 0) {
                    uint64_t payload = strip_http_header(&st[i], rx_buf, (size_t)n);
                    win_bytes += payload;
                    if (measuring) app_bytes += payload;
                } else if (n == 0) {
                    close(st[i].fd);
                    st[i].active = false;
                    if ((now_ns() - t_start) < total_ns) {
                        start_download_stream(&st[i], &addr, host, path, tcp_buf_kb);
                    }
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    close(st[i].fd);
                    st[i].active = false;
                    break;
                }
            }
        }
    }

    uint64_t t_end = now_ns();
    if (measuring) nxrtlk_poll(&rt_a);
    for (int i = 0; i < streams; i++) {
        if (st[i].active) close(st[i].fd);
    }

    if (!measuring || t_end <= t_meas_start || app_bytes == 0) {
        snprintf(out->error, sizeof(out->error), "Sin datos recibidos");
        return false;
    }

    double elapsed = (double)(t_end - t_meas_start) / 1e9;
    out->ok          = true;
    out->elapsed_sec = elapsed;
    out->app_bytes   = app_bytes;
    out->app_mbps    = ((double)app_bytes * 8.0) / (elapsed * 1e6);
    out->app_mBps    = (double)app_bytes / (elapsed * 1e6);
    fill_l2_metrics(true, elapsed, app_bytes, &rt_b, &rt_a, out);
    return true;
}

static bool start_upload_stream(StreamState *s, const struct sockaddr_in *addr,
                                const char *host, const char *path, uint32_t tcp_buf_kb) {
    memset(s, 0, sizeof(*s));
    int fd = connect_tcp(addr, false, tcp_buf_kb, false);
    if (fd < 0) return false;
    char req[512];
    int req_len = snprintf(req, sizeof(req),
        "POST %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "User-Agent: NX-SpeedTest/0.2.0\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Length: %llu\r\n"
        "Connection: close\r\n\r\n",
        path, host, (unsigned long long)UPLOAD_PAYLOAD_SZ);
    if (!send_all(fd, req, (size_t)req_len)) {
        close(fd);
        return false;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    s->fd = fd;
    s->active = true;
    return true;
}

bool net_test_upload(const char *host, uint16_t port, const char *path, int streams,
                     uint32_t tcp_buf_kb, double warmup_sec, double measure_sec,
                     TransferResult *out, SpeedProgressCb cb, void *user) {
    memset(out, 0, sizeof(*out));
    if (streams < 1) streams = 1;
    if (streams > MAX_STREAMS) streams = MAX_STREAMS;
    out->streams_req = streams;

    struct sockaddr_in addr;
    if (!resolve_host(host, port, &addr)) {
        snprintf(out->error, sizeof(out->error), "DNS fallo para %s", host);
        return false;
    }

    static uint8_t tx_buf[IO_CHUNK_SIZE];
    static bool tx_init = false;
    if (!tx_init) {
        uint32_t x = 0x5A17C3E9U;
        for (size_t i = 0; i < sizeof(tx_buf); i++) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            tx_buf[i] = (uint8_t)(x & 0xFF);
        }
        tx_init = true;
    }

    StreamState st[MAX_STREAMS];
    memset(st, 0, sizeof(st));

    int opened = 0;
    for (int i = 0; i < streams; i++) {
        if (start_upload_stream(&st[i], &addr, host, path, tcp_buf_kb)) opened++;
    }
    out->streams_ok = opened;
    if (opened == 0) {
        snprintf(out->error, sizeof(out->error), "Sin conexion para subida");
        return false;
    }

    uint64_t t_start   = now_ns();
    uint64_t warmup_ns = (uint64_t)(warmup_sec * 1e9);
    uint64_t total_ns  = (uint64_t)((warmup_sec + measure_sec) * 1e9);
    uint64_t last_ui   = t_start;
    uint64_t last_rt   = t_start;
    uint64_t win_bytes = 0;

    bool measuring = false;
    uint64_t t_meas_start = 0;
    uint64_t app_bytes = 0;
    NxRealtekSnapshot rt_b = {0}, rt_a = {0}, rt_cur = {0};
    double live_l2_mbps = 0.0;
    uint64_t live_drops = 0;

    while (true) {
        uint64_t now = now_ns();
        if (!measuring && (now - t_start) >= warmup_ns) {
            measuring = true;
            t_meas_start = now;
            nxrtlk_poll(&rt_b);
            rt_cur = rt_b;
        }
        if ((now - t_start) >= total_ns) break;

        if (cb && (now - last_ui) >= UI_TICK_NS) {
            double dt = (double)(now - last_ui) / 1e9;
            double inst_mbps = (dt > 0.0) ? (((double)win_bytes * 8.0) / (dt * 1e6)) : 0.0;
            win_bytes = 0;
            last_ui = now;

            if (measuring && (now - last_rt) >= 200000000ULL) {
                last_rt = now;
                if (nxrtlk_poll(&rt_cur) && rt_b.available) {
                    double me = (double)(now - t_meas_start) / 1e9;
                    uint64_t db = (rt_cur.status.tx_bytes >= rt_b.status.tx_bytes)
                                ? (rt_cur.status.tx_bytes - rt_b.status.tx_bytes) : 0;
                    live_l2_mbps = (me > 0.0) ? (((double)db * 8.0) / (me * 1e6)) : 0.0;
                    live_drops   = (rt_cur.status.tx_dropped >= rt_b.status.tx_dropped)
                                 ? (rt_cur.status.tx_dropped - rt_b.status.tx_dropped) : 0;
                }
            }

            double prog = measuring
                        ? ((double)(now - t_meas_start) / (measure_sec * 1e9))
                        : ((double)(now - t_start) / (warmup_sec * 1e9)) * 0.10;
            if (prog > 1.0) prog = 1.0;
            cb(PHASE_UP, inst_mbps, live_l2_mbps, prog, !measuring, live_drops, user);
        }

        fd_set wfds;
        FD_ZERO(&wfds);
        int max_fd = -1, active_cnt = 0;
        for (int i = 0; i < streams; i++) {
            if (st[i].active) {
                FD_SET(st[i].fd, &wfds);
                if (st[i].fd > max_fd) max_fd = st[i].fd;
                active_cnt++;
            }
        }
        if (active_cnt == 0) {
            for (int i = 0; i < streams; i++) {
                start_upload_stream(&st[i], &addr, host, path, tcp_buf_kb);
            }
            continue;
        }

        struct timeval tv = { 0, 25000 };
        if (select(max_fd + 1, NULL, &wfds, NULL, &tv) <= 0) continue;

        for (int i = 0; i < streams; i++) {
            if (!st[i].active || !FD_ISSET(st[i].fd, &wfds)) continue;
            for (int burst = 0; burst < 8; burst++) {
                ssize_t n = send(st[i].fd, tx_buf, sizeof(tx_buf), 0);
                if (n > 0) {
                    win_bytes += (uint64_t)n;
                    if (measuring) app_bytes += (uint64_t)n;
                } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    break;
                } else {
                    close(st[i].fd);
                    st[i].active = false;
                    if ((now_ns() - t_start) < total_ns) {
                        start_upload_stream(&st[i], &addr, host, path, tcp_buf_kb);
                    }
                    break;
                }
            }
        }
    }

    uint64_t t_end = now_ns();
    if (measuring) nxrtlk_poll(&rt_a);
    for (int i = 0; i < streams; i++) {
        if (st[i].active) close(st[i].fd);
    }

    if (!measuring || t_end <= t_meas_start || app_bytes == 0) {
        snprintf(out->error, sizeof(out->error), "Sin bytes enviados");
        return false;
    }

    double elapsed = (double)(t_end - t_meas_start) / 1e9;
    out->ok          = true;
    out->elapsed_sec = elapsed;
    out->app_bytes   = app_bytes;
    out->app_mbps    = ((double)app_bytes * 8.0) / (elapsed * 1e6);
    out->app_mBps    = (double)app_bytes / (elapsed * 1e6);
    fill_l2_metrics(false, elapsed, app_bytes, &rt_b, &rt_a, out);
    return true;
}
