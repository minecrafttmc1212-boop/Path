#pragma once
// Logika murni (tanpa API game) supaya bisa dites di PC
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

struct RainCfg {
    int   droplets = 1, puddles = 1, pavement = 0;
    float drop_rate = 7.f;        // tetes baru per detik saat hujan deras
    int   max_drops = 32;         // maks 64
    float puddle_density = 0.22f; // peluang tiap sel 6 m punya becekan
    float puddle_size = 1.0f;     // pengali ukuran
    float fill_sec = 25.f;        // detik hujan deras sampai becekan penuh
    float dry_sec = 240.f;        // detik setelah hujan sampai becekan kering
    float draw_dist = 45.f;
    float screen_w = 0.f, screen_h = 0.f;
};

static inline float Clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
static inline float Rnd() { return rand() / (float)RAND_MAX; }

struct Wetness {
    float w = 0.f;
    void Update(float dt, float rain, const RainCfg& c) {
        if (rain > 0.1f) w += dt * rain / c.fill_sec; else w -= dt / c.dry_sec;
        w = Clamp01(w);
    }
};

// ---------- tetesan di layar ----------
struct Drop { float x, y, r, age, life, delay, vy, trail; bool on, slide; };
struct Droplets {
    Drop d[64] = {};
    float acc = 0.f;
    void Update(float dt, float rain, float W, float H, const RainCfg& c) {
        int maxd = c.max_drops > 64 ? 64 : c.max_drops;
        acc += dt * c.drop_rate * rain;
        while (acc >= 1.f) {
            acc -= 1.f;
            for (int i = 0; i < maxd; ++i) if (!d[i].on) {
                Drop& n = d[i];
                n.on = true; n.age = 0.f; n.life = 4.f + 5.f * Rnd();
                n.x = Rnd() * W; n.y = Rnd() * H;
                n.r = H * (0.005f + 0.011f * Rnd() * Rnd() + 0.003f * Rnd());
                n.slide = Rnd() < 0.55f; n.delay = 0.8f + 2.5f * Rnd();
                n.vy = 0.f; n.trail = 0.f;
                break;
            }
        }
        for (int i = 0; i < 64; ++i) {
            Drop& p = d[i]; if (!p.on) continue;
            p.age += dt;
            if (p.age >= p.life) { p.on = false; continue; }
            if (p.slide && p.age > p.delay) {
                p.vy += 0.06f * H * dt; if (p.vy > 0.22f * H) p.vy = 0.22f * H;
                p.y += p.vy * dt; p.trail += p.vy * dt;
                if (p.trail > 0.10f * H) p.trail = 0.10f * H;
                p.r *= 1.f - 0.04f * dt;
                if (p.y - p.trail > H) p.on = false;
            }
        }
    }
    static float Alpha(const Drop& p) {
        float in = p.age / 0.25f, out = (p.life - p.age) / 1.0f;
        return Clamp01(in < out ? in : out);
    }
};

// ---------- becekan ----------
struct Puddle { float x, y, z, R, p1, p2, t; };
static inline uint32_t H32(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16);
}
static inline float HF(uint32_t h, int sh) { return ((h >> sh) & 255) / 255.f; }
static const float CELL = 6.f;

static inline bool CellPuddle(int ix, int iy, const RainCfg& c, Puddle& p) {
    uint32_t h = H32(ix, iy);
    if (HF(h, 0) > c.puddle_density) return false;
    uint32_t g = H32(iy + 7919, ix - 104729);
    p.x = (ix + 0.15f + 0.7f * HF(h, 8)) * CELL;
    p.y = (iy + 0.15f + 0.7f * HF(h, 16)) * CELL;
    p.R = c.puddle_size * (0.9f + 1.9f * HF(g, 0));
    p.p1 = HF(g, 8) * 6.2832f; p.p2 = HF(g, 16) * 6.2832f;
    p.t = HF(g, 24) * 0.6f; // makin kecil = makin cepat muncul
    p.z = 0.f;
    return true;
}
static inline float PuddleScale(float wet, float t) { return Clamp01((wet - t) / 0.35f); }
static inline float EdgeRadius(const Puddle& p, float th, float s) {
    return p.R * s * (1.f + 0.18f * sinf(2.f * th + p.p1) + 0.10f * sinf(3.f * th + p.p2));
}
