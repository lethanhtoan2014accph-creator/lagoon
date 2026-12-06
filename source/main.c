// Lagoon for Nintendo DS (libnds / BlocksDS)
// Tap the touch screen: fish get scared and scatter.
// Hold your finger down: after a moment the fish gather and circle around it.

#include <nds.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 256
#define H 192
#define NFISH 12
#define HIST 28
#define NRIP 12
#define R_SCARE 90
#define R_GATHER 130
#define GATHER_FRAMES 45

#define C(r, g, b) (RGB15(r, g, b) | BIT(15))

typedef struct {
    int x, y, vx, vy;
    int wx, wy;
    int spd;
    int scare, fx, fy;
    u16 c1, c2;
    int hx[HIST], hy[HIST], hi;
} Fish;

typedef struct { int x, y, r, on; } Ripple;

static u16 bg[W * H];
static u16 buf[W * H];
static Fish fish[NFISH];
static Ripple rip[NRIP];

static const u16 pal[6][2] = {
    { C(31, 15, 2), C(31, 30, 28) },
    { C(29, 5, 3),  C(31, 30, 28) },
    { C(31, 24, 4), C(31, 22, 3)  },
    { C(31, 15, 2), C(31, 15, 2)  },
    { C(31, 30, 28), C(31, 15, 2) },
    { C(27, 3, 6),  C(31, 24, 4)  },
};

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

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

static void make_bg(void) {
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int s = (x * 3 + y * 2) % 40;
            int tri = s < 20 ? s : 40 - s;
            int bright = tri / 8;
            int r = 4 - y * 3 / H;
            int g = 21 - y * 9 / H + bright;
            int b = 28 - y * 7 / H + bright;
            bg[y * W + x] = C(clampi(r, 0, 31), clampi(g, 0, 31), clampi(b, 0, 31));
        }
    }
    static const int rocks[][3] = {
        { 58, 150, 15 }, { 80, 158, 10 }, { 40, 160, 9 },
        { 205, 50, 13 }, { 222, 64, 8 }, { 188, 66, 7 },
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

static void setlen(int *x, int *y, int len) {
    int l = sqrt32((*x) * (*x) + (*y) * (*y));
    if (l == 0) { *x = len; *y = 0; return; }
    *x = (*x) * len / l;
    *y = (*y) * len / l;
}

static void init_fish(void) {
    for (int i = 0; i < NFISH; i++) {
        Fish *f = &fish[i];
        f->x = (20 + rand() % 216) << 8;
        f->y = (20 + rand() % 152) << 8;
        f->spd = 130 + rand() % 150;
        f->wx = (rand() % 513) - 256;
        f->wy = (rand() % 513) - 256;
        setlen(&f->wx, &f->wy, f->spd);
        f->vx = f->wx; f->vy = f->wy;
        f->scare = 0; f->fx = 0; f->fy = 0;
        f->c1 = pal[i % 6][0]; f->c2 = pal[i % 6][1];
        for (int k = 0; k < HIST; k++) { f->hx[k] = f->x >> 8; f->hy[k] = f->y >> 8; }
        f->hi = 0;
    }
}

static void add_ripple(int x, int y) {
    for (int i = 0; i < NRIP; i++)
        if (!rip[i].on) { rip[i].x = x; rip[i].y = y; rip[i].r = 2; rip[i].on = 1; return; }
}

static void scare_fish(int tx, int ty) {
    for (int i = 0; i < NFISH; i++) {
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

static void rotate_wander(Fish *f) {
    int e = (rand() % 21) - 10;
    int nx = f->wx - ((f->wy * e) >> 8);
    int ny = f->wy + ((f->wx * e) >> 8);
    f->wx = nx; f->wy = ny;
    setlen(&f->wx, &f->wy, f->spd);
}

static void update_fish(int hold, int tx, int ty) {
    for (int i = 0; i < NFISH; i++) {
        Fish *f = &fish[i];
        int px = f->x >> 8, py = f->y >> 8;

        if (f->scare > 0) {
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
            if (hold >= GATHER_FRAMES) {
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

        px = f->x >> 8; py = f->y >> 8;
        f->hi = (f->hi + 1) % HIST;
        f->hx[f->hi] = px;
        f->hy[f->hi] = py;
    }
}

static void render(int t) {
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

    static const int segoff[6] = { 0, 5, 10, 15, 20, 26 };
    static const int segr[6]   = { 3, 3, 3, 2, 2, 1 };

    for (int i = 0; i < NFISH; i++) {
        Fish *f = &fish[i];
        for (int k = 0; k < 6; k++) {
            int idx = (f->hi - segoff[k] + HIST) % HIST;
            shadow_circle(buf, f->hx[idx] + 3, f->hy[idx] + 4, segr[k], 5);
        }
    }
    for (int i = 0; i < NFISH; i++) {
        Fish *f = &fish[i];
        for (int k = 5; k >= 0; k--) {
            int idx = (f->hi - segoff[k] + HIST) % HIST;
            fill_circle(buf, f->hx[idx], f->hy[idx], segr[k], (k & 1) ? f->c2 : f->c1);
        }
    }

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

int main(void) {
    videoSetMode(MODE_5_2D);
    videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);
    int bgTop = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    int bgBot = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);

    srand(time(NULL));
    make_bg();
    init_fish();

    touchPosition touch;
    int hold = 0, t = 0, tx = W / 2, ty = H / 2;

    while (1) {
        scanKeys();
        int down = keysDown(), held = keysHeld();

        if (held & KEY_TOUCH) {
            touchRead(&touch);
            tx = touch.px; ty = touch.py;
            if (down & KEY_TOUCH) {
                hold = 1;
                scare_fish(tx, ty);
                add_ripple(tx, ty);
            } else {
                hold++;
                if (hold % 20 == 0) add_ripple(tx, ty);
            }
        } else {
            if (hold > 0) {
                for (int i = 0; i < NFISH; i++) {
                    fish[i].wx = fish[i].vx; fish[i].wy = fish[i].vy;
                    setlen(&fish[i].wx, &fish[i].wy, fish[i].spd);
                }
            }
            hold = 0;
        }

        if (t % 160 == 0) add_ripple(rand() % W, rand() % H);

        update_fish(hold, tx, ty);
        render(t);
        t++;

        swiWaitForVBlank();
        DC_FlushRange(buf, W * H * 2);
        dmaCopy(buf, bgGetGfxPtr(bgTop), W * H * 2);
        dmaCopy(buf, bgGetGfxPtr(bgBot), W * H * 2);
    }
    return 0;
}
