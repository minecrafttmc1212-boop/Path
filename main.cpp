#include <mod/amlmod.h>
#include <android/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "rain.h"

MYMOD(net.rmz.realisticrain, RMZREALICTISRAIN, 1.0, RMZ)
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "RMZRAIN", __VA_ARGS__)

#ifdef AML32
  #define OFF_PLACE  0x04   // CPlaceable::m_placement.pos
  #define OFF_MATRIX 0x14   // CPlaceable::m_matrix
#else
  #define OFF_PLACE  0x08
  #define OFF_MATRIX 0x18
#endif

struct V3 { float x, y, z; };
struct Rect { float l, t, r, b; };
struct Rgba { uint8_t r, g, b, a; };
struct Im3DV { float x, y, z, nx, ny, nz; uint32_t col; float u, v; };

// ---- fungsi & data game (semua opsional; fitur mati kalau simbol tidak ada) ----
static void  (*DrawRect)(const Rect&, const Rgba&);
static bool  (*ProbeV)(const V3&, float, void*, void**, bool, bool, bool, bool, bool, bool, void*);
static void* (*FindPlayerPed)(int);
static void* (*Im3DTransform)(Im3DV*, unsigned, void*, unsigned);
static int   (*Im3DRender)(int, uint16_t*, int);
static int   (*Im3DEnd)();
static int   (*RsSet)(int, void*);
static void  (*HudDraw)();
static void  (*EffectsRender)();
static float* gRain; static unsigned* gTime; static int* gArea; static uint8_t* gHour;

static RainCfg cfg; static Wetness wet; static Droplets drops;
static float scrW, scrH, rain;
static unsigned lastTick;
static Puddle pud[128]; static int npud; static V3 cacheAt; static bool cached;
static bool canDrops, canPuddles;

static void LoadIni() {
    FILE* f = fopen("/sdcard/Android/data/com.rockstargames.gtasa/files/RMZREALICTISRAIN.ini", "r");
    if (!f) { LOG("ini tidak ada, pakai default"); return; }
    char line[128], k[32]; float v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, " %31[a-z_] = %f", k, &v) != 2) continue;
        if (!strcmp(k, "droplets")) cfg.droplets = (int)v;
        else if (!strcmp(k, "puddles")) cfg.puddles = (int)v;
        else if (!strcmp(k, "pavement")) cfg.pavement = (int)v;
        else if (!strcmp(k, "drop_rate")) cfg.drop_rate = v;
        else if (!strcmp(k, "max_drops")) cfg.max_drops = (int)v;
        else if (!strcmp(k, "puddle_density")) cfg.puddle_density = v;
        else if (!strcmp(k, "puddle_size")) cfg.puddle_size = v;
        else if (!strcmp(k, "fill_sec")) cfg.fill_sec = v > 1 ? v : 1;
        else if (!strcmp(k, "dry_sec")) cfg.dry_sec = v > 1 ? v : 1;
        else if (!strcmp(k, "draw_dist")) cfg.draw_dist = v;
        else if (!strcmp(k, "screen_w")) cfg.screen_w = v;
        else if (!strcmp(k, "screen_h")) cfg.screen_h = v;
    }
    fclose(f);
}

static bool PlayerPos(V3& p) {
    char* ped = (char*)FindPlayerPed(0);
    if (!ped) return false;
    char* m = *(char**)(ped + OFF_MATRIX);
    const float* f = m ? (const float*)(m + 0x30) : (const float*)(ped + OFF_PLACE);
    if (!(fabsf(f[0]) < 20000.f && fabsf(f[1]) < 20000.f && fabsf(f[2]) < 2000.f)) return false;
    p = { f[0], f[1], f[2] };
    return true;
}

static void Rebuild(const V3& p) {
    npud = 0; cacheAt = p; cached = true;
    int cx = (int)floorf(p.x / CELL), cy = (int)floorf(p.y / CELL);
    int n = (int)ceilf(cfg.draw_dist / CELL) + 1;
    for (int ix = cx - n; ix <= cx + n && npud < 128; ++ix)
        for (int iy = cy - n; iy <= cy + n && npud < 128; ++iy) {
            Puddle q;
            if (!CellPuddle(ix, iy, cfg, q)) continue;
            float dx = q.x - p.x, dy = q.y - p.y;
            if (dx * dx + dy * dy > cfg.draw_dist * cfg.draw_dist) continue;
            alignas(8) uint8_t col[64] = {};
            void* ent = nullptr;
            V3 o = { q.x, q.y, p.z + 6.f };
            if (!ProbeV(o, p.z - 20.f, col, &ent, true, false, false, false, false, false, nullptr)) continue;
            const float* pos = (const float*)col; const float* nrm = (const float*)(col + 0x10);
            uint8_t sa = col[0x20], sb = col[0x23];
            auto road = [&](uint8_t s) { return (s >= 1 && s <= 3) || (cfg.pavement && (s == 4 || s == 5)); };
            if (!(road(sa) || road(sb))) continue;
            if (nrm[2] < 0.97f || nrm[2] > 1.01f) continue;
            if (fabsf(pos[2] - p.z) > 8.f) continue;
            q.z = pos[2] + 0.06f;
            pud[npud++] = q;
        }
}

static void Tick() {
    unsigned now = *gTime;
    if (!lastTick) { lastTick = now; return; }
    if (now == lastTick) return;
    float dt = (now - lastTick) / 1000.f; lastTick = now;
    if (dt < 0.f || dt > 0.2f) dt = 0.016f;
    rain = gRain ? Clamp01(*gRain) : 0.f;
    wet.Update(dt, rain, cfg);
    bool outside = !(gArea && *gArea != 0);
    if (canDrops && outside) drops.Update(dt, rain, scrW, scrH, cfg);
    if (canPuddles && outside && wet.w > 0.05f) {
        V3 p;
        if (PlayerPos(p)) {
            float dx = p.x - cacheAt.x, dy = p.y - cacheAt.y;
            if (!cached || dx * dx + dy * dy > 100.f) Rebuild(p);
        }
    }
}

// ---------- gambar tetesan di layar ----------
static void DrawDrop(const Drop& d, float a) {
    float rx = d.r, ry = d.r * 1.3f;
    if (d.trail > 2.f) {
        Rect t = { d.x - rx * 0.4f, d.y - d.trail, d.x + rx * 0.4f, d.y };
        Rgba c = { 190, 215, 240, (uint8_t)(22 * a) }; DrawRect(t, c);
    }
    static const float wd[5] = { 0.6f, 0.9f, 1.f, 0.9f, 0.6f };
    float sh = ry * 0.4f;
    for (int k = -2; k <= 2; ++k) {
        float cy = d.y + k * sh, w = rx * wd[k + 2];
        Rect s = { d.x - w, cy - sh * 0.5f, d.x + w, cy + sh * 0.5f };
        Rgba c = (k >= 1) ? Rgba{ 60, 85, 115, (uint8_t)(50 * a) } : Rgba{ 190, 212, 235, (uint8_t)(36 * a) };
        DrawRect(s, c);
    }
    Rect h = { d.x - rx * 0.5f, d.y - ry * 0.6f, d.x - rx * 0.15f, d.y - ry * 0.3f };
    Rgba hc = { 255, 255, 255, (uint8_t)(130 * a) }; DrawRect(h, hc);
}
static void DrawDroplets() {
    if (!canDrops || (gArea && *gArea != 0)) return;
    for (int i = 0; i < 64; ++i) if (drops.d[i].on) DrawDrop(drops.d[i], Droplets::Alpha(drops.d[i]));
}

// ---------- gambar becekan di jalan ----------
static float DayLight() {
    if (!gHour) return 1.f;
    float h = *gHour;
    if (h < 5.f || h >= 21.f) return 0.35f;
    if (h < 7.f) return 0.35f + 0.65f * (h - 5.f) / 2.f;
    if (h >= 19.f) return 1.f - 0.65f * (h - 19.f) / 2.f;
    return 1.f;
}
static inline uint32_t Col(float r, float g, float b, float a) {
    auto c = [](float v) { return (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
    return c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
}
static void DrawPuddles() {
    if (!canPuddles || npud == 0 || wet.w < 0.05f || (gArea && *gArea != 0)) return;
    V3 p; if (!PlayerPos(p)) return;
    RsSet(1, nullptr);               // tanpa tekstur
    RsSet(12, (void*)1);             // vertex alpha
    RsSet(10, (void*)5); RsSet(11, (void*)6); // src alpha / inv src alpha
    RsSet(6, (void*)1); RsSet(8, nullptr);    // z-test on, z-write off
    RsSet(20, (void*)1);             // tanpa culling
    const float light = DayLight();
    const float tm = *gTime / 1000.f;
    const int N = 16;
    static Im3DV v[128]; static uint16_t idx[512];
    for (int i = 0; i < npud; ++i) {
        const Puddle& q = pud[i];
        float s = PuddleScale(wet.w, q.t); if (s < 0.03f) continue;
        float dx = q.x - p.x, dy = q.y - p.y, d2 = (dx * dx + dy * dy) / (cfg.draw_dist * cfg.draw_dist);
        float fade = 1.f - d2; if (fade <= 0.f) continue;
        int nv = 0, ni = 0;
        auto put = [&](float x, float y, uint32_t c) { v[nv++] = { x, y, q.z, 0, 0, 1, c, 0, 0 }; };
        // badan becekan: titik tengah + cincin dalam (pekat) + cincin luar (transparan)
        put(q.x, q.y, Col(75 * light, 98 * light, 122 * light, 85 * fade * s));
        for (int k = 0; k < N; ++k) { float th = k * 6.2832f / N, r = EdgeRadius(q, th, s) * 0.82f;
            put(q.x + cosf(th) * r, q.y + sinf(th) * r, Col(52 * light, 70 * light, 90 * light, 105 * fade * s)); }
        for (int k = 0; k < N; ++k) { float th = k * 6.2832f / N, r = EdgeRadius(q, th, s);
            put(q.x + cosf(th) * r, q.y + sinf(th) * r, Col(45 * light, 60 * light, 78 * light, 0)); }
        for (int k = 0; k < N; ++k) { int a = 1 + k, b = 1 + (k + 1) % N, c = 1 + N + k, e = 1 + N + (k + 1) % N;
            idx[ni++] = 0; idx[ni++] = a; idx[ni++] = b;
            idx[ni++] = a; idx[ni++] = c; idx[ni++] = e; idx[ni++] = a; idx[ni++] = e; idx[ni++] = b; }
        // riak air saat hujan
        if (rain > 0.1f && s > 0.4f) for (int ring = 0; ring < 2; ++ring) {
            float cyc = tm * 0.9f + ring * 0.5f + q.t; float ph = cyc - floorf(cyc); int id = (int)floorf(cyc);
            float ang = q.p1 * (id + 1) * 1.7f + ring * 2.1f;
            float cx = q.x + cosf(ang) * q.R * s * 0.35f, cy = q.y + sinf(ang) * q.R * s * 0.35f;
            float r0 = q.R * s * 0.5f * ph, r1 = r0 + 0.10f;
            uint32_t c = Col(205 * light, 220 * light, 235 * light, 95 * (1.f - ph) * fade * rain);
            int base = nv;
            for (int k = 0; k < N; ++k) { float th = k * 6.2832f / N;
                put(cx + cosf(th) * r0, cy + sinf(th) * r0, c); put(cx + cosf(th) * r1, cy + sinf(th) * r1, c); }
            for (int k = 0; k < N; ++k) { int a = base + 2 * k, b = base + 2 * k + 1, e = base + 2 * ((k + 1) % N), f = e + 1;
                idx[ni++] = a; idx[ni++] = b; idx[ni++] = e; idx[ni++] = b; idx[ni++] = f; idx[ni++] = e; }
        }
        if (Im3DTransform(v, nv, nullptr, 1)) { Im3DRender(3 /* trilist */, idx, ni); Im3DEnd(); }
    }
    RsSet(8, (void*)1); RsSet(20, (void*)2);
}

// ---------- hook ----------
static void MyHud() { Tick(); DrawDroplets(); HudDraw(); }
static void MyEffects() { EffectsRender(); Tick(); DrawPuddles(); }

template<class T> static bool Sym(void* h, T& out, const char* name, bool must = true) {
    out = (T)aml->GetSym(h, name);
    if (!out && must) LOG("simbol hilang: %s", name);
    return out != nullptr;
}

extern "C" void OnModLoad() {
    void* h = aml->GetLibHandle("libGTASA.so");
    if (!h) { LOG("libGTASA.so tidak ditemukan"); return; }
    LoadIni();
    bool core = Sym(h, gRain, "_ZN8CWeather4RainE") & Sym(h, gTime, "_ZN6CTimer22m_snTimeInMillisecondsE");
    if (!core) { LOG("dibatalkan: data cuaca/timer tidak ada"); return; }
    Sym(h, gArea, "_ZN5CGame8currAreaE", false);
    Sym(h, gHour, "_ZN6CClock18ms_nGameClockHoursE", false);

    // tetesan di layar
    scrW = cfg.screen_w; scrH = cfg.screen_h;
    if (scrW <= 0.f) {
        int* rs = (int*)aml->GetSym(h, "RsGlobal");
        for (int i = 1; rs && i < 10; ++i)
            if (rs[i] >= 480 && rs[i] <= 5000 && rs[i + 1] >= 240 && rs[i + 1] <= 3000 && rs[i] > rs[i + 1]) { scrW = rs[i]; scrH = rs[i + 1]; break; }
    }
    void* hud = nullptr;
    bool okHud = Sym(h, DrawRect, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA") &
                 (Sym(h, hud, "_ZN4CHud4DrawEv", false) || Sym(h, hud, "_Z13Render2dStuffv"));
    canDrops = cfg.droplets && okHud && scrW > 0.f;
    LOG("layar %.0fx%.0f, tetesan %s", scrW, scrH, canDrops ? "AKTIF" : "mati");

    // becekan
    void* fx = nullptr;
    bool okP = Sym(h, FindPlayerPed, "_Z13FindPlayerPedi") &
               Sym(h, ProbeV, "_ZN6CWorld19ProcessVerticalLineERK7CVectorfR9CColPointRP7CEntitybbbbbbP15CStoredCollPoly") &
               Sym(h, Im3DTransform, "_Z15RwIm3DTransformP12RwIm3DVertexjP11RwMatrixTagj") &
               Sym(h, Im3DRender, "_Z28RwIm3DRenderIndexedPrimitive15RwPrimitiveTypePti") &
               Sym(h, Im3DEnd, "_Z10RwIm3DEndv") &
               Sym(h, RsSet, "_Z16RwRenderStateSet13RwRenderStatePv") &
               (Sym(h, fx, "_Z13RenderEffectsv", false) || Sym(h, fx, "_ZN8CWeather17RenderRainStreaksEv"));
    canPuddles = cfg.puddles && okP;
    LOG("becekan %s", canPuddles ? "AKTIF" : "mati");

    if (canDrops) aml->Hook(hud, (void*)MyHud, (void**)&HudDraw);
    if (canPuddles) aml->Hook(fx, (void*)MyEffects, (void**)&EffectsRender);
    LOG("siap");
}
