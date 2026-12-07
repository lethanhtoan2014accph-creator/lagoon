// Microsoft Surface Lagoon style pond for Nintendo DS (libnds / BlocksDS)
//
// Bottom screen (touch): the pond.
//   Tap            -> fish get scared and scatter.
//   Hold finger    -> after a moment the fish gather and circle around it.
// Top screen: title, Windows 7 style logo and a settings list.
//   D-pad up/down  -> choose a setting
//   D-pad left/right -> change it
// No image files needed: everything is drawn by code.

#include <nds.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sounddata.h"

#define W 256
#define H 192
#define MAXFISH 16
#define BODY 10
#define NRIP 12
#define NBUB 8
#define R_GATHER 130

#define C(r, g, b) (RGB15(r, g, b) | BIT(15))

// ---------------------------------------------------------------- settings
enum { S_FISH, S_SPEED, S_SHY, S_HOLD, S_WATER, S_BUB, S_SOUND, NSET };

static int cfg[NSET]                 = { 12, 3, 3, 3, 0, 0, 1 };
static const int cfg_min[NSET]       = {  4, 1, 1, 1, 0, 0, 0 };
static const int cfg_max[NSET]       = { 16, 5, 5, 5, 4, 1, 1 };
static const char *cfg_name[NSET]    = { "FISH", "SPEED", "SHY", "HOLD TIME", "WATER", "BUBBLES", "SOUND" };
static const int speed_mult[5]       = { 6, 8, 10, 13, 16 };      // x0.1
static const int hold_frames[5]      = { 15, 30, 45, 75, 105 };   // 60 = 1 second
static const char *water_name[5]     = { "IMAGE", "LAGOON", "GREEN", "SUNSET", "DEEP" };

// the picture used when WATER = IMAGE (see bgimage.c)
extern const unsigned short bg_image[];

// the picture on the top screen (see topimage.c)
#define TW 232
#define TH 106
extern const unsigned short top_image[];

// top colour (r,g,b) then bottom colour (r,g,b), 0..31 each (WATER = LAGOON, GREEN, ...)
static const int water[4][6] = {
    { 4, 21, 28,   1, 12, 21 },
    { 6, 24, 14,   1, 13,  7 },
    { 30, 17, 10, 12,  5, 16 },
    { 2, 10, 24,   0,  3, 12 },
};

static int g_scare = 90;   // tap scares fish within this radius (pixels)
static int g_hold = 45;    // frames to hold before fish gather

// ---------------------------------------------------------------- data
typedef struct {
    int x, y, vx, vy;     // position and velocity, 8.8 fixed point
    int wx, wy;           // wander direction, 8.8 fixed point
    int base, spd;
    int size;             // 0 small, 1 normal, 2 big
    int scare, fx, fy;    // scare frames left, flee direction (8.8 unit vector)
    u16 c1, c2;
    int sx[BODY], sy[BODY];   // body segments, 8.8 fixed point
} Fish;

typedef struct { int x, y, r, on; } Ripple;
typedef struct { int x, y, vy, ph, r; } Bubble;

static u16 bg[W * H];
static u16 buf[W * H];
static u16 ui[W * H];
static Fish fish[MAXFISH];
static Ripple rip[NRIP];
static Bubble bub[NBUB];

static const u16 pal[6][2] = {
    { C(31, 15, 2), C(31, 30, 28) },
    { C(29, 5, 3),  C(31, 30, 28) },
    { C(31, 24, 4), C(31, 22, 3)  },
    { C(31, 15, 2), C(31, 15, 2)  },
    { C(31, 30, 28), C(31, 15, 2) },
    { C(27, 3, 6),  C(31, 24, 4)  },
};
static const int fsize[MAXFISH] = { 1, 0, 2, 1, 1, 0, 2, 1, 0, 1, 2, 1, 0, 1, 1, 2 };

static const int pads[3][3] = { { 120, 62, 15 }, { 42, 36, 11 }, { 222, 150, 13 } };

// ---------------------------------------------------------------- drawing helpers
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Add (or subtract if a < 0) brightness to one pixel.
static void shade(u16 *p, int x, int y, int a) {
    if ((unsigned)x >= W || (unsigned)y >= H) return;
    u16 c = p[y * W + x];
    int r = clampi((c & 31) + a, 0, 31);
    int g = clampi(((c >> 5) & 31) + a, 0, 31);
    int b = clampi(((c >> 10) & 31) + a, 0, 31);
    p[y * W + x] = C(r, g, b);
}

static void put(u16 *p, int x, int y, u16 c) {
    if ((unsigned)x < W && (unsigned)y < H) p[y * W + x] = c;
}

static void fill_rect(u16 *p, int x, int y, int w, int h, u16 c) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) put(p, x + i, y + j, c);
}

static void fill_circle(u16 *p, int cx, int cy, int r, u16 c) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r) put(p, cx + dx, cy + dy, c);
}

static void shadow_circle(u16 *p, int cx, int cy, int r, int a) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r) shade(p, cx + dx, cy + dy, -a);
}

static void ring(u16 *p, int cx, int cy, int r, int a) {
    int x = r, y = 0, d = 1 - r;
    while (x >= y) {
        shade(p, cx + x, cy + y, a); shade(p, cx - x, cy + y, a);
        shade(p, cx + x, cy - y, a); shade(p, cx - x, cy - y, a);
        shade(p, cx + y, cy + x, a); shade(p, cx - y, cy + x, a);
        shade(p, cx + y, cy - x, a); shade(p, cx - y, cy - x, a);
        y++;
        if (d <= 0) d += 2 * y + 1;
        else { x--; d += 2 * (y - x) + 1; }
    }
}

// ---------------------------------------------------------------- tiny 5x7 font
static const char font_chars[] = " 0123456789:ABCDEFGHIJKLMNOPQRSTUVWXYZ-<>./";
static const u8 font5[][5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00 }, // space
    { 0x3E, 0x51, 0x49, 0x45, 0x3E }, // 0
    { 0x00, 0x42, 0x7F, 0x40, 0x00 }, // 1
    { 0x42, 0x61, 0x51, 0x49, 0x46 }, // 2
    { 0x21, 0x41, 0x45, 0x4B, 0x31 }, // 3
    { 0x18, 0x14, 0x12, 0x7F, 0x10 }, // 4
    { 0x27, 0x45, 0x45, 0x45, 0x39 }, // 5
    { 0x3C, 0x4A, 0x49, 0x49, 0x30 }, // 6
    { 0x01, 0x71, 0x09, 0x05, 0x03 }, // 7
    { 0x36, 0x49, 0x49, 0x49, 0x36 }, // 8
    { 0x06, 0x49, 0x49, 0x29, 0x1E }, // 9
    { 0x00, 0x36, 0x36, 0x00, 0x00 }, // :
    { 0x7E, 0x11, 0x11, 0x11, 0x7E }, // A
    { 0x7F, 0x49, 0x49, 0x49, 0x36 }, // B
    { 0x3E, 0x41, 0x41, 0x41, 0x22 }, // C
    { 0x7F, 0x41, 0x41, 0x22, 0x1C }, // D
    { 0x7F, 0x49, 0x49, 0x49, 0x41 }, // E
    { 0x7F, 0x09, 0x09, 0x09, 0x01 }, // F
    { 0x3E, 0x41, 0x49, 0x49, 0x7A }, // G
    { 0x7F, 0x08, 0x08, 0x08, 0x7F }, // H
    { 0x00, 0x41, 0x7F, 0x41, 0x00 }, // I
    { 0x20, 0x40, 0x41, 0x3F, 0x01 }, // J
    { 0x7F, 0x08, 0x14, 0x22, 0x41 }, // K
    { 0x7F, 0x40, 0x40, 0x40, 0x40 }, // L
    { 0x7F, 0x02, 0x0C, 0x02, 0x7F }, // M
    { 0x7F, 0x04, 0x08, 0x10, 0x7F }, // N
    { 0x3E, 0x41, 0x41, 0x41, 0x3E }, // O
    { 0x7F, 0x09, 0x09, 0x09, 0x06 }, // P
    { 0x3E, 0x41, 0x51, 0x21, 0x5E }, // Q
    { 0x7F, 0x09, 0x19, 0x29, 0x46 }, // R
    { 0x46, 0x49, 0x49, 0x49, 0x31 }, // S
    { 0x01, 0x01, 0x7F, 0x01, 0x01 }, // T
    { 0x3F, 0x40, 0x40, 0x40, 0x3F }, // U
    { 0x1F, 0x20, 0x40, 0x20, 0x1F }, // V
    { 0x3F, 0x40, 0x38, 0x40, 0x3F }, // W
    { 0x63, 0x14, 0x08, 0x14, 0x63 }, // X
    { 0x07, 0x08, 0x70, 0x08, 0x07 }, // Y
    { 0x61, 0x51, 0x49, 0x45, 0x43 }, // Z
    { 0x08, 0x08, 0x08, 0x08, 0x08 }, // -
    { 0x08, 0x14, 0x22, 0x41, 0x00 }, // <
    { 0x00, 0x41, 0x22, 0x14, 0x08 }, // >
    { 0x00, 0x60, 0x60, 0x00, 0x00 }, // .
    { 0x20, 0x10, 0x08, 0x04, 0x02 }, // /
};

static void draw_char(u16 *p, int x, int y, char ch, int s, u16 c) {
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (!ch) return;
    const char *q = strchr(font_chars, ch);
    if (!q) return;
    int idx = (int)(q - font_chars);
    for (int col = 0; col < 5; col++)
        for (int row = 0; row < 7; row++)
            if (font5[idx][col] & (1 << row)) fill_rect(p, x + col * s, y + row * s, s, s, c);
}

static int text_width(const char *t, int s) { return (int)strlen(t) * 6 * s - s; }

// text with a dark drop shadow
static void draw_text(u16 *p, int x, int y, const char *t, int s, u16 c) {
    for (int pass = 0; pass < 2; pass++) {
        int off = pass == 0 ? s : 0;
        u16 col = pass == 0 ? C(0, 1, 4) : c;
        for (int i = 0; t[i]; i++) draw_char(p, x + i * 6 * s + off, y + off, t[i], s, col);
    }
}

static void draw_text_center(u16 *p, int y, const char *t, int s, u16 c) {
    draw_text(p, (W - text_width(t, s)) / 2, y, t, s, c);
}

// ---------------------------------------------------------------- top screen UI
static void setting_value(int i, char *out, int n) {
    switch (i) {
        case S_WATER: snprintf(out, n, "%s", water_name[cfg[i]]); break;
        case S_BUB:
        case S_SOUND: snprintf(out, n, "%s", cfg[i] ? "ON" : "OFF"); break;
        default:      snprintf(out, n, "%d", cfg[i]); break;
    }
}

static void draw_ui(int sel, int show_settings) {
    for (int y = 0; y < H; y++) {
        u16 c = C(1, 7 - y * 5 / H, 18 - y * 12 / H);
        for (int x = 0; x < W; x++) ui[y * W + x] = c;
    }

    // the Surface Lagoon picture, with a soft shadow; centred on the screen
    // when the settings are hidden, at the top when they are shown
    int px = (W - TW) / 2;
    int py = show_settings ? 3 : (H - TH) / 2 - 6;
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            shade(ui, px + x + 3, py + y + 3, -4);
            shade(ui, px + x + 2, py + y + 2, -3);
        }
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) ui[(py + y) * W + px + x] = top_image[y * TW + x];

    if (show_settings) {
        for (int i = 0; i < NSET; i++) {
            int y = 113 + i * 9;
            if (i == sel)
                for (int j = -1; j < 8; j++)
                    for (int x = 24; x < 232; x++) shade(ui, x, y + j, 3);
            draw_text(ui, 34, y, cfg_name[i], 1, C(31, 31, 31));
            char v[24], t[32];
            setting_value(i, v, sizeof(v));
            if (i == sel) snprintf(t, sizeof(t), "< %s >", v);
            else snprintf(t, sizeof(t), "%s", v);
            draw_text(ui, 222 - text_width(t, 1), y, t, 1, i == sel ? C(31, 31, 31) : C(20, 24, 30));
        }
        draw_text_center(ui, 181, "UP/DOWN: SELECT  LEFT/RIGHT: CHANGE", 1, C(16, 20, 26));
    } else {
        draw_text_center(ui, 181, "START: SETTINGS", 1, C(16, 20, 26));
    }
}

// ---------------------------------------------------------------- pond scene
static void make_bg(void) {
    if (cfg[S_WATER] == 0) {
        memcpy(bg, bg_image, W * H * 2);
        return;
    }
    const int *w = water[cfg[S_WATER] - 1];
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int s = (x * 3 + y * 2) % 40;
            int tri = s < 20 ? s : 40 - s;
            int bright = tri / 8;  // soft light bands so the shimmer is visible
            int r = w[0] + (w[3] - w[0]) * y / H + bright;
            int g = w[1] + (w[4] - w[1]) * y / H + bright;
            int b = w[2] + (w[5] - w[2]) * y / H + bright;
            bg[y * W + x] = C(clampi(r, 0, 31), clampi(g, 0, 31), clampi(b, 0, 31));
        }
    }
    // soft shadows of the lily pads
    for (int i = 0; i < 3; i++) shadow_circle(bg, pads[i][0] + 3, pads[i][1] + 4, pads[i][2], 4);
    // rocks under the water
    static const int rocks[][3] = {
        { 58, 150, 15 }, { 80, 158, 10 }, { 40, 160, 9 }, { 150, 172, 22 },
        { 205, 50, 13 }, { 222, 64, 8 },  { 188, 66, 7 },
    };
    for (unsigned i = 0; i < sizeof(rocks) / sizeof(rocks[0]); i++) {
        int x = rocks[i][0], y = rocks[i][1], r = rocks[i][2];
        shadow_circle(bg, x + 4, y + 4, r, 4);
        fill_circle(bg, x, y, r, C(9, 10, 12));
        for (int k = 1; k <= 3; k++)
            fill_circle(bg, x - k * r / 8, y - k * r / 8, r - k * r / 4,
                        C(9 + k * 3, 10 + k * 3, 12 + k * 3));
    }
}

// Set the length of the vector (x, y) to len.
static void setlen(int *x, int *y, int len) {
    int l = sqrt32((*x) * (*x) + (*y) * (*y));
    if (l == 0) { *x = len; *y = 0; return; }
    *x = (*x) * len / l;
    *y = (*y) * len / l;
}

static void apply_speed(void) {
    for (int i = 0; i < MAXFISH; i++) {
        Fish *f = &fish[i];
        f->spd = f->base * speed_mult[cfg[S_SPEED] - 1] / 10;
        setlen(&f->wx, &f->wy, f->spd);
    }
}

// distance between body segments (8.8 fixed point): small, normal, big fish
static const int seg_space[3] = { 460, 600, 760 };

static void init_fish(void) {
    for (int i = 0; i < MAXFISH; i++) {
        Fish *f = &fish[i];
        f->size = fsize[i];
        f->x = (20 + rand() % 216) << 8;
        f->y = (20 + rand() % 152) << 8;
        f->base = 130 + rand() % 150;                 // about 0.5 to 1.1 pixels/frame
        if (f->size == 2) f->base = f->base * 85 / 100;  // big fish are a bit slower
        f->spd = f->base;
        f->wx = (rand() % 513) - 256;
        f->wy = (rand() % 513) - 256;
        setlen(&f->wx, &f->wy, f->spd);
        f->vx = f->wx; f->vy = f->wy;
        f->scare = 0; f->fx = 0; f->fy = 0;
        f->c1 = pal[i % 6][0]; f->c2 = pal[i % 6][1];
    }
    apply_speed();
    for (int i = 0; i < MAXFISH; i++) {
        Fish *f = &fish[i];
        f->vx = f->wx; f->vy = f->wy;
        int ux = f->wx * 256 / f->spd, uy = f->wy * 256 / f->spd;   // unit vector
        for (int k = 0; k < BODY; k++) {
            f->sx[k] = f->x - ux * seg_space[f->size] * k / 256;
            f->sy[k] = f->y - uy * seg_space[f->size] * k / 256;
        }
    }
}

static void init_bubble(Bubble *b, int anywhere) {
    b->x = (rand() % W) << 8;
    b->y = anywhere ? (rand() % H) << 8 : (H + 6) << 8;
    b->vy = 60 + rand() % 100;
    b->ph = rand() & 32767;
    b->r = 2 + rand() % 2;
}

static void add_ripple(int x, int y) {
    for (int i = 0; i < NRIP; i++)
        if (!rip[i].on) { rip[i].x = x; rip[i].y = y; rip[i].r = 2; rip[i].on = 1; return; }
}

static void scare_fish(int tx, int ty) {
    for (int i = 0; i < cfg[S_FISH]; i++) {
        Fish *f = &fish[i];
        int dx = (f->x >> 8) - tx, dy = (f->y >> 8) - ty;
        int d2 = dx * dx + dy * dy;
        if (d2 < g_scare * g_scare) {
            int d = sqrt32(d2);
            if (d < 1) { d = 1; dx = 1; dy = 0; }
            f->fx = dx * 256 / d;
            f->fy = dy * 256 / d;
            f->scare = 20 + (g_scare - d) / 2;
        }
    }
}

// Slowly turn the wander direction by a small random angle.
static void rotate_wander(Fish *f) {
    int e = (rand() % 21) - 10;  // about +-2 degrees
    int nx = f->wx - ((f->wy * e) >> 8);
    int ny = f->wy + ((f->wx * e) >> 8);
    f->wx = nx; f->wy = ny;
    setlen(&f->wx, &f->wy, f->spd);
}

// The head is the fish position; every other segment follows the one in front of it
// at a fixed distance, so the body never stretches however fast the fish swims.
static void update_body(Fish *f) {
    int sp = seg_space[f->size];
    f->sx[0] = f->x;
    f->sy[0] = f->y;
    for (int k = 1; k < BODY; k++) {
        int dx = clampi(f->sx[k - 1] - f->sx[k], -8000, 8000);
        int dy = clampi(f->sy[k - 1] - f->sy[k], -8000, 8000);
        int d = sqrt32(dx * dx + dy * dy);
        if (d > sp) {
            f->sx[k] = f->sx[k - 1] - dx * sp / d;
            f->sy[k] = f->sy[k - 1] - dy * sp / d;
        }
    }
}

static void update_fish(int hold, int tx, int ty) {
    for (int i = 0; i < cfg[S_FISH]; i++) {
        Fish *f = &fish[i];
        int px = f->x >> 8, py = f->y >> 8;

        if (f->scare > 0) {
            // scared: dash away from the tap point
            int sp = f->spd * 3;
            int dx = (f->fx * sp) >> 8, dy = (f->fy * sp) >> 8;
            f->vx += (dx - f->vx) >> 2;
            f->vy += (dy - f->vy) >> 2;
            if (--f->scare == 0) {
                f->wx = f->vx; f->wy = f->vy;
                setlen(&f->wx, &f->wy, f->spd);
            }
        } else {
            rotate_wander(f);
            int dx = f->wx, dy = f->wy;
            if (hold >= g_hold) {
                // finger held: swim toward it, then circle around it
                int ddx = tx - px, ddy = ty - py;
                int d2 = ddx * ddx + ddy * ddy;
                if (d2 < R_GATHER * R_GATHER) {
                    int d = sqrt32(d2);
                    if (d < 1) d = 1;
                    int ux = ddx * 256 / d, uy = ddy * 256 / d;
                    if (d > 24) {
                        dx = (ux * f->spd * 3 / 2) >> 8;
                        dy = (uy * f->spd * 3 / 2) >> 8;
                    } else {
                        int s = (i & 1) ? 1 : -1;
                        dx = (s * (-uy) * f->spd / 2 + ux * f->spd / 8) >> 8;
                        dy = (s * ux * f->spd / 2 + uy * f->spd / 8) >> 8;
                    }
                }
            }
            f->vx += (dx - f->vx) >> 4;
            f->vy += (dy - f->vy) >> 4;
        }

        f->x += f->vx;
        f->y += f->vy;
        px = f->x >> 8; py = f->y >> 8;

        // bounce softly off the edges
        if (px < 12) {
            f->x = 12 << 8; f->wx = abs(f->wx); f->fx = abs(f->fx);
            if (f->vx < 0) f->vx = -f->vx;
        } else if (px > W - 12) {
            f->x = (W - 12) << 8; f->wx = -abs(f->wx); f->fx = -abs(f->fx);
            if (f->vx > 0) f->vx = -f->vx;
        }
        if (py < 12) {
            f->y = 12 << 8; f->wy = abs(f->wy); f->fy = abs(f->fy);
            if (f->vy < 0) f->vy = -f->vy;
        } else if (py > H - 12) {
            f->y = (H - 12) << 8; f->wy = -abs(f->wy); f->fy = -abs(f->fy);
            if (f->vy > 0) f->vy = -f->vy;
        }

        update_body(f);
    }
}

static void update_bubbles(void) {
    for (int i = 0; i < NBUB; i++) {
        Bubble *b = &bub[i];
        b->y -= b->vy;
        b->ph = (b->ph + 500) & 32767;
        b->x += (sinLerp(b->ph) * 30) >> 12;
        if (b->y < -(6 << 8)) init_bubble(b, 0);
    }
}

static void draw_pads(void) {
    if (cfg[S_WATER] == 0) return;   // the picture has no lily pads
    for (int i = 0; i < 3; i++) {
        int x = pads[i][0], y = pads[i][1], r = pads[i][2];
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (dx * dx + dy * dy > r * r) continue;
                if (dx > 0 && abs(dy) * 4 < dx) continue;   // the notch of the lily pad
                int in = dx * dx + dy * dy <= (r - 4) * (r - 4);
                put(buf, x + dx, y + dy, in ? C(8, 21, 9) : C(5, 16, 6));
            }
        }
        if (i == 0) {  // a little flower
            fill_circle(buf, x - 3, y - 2, 4, C(31, 20, 24));
            fill_circle(buf, x - 3, y - 2, 2, C(31, 29, 8));
        }
    }
}

static void render(int t) {
    if (cfg[S_WATER] == 0) {
        memcpy(buf, bg, W * H * 2);
    } else {
        // drawn water with a gentle shimmer (each row slides 0 or +-1 pixel)
        for (int y = 0; y < H; y++) {
            int a = (t * 300 + y * 700) & 32767;
            int dx = (sinLerp(a) * 3) / 8192;
            u16 *dst = buf + y * W, *src = bg + y * W;
            if (dx == 0) {
                memcpy(dst, src, W * 2);
            } else if (dx > 0) {
                memcpy(dst + dx, src, (W - dx) * 2);
                memcpy(dst, src + W - dx, dx * 2);
            } else {
                int m = -dx;
                memcpy(dst, src + m, (W - m) * 2);
                memcpy(dst + W - m, src, m * 2);
            }
        }
    }

    static const int segr[3][BODY] = {
        { 2, 2, 2, 2, 2, 1, 1, 1, 1, 1 },
        { 3, 3, 3, 3, 3, 2, 2, 2, 1, 1 },
        { 4, 4, 4, 4, 4, 3, 3, 2, 2, 1 },
    };
    int n = cfg[S_FISH];
    int px[MAXFISH][BODY], py[MAXFISH][BODY];

    // body positions, with a little tail wiggle so the fish look alive
    for (int i = 0; i < n; i++) {
        Fish *f = &fish[i];
        int sp = seg_space[f->size];
        for (int k = 0; k < BODY; k++) {
            int x = f->sx[k], y = f->sy[k];
            if (k >= 3) {
                int bx = f->sx[k - 1] - f->sx[k], by = f->sy[k - 1] - f->sy[k];
                int amp = (k - 2) * 45;
                int w = (sinLerp((t * 700 + i * 3000 + k * 3500) & 32767) * amp) >> 12;
                x += (-by) * w / sp;
                y += bx * w / sp;
            }
            px[i][k] = x >> 8;
            py[i][k] = y >> 8;
        }
    }

    // shadows first (every other segment is enough), then fish tail to head
    for (int i = 0; i < n; i++)
        for (int k = 0; k < BODY; k += 2)
            shadow_circle(buf, px[i][k] + 3, py[i][k] + 4, segr[fish[i].size][k] + 1, 5);
    for (int i = 0; i < n; i++) {
        Fish *f = &fish[i];
        for (int k = BODY - 1; k >= 0; k--)
            fill_circle(buf, px[i][k], py[i][k], segr[f->size][k], ((k / 3) & 1) ? f->c2 : f->c1);
    }

    draw_pads();   // lily pads float above the fish

    if (cfg[S_BUB]) {
        for (int i = 0; i < NBUB; i++) {
            Bubble *b = &bub[i];
            int bx = b->x >> 8, by = b->y >> 8;
            ring(buf, bx, by, b->r, 7);
            shade(buf, bx - 1, by - 1, 12);
        }
    }

    // ripples on top
    for (int i = 0; i < NRIP; i++) {
        Ripple *r = &rip[i];
        if (!r->on) continue;
        r->r += 1;
        int a = clampi((36 - r->r) / 5 + 1, 1, 8);
        ring(buf, r->x, r->y, r->r, a);
        if (r->r > 4) ring(buf, r->x, r->y, r->r - 4, a / 2);
        if (r->r >= 36) r->on = 0;
    }
}

// ---------------------------------------------------------------- sound
static int amb_ch = -1;   // channel of the looping water sound

static void ambient_apply(void) {
    if (amb_ch >= 0) { soundKill(amb_ch); amb_ch = -1; }
    if (cfg[S_SOUND])
        amb_ch = soundPlaySample(snd_ambient, SoundFormat_8Bit, SND_AMBIENT_LEN,
                                 SND_RATE, 45, 64, true, 0);
}

// play a short effect; x (0..255) decides left/right, freq changes the pitch a bit
static void sfx(const signed char *data, int len, int freq, int vol, int x) {
    if (!cfg[S_SOUND]) return;
    soundPlaySample(data, SoundFormat_8Bit, len, freq, vol, clampi(x / 2, 0, 127), false, 0);
}

static void apply_setting(int i) {
    if (i == S_SOUND) ambient_apply();
    if (i == S_WATER) make_bg();
    if (i == S_SPEED) apply_speed();
}

int main(void) {
    videoSetMode(MODE_5_2D);
    videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);
    int bgTop = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    int bgBot = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);

    srand(time(NULL));
    soundEnable();
    keysSetRepeat(20, 5);
    make_bg();
    init_fish();
    for (int i = 0; i < NBUB; i++) init_bubble(&bub[i], 1);

    touchPosition touch;
    int hold = 0, t = 0, tx = W / 2, ty = H / 2;
    int sel = 0, ui_dirty = 1, show_set = 1;
    int lrx = 0, lry = 0, lrt = 0;   // last swipe ripple (position, frame)
    ambient_apply();

    while (1) {
        scanKeys();
        int down = keysDown(), held = keysHeld(), rep = keysDownRepeat();

        if (down & KEY_START) { show_set = !show_set; ui_dirty = 1; }

        // settings (D-pad)
        if (rep & KEY_UP)   { sel = (sel + NSET - 1) % NSET; ui_dirty = 1; }
        if (rep & KEY_DOWN) { sel = (sel + 1) % NSET; ui_dirty = 1; }
        int d = 0;
        if (rep & KEY_LEFT) d = -1;
        if (rep & KEY_RIGHT) d = 1;
        if (d) {
            int v = clampi(cfg[sel] + d, cfg_min[sel], cfg_max[sel]);
            if (v != cfg[sel]) { cfg[sel] = v; apply_setting(sel); }
            ui_dirty = 1;
        }
        g_scare = 30 + cfg[S_SHY] * 20;
        g_hold = hold_frames[cfg[S_HOLD] - 1];

        // touch screen
        if (held & KEY_TOUCH) {
            touchRead(&touch);
            tx = touch.px; ty = touch.py;
            if (down & KEY_TOUCH) {
                hold = 1;
                scare_fish(tx, ty);
                add_ripple(tx, ty);
                sfx(snd_splash, SND_SPLASH_LEN, SND_RATE, 105, tx);
                lrx = tx; lry = ty; lrt = t;
            } else {
                hold++;
                int mx = tx - lrx, my = ty - lry;
                if (mx * mx + my * my >= 14 * 14 && t - lrt >= 5) {
                    // finger swiping through the water
                    add_ripple(tx, ty);
                    sfx(snd_drip, SND_DRIP_LEN, SND_RATE + (rand() % 5000) - 2500, 70, tx);
                    lrx = tx; lry = ty; lrt = t;
                } else if (hold % 20 == 0) {
                    add_ripple(tx, ty);
                    sfx(snd_drip, SND_DRIP_LEN, SND_RATE - 2000, 55, tx);
                }
            }
        } else {
            if (hold > 0) {
                // finger lifted: fish carry on in the direction they are swimming
                for (int i = 0; i < MAXFISH; i++) {
                    fish[i].wx = fish[i].vx; fish[i].wy = fish[i].vy;
                    setlen(&fish[i].wx, &fish[i].wy, fish[i].spd);
                }
            }
            hold = 0;
        }

        if (t % 160 == 0) {   // raindrop
            int rx = rand() % W;
            add_ripple(rx, rand() % H);
            sfx(snd_drip, SND_DRIP_LEN, SND_RATE + 2000 + rand() % 6000, 28, rx);
        }

        update_fish(hold, tx, ty);
        if (cfg[S_BUB]) update_bubbles();
        render(t);
        t++;

        if (ui_dirty) draw_ui(sel, show_set);

        swiWaitForVBlank();
        DC_FlushRange(buf, W * H * 2);
        dmaCopy(buf, bgGetGfxPtr(bgBot), W * H * 2);      // bottom screen = touch screen
        if (ui_dirty) {
            DC_FlushRange(ui, W * H * 2);
            dmaCopy(ui, bgGetGfxPtr(bgTop), W * H * 2);    // top screen = title + settings
            ui_dirty = 0;
        }
    }
    return 0;
}
