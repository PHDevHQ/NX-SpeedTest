#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "font_atlas.h"

#define UI_WIDTH  1280
#define UI_HEIGHT 720

/* RGBA8888 little-endian color (matches libnx PIXEL_FORMAT_RGBA_8888) */
#define RGBA8(r, g, b, a) \
    ((uint32_t)(((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r)))

#define RGB(r, g, b) RGBA8((r), (g), (b), 255)

/* Nintendo Switch 2 OLED-Black Design Tokens (100% original branding) */
#define COL_OLED_BLACK   RGB(0, 0, 0)        /* Pure OLED off-pixel black */
#define COL_SURFACE      RGB(15, 16, 22)     /* Soft charcoal pill/card */
#define COL_SURFACE_ALT  RGB(22, 24, 34)     /* Hover / elevated pill */
#define COL_BORDER       RGB(42, 46, 62)     /* Crisp hairline border */
#define COL_BORDER_SOFT  RGB(28, 31, 42)
#define COL_TEXT_PRI     RGB(246, 248, 252)  /* Clean off-white */
#define COL_TEXT_SEC     RGB(142, 150, 170)  /* Muted slate */
#define COL_TEXT_DIM     RGB(88, 95, 114)

#define COL_SW2_CYAN     RGB(0, 198, 255)    /* Switch 2 Left Joy-Con Cyan */
#define COL_SW2_CYAN_HI  RGB(70, 224, 255)
#define COL_SW2_CORAL    RGB(255, 86, 102)   /* Switch 2 Right Joy-Con Coral */
#define COL_SW2_CORAL_HI RGB(255, 128, 120)
#define COL_GREEN        RGB(46, 226, 146)
#define COL_AMBER        RGB(255, 196, 66)

void gfx_init_surface(uint32_t *fb, uint32_t stride_px);
void gfx_clear(uint32_t color);
void gfx_blend_px(int x, int y, uint32_t color, uint8_t alpha);

void gfx_fill_rect(int x, int y, int w, int h, uint32_t color, uint8_t alpha);
void gfx_fill_rect_hgrad(int x, int y, int w, int h, uint32_t c0, uint32_t c1);

void gfx_fill_round_rect(float x, float y, float w, float h, float r, uint32_t color, uint8_t alpha);
void gfx_stroke_round_rect(float x, float y, float w, float h, float r, float thick, uint32_t color, uint8_t alpha);

void gfx_fill_circle(float cx, float cy, float r, uint32_t color, uint8_t alpha);
void gfx_stroke_ring(float cx, float cy, float r_inner, float r_outer, uint32_t color, uint8_t alpha);
void gfx_stroke_arc_grad(float cx, float cy, float r_inner, float r_outer,
                         float start_deg, float end_deg, uint32_t c0, uint32_t c1, uint8_t alpha);
void gfx_draw_line(float x0, float y0, float x1, float y1, float thick, uint32_t color, uint8_t alpha);

/* Anti-aliased Noto Sans text helpers */
int  gfx_text_width(const BitmapFont *font, const char *text);
void gfx_draw_text(const BitmapFont *font, int x, int y, const char *text, uint32_t color, uint8_t alpha);
void gfx_draw_text_center(const BitmapFont *font, int cx, int y, const char *text, uint32_t color, uint8_t alpha);
void gfx_draw_text_right(const BitmapFont *font, int rx, int y, const char *text, uint32_t color, uint8_t alpha);

/* Original minimalist vector icons (zero third-party trademarks) */
void gfx_icon_brand_mark(float cx, float cy, float r);
void gfx_icon_nic(float cx, float cy, uint32_t color);
void gfx_icon_server(float cx, float cy, uint32_t color);
void gfx_icon_streams(float cx, float cy, bool multi, uint32_t color);
void gfx_icon_check(float cx, float cy, uint32_t color);
void gfx_icon_sliders(float cx, float cy, uint32_t color);
