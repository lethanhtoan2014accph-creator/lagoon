// Microsoft Surface Lagoon for Nintendo DS (libnds / BlocksDS)
//
// Bottom screen (touch): the pond. It starts empty.
//   Tap            -> a fish appears (up to 8); the other fish get scared and scatter.
//   Swipe          -> ripples and water drops.
//   Hold finger    -> after a moment the fish gather and circle around it.
// Top screen: the Surface Lagoon picture.

#include <nds.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sounddata.h"

#define W 256
#define H 192
#define MAXFISH 8
#define BODY 10
#define NRIP 12
#define R_SCARE 90       // a tap scares fish within this radius (pixels)
#define R_GATHER 130     // a held finger attracts fish within this radius
#define HOLD_FRAMES 45   // frames to hold before the fish gather (60 = 1 second)
#define TW 232           // size of the top screen picture
#define TH 106

#define C(r, g, b) (RGB15(r, g, b) | BIT(15))

extern const unsigned short bg_image[];    // pond picture (bgimage.c)
extern const unsigned short top_image[];   // top screen picture (topimage.c)

typedef struct {
    int x, y, vx, vy;     // position and velocity, 8.8 fixed point
    int wx, wy;           // wander direction, 8.8 fixed point
    int spd, size;        // size: 0 small, 1 normal, 2 big
    int scare, fx, fy;    // scare frames left, flee direction (8.8 unit vector)
    u16 c1, c2;
    int sx[BODY], sy[BODY];   // body segments, 8.8 fixed point
} Fish;

typedef struct { int x, y, r, on; } Ripple;

static u16 buf[W * H];
static u16 ui[W * H];
static Fish fish[MAXFISH];
static int nfish = 0;
static Ripple rip[NRIP];

static const u16 pal[6][2] = {
    { C(31, 15, 2), C(31, 30, 28) },
    { C(29, 5, 3),  C(31, 30, 28) },
    { C(31, 24, 4), C(31, 22, 3)  },
    { C(31, 15, 2), C(31, 15, 2)  },
    { C(31, 30, 28), C(31, 15, 2) },
    { C(27, 3, 6),  C(31, 24, 4)  },
};
static const int fsize[MAXFISH] = { 1, 0, 2, 1, 0, 1, 2, 1 };

// distance between body segments (8.8 fixed point): small, normal, big fish
static const int seg_space[3] = { 460, 600, 760 };
static const int segr[3][BODY] = {
    { 2, 2, 2, 2, 2, 1, 1, 1, 1, 1 },
    { 3, 3, 3, 3, 3, 2, 2, 2, 1, 1 },
    { 4, 4, 4, 4, 4, 3, 3, 2, 2, 1 },
};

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

static void fill_circle(u16 *p, int cx, int cy, int r, u16 c) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r) {
                int x = cx + dx, y = cy + dy;
                if ((unsigned)x < W && (unsigned)y < H) p[y * W + x] = c;
            }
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

// ---------------------------------------------------------------- top screen
static void draw_top(void) {
    for (int y = 0; y < H; y++) {
        u16 c = C(1, 7 - y * 5 / H, 18 - y * 12 / H);
        for (int x = 0; x < W; x++) ui[y * W + x] = c;
    }
    int px = (W - TW) / 2, py = (H - TH) / 2;   // the picture, in the middle
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            shade(ui, px + x + 3, py + y + 3, -4);
            shade(ui, px + x + 2, py + y + 2, -3);
        }
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) ui[(py + y) * W + px + x] = top_image[y * TW + x];
}

// ---------------------------------------------------------------- fish
// Set the length of the vector (x, y) to len.
static void setlen(int *x, int *y, int len) {
    int l = sqrt32((*x) * (*x) + (*y) * (*y));
    if (l == 0) { *x = len; *y = 0; return; }
    *x = (*x) * len / l;
    *y = (*y) * len / l;
}

static void add_ripple(int x, int y) {
    for (int i = 0; i < NRIP; i++)
        if (!rip[i].on) { rip[i].x = x; rip[i].y = y; rip[i].r = 2; rip[i].on = 1; return; }
}

// A new fish appears a little way from the finger.
static void spawn_fish(int tx, int ty) {
    if (nfish >= MAXFISH) return;
    int i = nfish++;
    Fish *f = &fish[i];
    int dx, dy;
    do { dx = rand() % 81 - 40; dy = rand() % 81 - 40; } while (dx * dx + dy * dy < 25 * 25);
    int x = clampi(tx + dx, 16, W - 16), y = clampi(ty + dy, 16, H - 16);
    f->size = fsize[i];
    f->x = x << 8; f->y = y << 8;
    f->spd = (130 + rand() % 150) * (f->size == 2 ? 85 : 100) / 100;   // big fish are slower
    f->wx = rand() % 513 - 256;
    f->wy = rand() % 513 - 256;
    setlen(&f->wx, &f->wy, f->spd);
    f->vx = f->wx; f->vy = f->wy;
    f->scare = 0; f->fx = 0; f->fy = 0;
    f->c1 = pal[i % 6][0]; f->c2 = pal[i % 6][1];
    int ux = f->wx * 256 / f->spd, uy = f->wy * 256 / f->spd;   // body trails behind the head
    for (int k = 0; k < BODY; k++) {
        f->sx[k] = f->x - ux * seg_space[f->size] * k / 256;
        f->sy[k] = f->y - uy * seg_space[f->size] * k / 256;
    }
    add_ripple(x, y);
}

static void scare_fish(int tx, int ty) {
    for (int i = 0; i < nfish; i++) {
        Fish *f = &fish[i];
        int dx = (f->x >> 8) - tx, dy = (f->y >> 8) - ty;
        int d2 = dx * dx + dy * dy;
        if (d2 < R_SCARE * R_SCARE) {
            int d = sqrt32(d2);
            if (d < 1) { d = 1; dx = 1; dy = 0; }
            f->fx = dx * 256 / d;
            f->fy = dy * 256 / d;
            f->scare = 20 + (R_SCARE - d) / 2;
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
    for (int i = 0; i < nfish; i++) {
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
            if (hold >= HOLD_FRAMES) {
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

// ---------------------------------------------------------------- drawing the pond
static void render(int t) {
    memcpy(buf, bg_image, W * H * 2);

    int px[MAXFISH][BODY], py[MAXFISH][BODY];

    // body positions, with a little tail wiggle so the fish look alive
    for (int i = 0; i < nfish; i++) {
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
    for (int i = 0; i < nfish; i++)
        for (int k = 0; k < BODY; k += 2)
            shadow_circle(buf, px[i][k] + 3, py[i][k] + 4, segr[fish[i].size][k] + 1, 5);
    for (int i = 0; i < nfish; i++) {
        Fish *f = &fish[i];
        for (int k = BODY - 1; k >= 0; k--)
            fill_circle(buf, px[i][k], py[i][k], segr[f->size][k], ((k / 3) & 1) ? f->c2 : f->c1);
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
// play a short effect; x (0..255) decides left/right, freq changes the pitch a bit
static void sfx(const signed char *data, int len, int freq, int vol, int x) {
    soundPlaySample(data, SoundFormat_8Bit, len, freq, vol, clampi(x / 2, 0, 127), false, 0);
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
    soundPlaySample(snd_ambient, SoundFormat_8Bit, SND_AMBIENT_LEN, SND_RATE, 45, 64, true, 0);

    draw_top();
    DC_FlushRange(ui, W * H * 2);
    dmaCopy(ui, bgGetGfxPtr(bgTop), W * H * 2);    // top screen: only the picture

    touchPosition touch;
    int hold = 0, t = 0, tx = W / 2, ty = H / 2;
    int lrx = 0, lry = 0, lrt = 0;   // last swipe ripple (position, frame)

    while (1) {
        scanKeys();
        int down = keysDown(), held = keysHeld();

        if (held & KEY_TOUCH) {
            touchRead(&touch);
            tx = touch.px; ty = touch.py;
            if (down & KEY_TOUCH) {
                hold = 1;
                scare_fish(tx, ty);      // the fish already here swim away
                spawn_fish(tx, ty);      // and a new one appears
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
                for (int i = 0; i < nfish; i++) {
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
        render(t);
        t++;

        swiWaitForVBlank();
        DC_FlushRange(buf, W * H * 2);
        dmaCopy(buf, bgGetGfxPtr(bgBot), W * H * 2);   // bottom screen = touch screen
    }
    return 0;
}
