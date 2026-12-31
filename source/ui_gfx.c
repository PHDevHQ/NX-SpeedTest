#include "ui_gfx.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint32_t *g_fb = NULL;
static uint32_t  g_stride = UI_WIDTH;

static inline uint32_t lerp_color(uint32_t c0, uint32_t c1, float t) {
    if (t <= 0.0f) return c0;
    if (t >= 1.0f) return c1;
    uint32_t r0 = c0 & 0xFF, g0 = (c0 >> 8) & 0xFF, b0 = (c0 >> 16) & 0xFF;
    uint32_t r1 = c1 & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = (c1 >> 16) & 0xFF;
    uint32_t r = (uint32_t)(r0 + (r1 - r0) * t);
    uint32_t g = (uint32_t)(g0 + (g1 - g0) * t);
    uint32_t b = (uint32_t)(b0 + (b1 - b0) * t);
    return RGB(r, g, b);
}

static inline float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

void gfx_init_surface(uint32_t *fb, uint32_t stride_px) {
    g_fb = fb;
    g_stride = stride_px;
}

void gfx_clear(uint32_t color) {
    if (!g_fb) return;
    if (color == 0 || color == COL_OLED_BLACK) {
        /* Solid OLED black: fast byte fill; write opaque alpha per row */
        if (g_stride == UI_WIDTH) {
            uint32_t total = UI_WIDTH * UI_HEIGHT;
            for (uint32_t i = 0; i < total; i++) {
                g_fb[i] = COL_OLED_BLACK;
            }
            return;
        }
    }
    for (int y = 0; y < UI_HEIGHT; y++) {
        uint32_t *row = g_fb + (size_t)y * g_stride;
        for (int x = 0; x < UI_WIDTH; x++) {
            row[x] = color;
        }
    }
}

void gfx_blend_px(int x, int y, uint32_t color, uint8_t alpha) {
    if (!g_fb || (unsigned)x >= UI_WIDTH || (unsigned)y >= UI_HEIGHT || alpha == 0) {
        return;
    }
    uint32_t *dst = &g_fb[(size_t)y * g_stride + (size_t)x];
    if (alpha == 255) {
        *dst = color | 0xFF000000U;
        return;
    }
    uint32_t dc = *dst;
    uint32_t a = alpha;
    uint32_t ia = 255U - a;
    uint32_t sr = color & 0xFF, sg = (color >> 8) & 0xFF, sb = (color >> 16) & 0xFF;
    uint32_t dr = dc & 0xFF,    dg = (dc >> 8) & 0xFF,    db = (dc >> 16) & 0xFF;
    uint32_t r = (sr * a + dr * ia) / 255U;
    uint32_t g = (sg * a + dg * ia) / 255U;
    uint32_t b = (sb * a + db * ia) / 255U;
    *dst = RGB(r, g, b);
}

void gfx_fill_rect(int x, int y, int w, int h, uint32_t color, uint8_t alpha) {
    if (!g_fb || w <= 0 || h <= 0) return;
    int x0 = (x < 0) ? 0 : x;
    int y0 = (y < 0) ? 0 : y;
    int x1 = (x + w > UI_WIDTH) ? UI_WIDTH : (x + w);
    int y1 = (y + h > UI_HEIGHT) ? UI_HEIGHT : (y + h);
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            gfx_blend_px(px, py, color, alpha);
        }
    }
}

void gfx_fill_rect_hgrad(int x, int y, int w, int h, uint32_t c0, uint32_t c1) {
    if (!g_fb || w <= 0 || h <= 0) return;
    for (int px = 0; px < w; px++) {
        float t = (w > 1) ? ((float)px / (float)(w - 1)) : 0.0f;
        uint32_t c = lerp_color(c0, c1, t);
        int gx = x + px;
        if ((unsigned)gx >= UI_WIDTH) continue;
        for (int py = 0; py < h; py++) {
            int gy = y + py;
            if ((unsigned)gy < UI_HEIGHT) {
                g_fb[(size_t)gy * g_stride + (size_t)gx] = c;
            }
        }
    }
}

static float sd_round_box(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float dx = fabsf(px - cx) - (hw - r);
    float dy = fabsf(py - cy) - (hh - r);
    float ox = (dx > 0.0f) ? dx : 0.0f;
    float oy = (dy > 0.0f) ? dy : 0.0f;
    float out_d = sqrtf(ox * ox + oy * oy);
    float in_d  = fminf(fmaxf(dx, dy), 0.0f);
    return out_d + in_d - r;
}

void gfx_fill_round_rect(float x, float y, float w, float h, float r, uint32_t color, uint8_t alpha) {
    if (!g_fb || w <= 0 || h <= 0) return;
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    r = clampf(r, 0.0f, fminf(hw, hh));

    int x0 = (int)floorf(x - 1.0f); if (x0 < 0) x0 = 0;
    int y0 = (int)floorf(y - 1.0f); if (y0 < 0) y0 = 0;
    int x1 = (int)ceilf(x + w + 1.0f); if (x1 > UI_WIDTH) x1 = UI_WIDTH;
    int y1 = (int)ceilf(y + h + 1.0f); if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;

    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float d = sd_round_box(px + 0.5f, py + 0.5f, cx, cy, hw, hh, r);
            if (d <= 0.5f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * (float)alpha);
                if (a > 0) gfx_blend_px(px, py, color, a);
            }
        }
    }
}

void gfx_stroke_round_rect(float x, float y, float w, float h, float r, float thick, uint32_t color, uint8_t alpha) {
    if (!g_fb || w <= 0 || h <= 0 || thick <= 0) return;
    float hw = w * 0.5f, hh = h * 0.5f;
    float cx = x + hw, cy = y + hh;
    r = clampf(r, 0.0f, fminf(hw, hh));
    float half_t = thick * 0.5f;

    int x0 = (int)floorf(x - thick - 1.0f); if (x0 < 0) x0 = 0;
    int y0 = (int)floorf(y - thick - 1.0f); if (y0 < 0) y0 = 0;
    int x1 = (int)ceilf(x + w + thick + 1.0f); if (x1 > UI_WIDTH) x1 = UI_WIDTH;
    int y1 = (int)ceilf(y + h + thick + 1.0f); if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;

    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float d = fabsf(sd_round_box(px + 0.5f, py + 0.5f, cx, cy, hw, hh, r)) - half_t;
            if (d <= 0.5f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * (float)alpha);
                if (a > 0) gfx_blend_px(px, py, color, a);
            }
        }
    }
}

void gfx_fill_circle(float cx, float cy, float r, uint32_t color, uint8_t alpha) {
    if (!g_fb || r <= 0) return;
    int x0 = (int)floorf(cx - r - 1.5f); if (x0 < 0) x0 = 0;
    int y0 = (int)floorf(cy - r - 1.5f); if (y0 < 0) y0 = 0;
    int x1 = (int)ceilf(cx + r + 1.5f); if (x1 > UI_WIDTH) x1 = UI_WIDTH;
    int y1 = (int)ceilf(cy + r + 1.5f); if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;

    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float d = sqrtf(dx * dx + dy * dy) - r;
            if (d <= 0.5f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * (float)alpha);
                if (a > 0) gfx_blend_px(px, py, color, a);
            }
        }
    }
}

void gfx_stroke_ring(float cx, float cy, float r_inner, float r_outer, uint32_t color, uint8_t alpha) {
    if (!g_fb || r_outer <= r_inner) return;
    float mid = (r_inner + r_outer) * 0.5f;
    float half = (r_outer - r_inner) * 0.5f;

    int x0 = (int)floorf(cx - r_outer - 1.5f); if (x0 < 0) x0 = 0;
    int y0 = (int)floorf(cy - r_outer - 1.5f); if (y0 < 0) y0 = 0;
    int x1 = (int)ceilf(cx + r_outer + 1.5f); if (x1 > UI_WIDTH) x1 = UI_WIDTH;
    int y1 = (int)ceilf(cy + r_outer + 1.5f); if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;

    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float d = fabsf(sqrtf(dx * dx + dy * dy) - mid) - half;
            if (d <= 0.5f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                uint8_t a = (uint8_t)(cov * (float)alpha);
                if (a > 0) gfx_blend_px(px, py, color, a);
            }
        }
    }
}

/*
 * Draws a smooth clockwise arc between start_deg and end_deg (0 deg = 3 o'clock,
 * 90 deg = 6 o'clock, 135 deg = bottom-left, 405 deg = bottom-right).
 */
void gfx_stroke_arc_grad(float cx, float cy, float r_inner, float r_outer,
                         float start_deg, float end_deg, uint32_t c0, uint32_t c1, uint8_t alpha) {
    if (!g_fb || r_outer <= r_inner || end_deg <= start_deg) return;
    float mid = (r_inner + r_outer) * 0.5f;
    float half = (r_outer - r_inner) * 0.5f;
    float span = end_deg - start_deg;

    int x0 = (int)floorf(cx - r_outer - 1.5f); if (x0 < 0) x0 = 0;
    int y0 = (int)floorf(cy - r_outer - 1.5f); if (y0 < 0) y0 = 0;
    int x1 = (int)ceilf(cx + r_outer + 1.5f); if (x1 > UI_WIDTH) x1 = UI_WIDTH;
    int y1 = (int)ceilf(cy + r_outer + 1.5f); if (y1 > UI_HEIGHT) y1 = UI_HEIGHT;

    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float r = sqrtf(dx * dx + dy * dy);
            float d = fabsf(r - mid) - half;
            if (d > 0.7f) continue;

            float ang = atan2f(dy, dx) * (180.0f / (float)M_PI);
            if (ang < 0.0f) ang += 360.0f;
            float rel = ang - start_deg;
            while (rel < 0.0f) rel += 360.0f;
            if (rel > span) {
                /* Round end-cap check */
                float sa = start_deg * ((float)M_PI / 180.0f);
                float ea = end_deg * ((float)M_PI / 180.0f);
                float d0 = hypotf(dx - cosf(sa) * mid, dy - sinf(sa) * mid) - half;
                float d1 = hypotf(dx - cosf(ea) * mid, dy - sinf(ea) * mid) - half;
                float dc = fminf(d0, d1);
                if (dc <= 0.5f) {
                    float cov = clampf(0.5f - dc, 0.0f, 1.0f);
                    uint32_t col = (d0 < d1) ? c0 : c1;
                    gfx_blend_px(px, py, col, (uint8_t)(cov * (float)alpha));
                }
                continue;
            }
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            float t = (span > 0.0f) ? (rel / span) : 0.0f;
            uint32_t col = lerp_color(c0, c1, t);
            gfx_blend_px(px, py, col, (uint8_t)(cov * (float)alpha));
        }
    }
}

void gfx_draw_line(float x0, float y0, float x1, float y1, float thick, uint32_t color, uint8_t alpha) {
    if (!g_fb || thick <= 0) return;
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    float half = thick * 0.5f;

    int bx0 = (int)floorf(fminf(x0, x1) - half - 1.5f); if (bx0 < 0) bx0 = 0;
    int by0 = (int)floorf(fminf(y0, y1) - half - 1.5f); if (by0 < 0) by0 = 0;
    int bx1 = (int)ceilf(fmaxf(x0, x1) + half + 1.5f); if (bx1 > UI_WIDTH) bx1 = UI_WIDTH;
    int by1 = (int)ceilf(fmaxf(y0, y1) + half + 1.5f); if (by1 > UI_HEIGHT) by1 = UI_HEIGHT;

    for (int py = by0; py < by1; py++) {
        for (int px = bx0; px < bx1; px++) {
            float wx = (px + 0.5f) - x0;
            float wy = (py + 0.5f) - y0;
            float t = (len2 > 0.0f) ? clampf((wx * vx + wy * vy) / len2, 0.0f, 1.0f) : 0.0f;
            float dx = wx - vx * t;
            float dy = wy - vy * t;
            float d = sqrtf(dx * dx + dy * dy) - half;
            if (d <= 0.5f) {
                float cov = clampf(0.5f - d, 0.0f, 1.0f);
                gfx_blend_px(px, py, color, (uint8_t)(cov * (float)alpha));
            }
        }
    }
}

int gfx_text_width(const BitmapFont *font, const char *text) {
    if (!font || !text) return 0;
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        unsigned char c = *p;
        if (c < 32 || c > 126) c = '?';
        w += font->glyphs[c - 32].advance;
    }
    return w;
}

void gfx_draw_text(const BitmapFont *font, int x, int y, const char *text, uint32_t color, uint8_t alpha) {
    if (!font || !text || !g_fb) return;
    int cur_x = x;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        unsigned char c = *p;
        if (c < 32 || c > 126) c = '?';
        const BitmapGlyph *g = &font->glyphs[c - 32];
        if (g->w > 0 && g->h > 0) {
            const uint8_t *bm = font->bitmap + g->offset;
            int gx0 = cur_x + g->xoff;
            int gy0 = y + g->yoff;
            for (int row = 0; row < g->h; row++) {
                int py = gy0 + row;
                if ((unsigned)py >= UI_HEIGHT) continue;
                const uint8_t *src = bm + (size_t)row * g->w;
                for (int col = 0; col < g->w; col++) {
                    uint8_t ga = src[col];
                    if (ga == 0) continue;
                    uint8_t a = (alpha == 255) ? ga : (uint8_t)(((uint32_t)ga * alpha) / 255U);
                    gfx_blend_px(gx0 + col, py, color, a);
                }
            }
        }
        cur_x += g->advance;
    }
}

void gfx_draw_text_center(const BitmapFont *font, int cx, int y, const char *text, uint32_t color, uint8_t alpha) {
    int w = gfx_text_width(font, text);
    gfx_draw_text(font, cx - w / 2, y, text, color, alpha);
}

void gfx_draw_text_right(const BitmapFont *font, int rx, int y, const char *text, uint32_t color, uint8_t alpha) {
    int w = gfx_text_width(font, text);
    gfx_draw_text(font, rx - w, y, text, color, alpha);
}

/* Original Switch 2-inspired dual-pill signal mark (not Ookla's logo) */
void gfx_icon_brand_mark(float cx, float cy, float r) {
    gfx_fill_round_rect(cx - r, cy - r * 0.75f, r * 0.85f, r * 1.5f, r * 0.35f, COL_SW2_CYAN, 255);
    gfx_fill_circle(cx - r * 0.58f, cy - r * 0.22f, r * 0.20f, COL_OLED_BLACK, 255);

    gfx_stroke_round_rect(cx + r * 0.15f, cy - r * 0.75f, r * 0.85f, r * 1.5f, r * 0.35f, 2.5f, COL_SW2_CORAL, 255);
    gfx_fill_circle(cx + r * 0.58f, cy + r * 0.22f, r * 0.20f, COL_SW2_CORAL, 255);
}

/* Minimalist Ethernet / NIC icon */
void gfx_icon_nic(float cx, float cy, uint32_t color) {
    gfx_stroke_ring(cx, cy, 18.0f, 19.6f, COL_BORDER, 255);
    gfx_stroke_round_rect(cx - 8.0f, cy - 7.0f, 16.0f, 12.0f, 2.5f, 1.8f, color, 255);
    gfx_fill_rect((int)(cx - 4.0f), (int)(cy + 5.0f), 8, 3, color, 255);
    gfx_draw_line(cx - 3.0f, cy - 2.0f, cx - 3.0f, cy + 1.0f, 1.6f, color, 255);
    gfx_draw_line(cx,        cy - 2.0f, cx,        cy + 1.0f, 1.6f, color, 255);
    gfx_draw_line(cx + 3.0f, cy - 2.0f, cx + 3.0f, cy + 1.0f, 1.6f, color, 255);
}

/* Minimalist server node icon */
void gfx_icon_server(float cx, float cy, uint32_t color) {
    gfx_stroke_ring(cx, cy, 18.0f, 19.6f, COL_BORDER, 255);
    gfx_stroke_round_rect(cx - 8.0f, cy - 8.0f, 16.0f, 7.0f, 2.0f, 1.6f, color, 255);
    gfx_stroke_round_rect(cx - 8.0f, cy + 1.0f, 16.0f, 7.0f, 2.0f, 1.6f, color, 255);
    gfx_fill_circle(cx + 4.5f, cy - 4.5f, 1.4f, COL_SW2_CYAN, 255);
    gfx_fill_circle(cx + 4.5f, cy + 4.5f, 1.4f, COL_GREEN, 255);
}

/* Stream toggle icon (single vs multi) */
void gfx_icon_streams(float cx, float cy, bool multi, uint32_t color) {
    gfx_stroke_ring(cx, cy, 18.0f, 19.6f, COL_BORDER, 255);
    if (multi) {
        gfx_draw_line(cx - 8.0f, cy - 5.5f, cx + 8.0f, cy - 5.5f, 2.0f, COL_SW2_CYAN, 255);
        gfx_draw_line(cx - 8.0f, cy,        cx + 8.0f, cy,        2.0f, color, 255);
        gfx_draw_line(cx - 8.0f, cy + 5.5f, cx + 8.0f, cy + 5.5f, 2.0f, COL_SW2_CORAL, 255);
    } else {
        gfx_draw_line(cx - 8.0f, cy, cx + 8.0f, cy, 2.6f, color, 255);
    }
}

void gfx_icon_check(float cx, float cy, uint32_t color) {
    gfx_stroke_ring(cx, cy, 8.2f, 9.8f, color, 255);
    gfx_draw_line(cx - 3.8f, cy + 0.2f, cx - 0.8f, cy + 3.2f, 1.8f, color, 255);
    gfx_draw_line(cx - 0.8f, cy + 3.2f, cx + 4.2f, cy - 2.8f, 1.8f, color, 255);
}

void gfx_icon_sliders(float cx, float cy, uint32_t color) {
    gfx_draw_line(cx - 8.0f, cy - 4.0f, cx + 8.0f, cy - 4.0f, 1.6f, color, 255);
    gfx_fill_circle(cx - 2.5f, cy - 4.0f, 2.7f, color, 255);
    gfx_draw_line(cx - 8.0f, cy + 4.0f, cx + 8.0f, cy + 4.0f, 1.6f, color, 255);
    gfx_fill_circle(cx + 3.0f, cy + 4.0f, 2.7f, color, 255);
}
