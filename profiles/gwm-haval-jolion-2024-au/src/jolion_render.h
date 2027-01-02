#ifndef JOLION_RENDER_H
#define JOLION_RENDER_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RX_W 1920
#define RX_H 720

/* Scale from the 800x480 reference design (Lexus RX350 profile) to 1920x720 for incidental
 * pixel literals (spinner/ring radii, text offsets). Layout constants below are explicit values. */
#define RX_K 1.45f

enum AssetId {
    AS_BRAND_EMBLEM = 0,
    AS_BT_IDLE      = 1,
    AS_BT_PAIRING   = 2,
    AS_CP_44        = 3,
    AS_CP_38        = 4,
    AS_AA_42        = 5,
    AS_AA_36        = 6,
    AS_PLUS_36      = 7,
    AS_PLUS_32      = 8,
    AS_LBL_ADD_NEW  = 9,
    AS_LBL_PAIRING  = 10,
    AS_LBL_TIMEOUT  = 11,
    AS_LBL_CP       = 12,
    AS_LBL_AA       = 13,
    AS_CP_54        = 14,
    AS_AA_50        = 15,
    AS_LBL_DELETE   = 16,
    AS_LBL_OEM_BACK = 17,
    AS_COUNT        = 18
};

typedef struct __attribute__((packed)) {
    uint32_t off;
    uint16_t w;
    uint16_t h;
    uint32_t byte_len;
} AssetEntry;

typedef struct __attribute__((packed)) {
    uint32_t magic; /* 'RXAS' */
    uint32_t count;
} AssetHeader;

typedef struct __attribute__((packed)) {
    uint32_t magic; /* 'RXFN' */
    uint32_t count;
    uint16_t line_height;
    uint16_t ascent;
} FontHeader;

typedef struct __attribute__((packed)) {
    uint32_t codepoint;
    uint32_t data_off;
    int16_t  xoff;
    int16_t  yoff;
    uint8_t  w;
    uint8_t  h;
    uint8_t  advance;
    uint8_t  pad;
} GlyphEntry;

typedef struct {
    uint8_t *asset_buf;
    size_t   asset_size;
    uint32_t asset_count;
    const AssetEntry *assets;

    uint8_t *font_buf;
    size_t   font_size;
    uint32_t glyph_count;
    const GlyphEntry *glyphs;
} RxResources;

enum RowKind {
    ROW_FALLBACK_CP = 0,
    ROW_FALLBACK_AA = 1,
    ROW_DEVICE_CP   = 2,
    ROW_DEVICE_AA   = 3,
    ROW_ADD_NEW     = 4
};

typedef struct {
    int  kind;
    char mac[16];
    char name[96];
} MenuRow;

/* Shared 1920x720 layout geometry for BOTH rendering and touchscreen hit-testing */
typedef struct {
    float stage_x;
    float stage_w;
    float row_h;
    float gap;
    float radius;
    float start_y;
    int   is_fallback2;
} RxLayout;

/* Brand emblem direct-touch OEM return zone (Option A: zero text, frosted feedback on press) */
#define RX_LOGO_X      260.0f  /* emblem sprite 240x174 -> brand column centre x = 380 */
#define RX_LOGO_Y      240.0f
#define RX_BT_Y        458.0f  /* BT name tag sprite 261x35, x = 380 - 130 */
#define RX_BT_X        250.0f

#define RX_OEM_CARD_X  216.0f
#define RX_OEM_CARD_Y  205.0f
#define RX_OEM_CARD_W  328.0f
#define RX_OEM_CARD_H  244.0f
#define RX_OEM_CARD_R  46.0f

/* Hit-test return codes */
#define RX_HIT_NONE     (-1)
#define RX_HIT_OEM_BACK (-2)

static inline void rx_compute_layout(const MenuRow *rows, int row_count, RxLayout *out) {
    int is_fb2 = (row_count == 2 && rows && rows[0].kind == ROW_FALLBACK_CP);
    out->is_fallback2 = is_fb2;
    out->row_h   = is_fb2 ? 151.0f : (row_count <= 3 ? 118.0f : 102.0f);
    out->gap     = is_fb2 ? 26.0f  : (row_count <= 3 ? 20.0f : 17.0f);
    out->radius  = is_fb2 ? 35.0f  : (row_count <= 3 ? 29.0f : 26.0f);
    out->stage_x = is_fb2 ? 812.0f : 780.0f;  /* divider at x = 700 */
    out->stage_w = is_fb2 ? 956.0f : 1020.0f;
    float total_h = (float)row_count * out->row_h + (float)(row_count > 0 ? row_count - 1 : 0) * out->gap;
    out->start_y = ((float)RX_H - total_h) * 0.5f;
}

static inline int rx_hit_test(int x, int y, const MenuRow *rows, int row_count) {
    /* Tapping the brand emblem returns directly to the OEM head unit UI */
    if ((float)x >= RX_OEM_CARD_X - 9.0f && (float)x <= RX_OEM_CARD_X + RX_OEM_CARD_W + 9.0f &&
        (float)y >= RX_OEM_CARD_Y - 9.0f && (float)y <= RX_OEM_CARD_Y + RX_OEM_CARD_H + 9.0f) {
        return RX_HIT_OEM_BACK;
    }
    if (row_count <= 0) return RX_HIT_NONE;
    RxLayout lay;
    rx_compute_layout(rows, row_count, &lay);
    if ((float)x < lay.stage_x - 12.0f || (float)x > lay.stage_x + lay.stage_w + 12.0f) {
        return RX_HIT_NONE;
    }
    float half_gap = lay.gap * 0.5f;
    for (int i = 0; i < row_count; i++) {
        float ry = lay.start_y + (float)i * (lay.row_h + lay.gap);
        if ((float)y >= ry - half_gap && (float)y <= ry + lay.row_h + half_gap) {
            return i;
        }
    }
    return RX_HIT_NONE;
}

static uint8_t *rx_slurp(const char *path, size_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || sz > 8 * 1024 * 1024) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    if (out_sz) *out_sz = (size_t)sz;
    return buf;
}

static void rx_free_resources(RxResources *r) {
    if (!r) return;
    free(r->asset_buf);
    free(r->font_buf);
    memset(r, 0, sizeof(*r));
}

static int rx_load_resources(RxResources *r, const char *asset_path, const char *font_path) {
    memset(r, 0, sizeof(*r));
    r->asset_buf = rx_slurp(asset_path, &r->asset_size);
    if (!r->asset_buf || r->asset_size < sizeof(AssetHeader)) goto fail;
    const AssetHeader *ah = (const AssetHeader *)r->asset_buf;
    if (memcmp(&ah->magic, "RXAS", 4) != 0 || ah->count < AS_COUNT || ah->count > 256) goto fail;
    size_t asset_tbl_end = sizeof(AssetHeader) + (size_t)ah->count * sizeof(AssetEntry);
    if (asset_tbl_end > r->asset_size) goto fail;
    r->asset_count = ah->count;
    r->assets = (const AssetEntry *)(r->asset_buf + sizeof(AssetHeader));
    for (uint32_t i = 0; i < r->asset_count; i++) {
        AssetEntry e = r->assets[i];
        size_t need = (size_t)e.w * (size_t)e.h * 4u;
        if (e.w == 0 || e.h == 0 || e.w > RX_W || e.h > RX_H) goto fail;
        if (e.byte_len < need || (size_t)e.off > r->asset_size || need > r->asset_size - (size_t)e.off) goto fail;
    }

    r->font_buf = rx_slurp(font_path, &r->font_size);
    if (!r->font_buf || r->font_size < sizeof(FontHeader)) goto fail;
    const FontHeader *fh = (const FontHeader *)r->font_buf;
    if (memcmp(&fh->magic, "RXFN", 4) != 0 || fh->count == 0 || fh->count > 65536) goto fail;
    size_t font_tbl_end = sizeof(FontHeader) + (size_t)fh->count * sizeof(GlyphEntry);
    if (font_tbl_end > r->font_size) goto fail;
    r->glyph_count = fh->count;
    r->glyphs = (const GlyphEntry *)(r->font_buf + sizeof(FontHeader));
    for (uint32_t i = 0; i < r->glyph_count; i++) {
        GlyphEntry g = r->glyphs[i];
        if (i > 0 && g.codepoint <= r->glyphs[i - 1].codepoint) goto fail;
        size_t need = ((size_t)g.w * (size_t)g.h + 1u) / 2u;
        if ((size_t)g.data_off > r->font_size || need > r->font_size - (size_t)g.data_off) goto fail;
    }
    return 0;

fail:
    rx_free_resources(r);
    return -1;
}

static inline void rx_blend_pixel_premul(uint8_t *dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa, uint8_t scale) {
    if (sa == 0 || scale == 0) return;
    unsigned a = ((unsigned)sa * (unsigned)scale + 127u) / 255u;
    if (a == 0) return;
    unsigned r = ((unsigned)sr * (unsigned)scale + 127u) / 255u;
    unsigned g = ((unsigned)sg * (unsigned)scale + 127u) / 255u;
    unsigned b = ((unsigned)sb * (unsigned)scale + 127u) / 255u;
    unsigned inv = 255u - a;
    unsigned dr = r + ((unsigned)dst[0] * inv + 127u) / 255u;
    unsigned dg = g + ((unsigned)dst[1] * inv + 127u) / 255u;
    unsigned db = b + ((unsigned)dst[2] * inv + 127u) / 255u;
    dst[0] = (uint8_t)(dr > 255u ? 255u : dr);
    dst[1] = (uint8_t)(dg > 255u ? 255u : dg);
    dst[2] = (uint8_t)(db > 255u ? 255u : db);
    dst[3] = 255;
}

static inline void rx_blend_color(uint8_t *dst, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t alpha) {
    if (alpha == 0) return;
    unsigned a = alpha;
    unsigned inv = 255u - a;
    dst[0] = (uint8_t)(((unsigned)cr * a + (unsigned)dst[0] * inv + 127u) / 255u);
    dst[1] = (uint8_t)(((unsigned)cg * a + (unsigned)dst[1] * inv + 127u) / 255u);
    dst[2] = (uint8_t)(((unsigned)cb * a + (unsigned)dst[2] * inv + 127u) / 255u);
    dst[3] = 255;
}

static inline void rx_blend_white(uint8_t *dst, uint8_t alpha) {
    rx_blend_color(dst, 255, 255, 255, alpha);
}

static void rx_blit_sprite(uint8_t *canvas, const RxResources *res, int id, int dx, int dy, uint8_t alpha_scale) {
    if (id < 0 || (uint32_t)id >= res->asset_count) return;
    AssetEntry e = res->assets[id];
    const uint8_t *src = res->asset_buf + e.off;
    int sw = e.w, sh = e.h;
    for (int y = 0; y < sh; y++) {
        int cy = dy + y;
        if (cy < 0 || cy >= RX_H) continue;
        const uint8_t *srow = src + (size_t)y * (size_t)sw * 4;
        uint8_t *drow = canvas + (size_t)cy * RX_W * 4;
        for (int x = 0; x < sw; x++) {
            int cx = dx + x;
            if (cx < 0 || cx >= RX_W) continue;
            const uint8_t *sp = srow + x * 4;
            if (sp[3] == 0) continue;
            rx_blend_pixel_premul(drow + cx * 4, sp[0], sp[1], sp[2], sp[3], alpha_scale);
        }
    }
}

static void rx_draw_divider(uint8_t *canvas, int x, int y0, int y1, float peak_alpha) {
    float mid = 0.5f * (float)(y0 + y1);
    float half = 0.5f * (float)(y1 - y0);
    if (half < 1.0f) return;
    for (int y = y0; y <= y1; y++) {
        if (y < 0 || y >= RX_H) continue;
        float dist = fabsf((float)y - mid) / half;
        float a = (1.0f - dist) * peak_alpha;
        if (a <= 0.0f) continue;
        uint8_t u8 = (uint8_t)(a * 255.0f + 0.5f);
        rx_blend_white(canvas + ((size_t)y * RX_W + (size_t)x) * 4, u8);
    }
}

static void rx_draw_pill_color(uint8_t *canvas, float rx, float ry, float rw, float rh, float rad,
                               float fill_alpha, float border_alpha, float border_w,
                               uint8_t cr, uint8_t cg, uint8_t cb) {
    float cx = rx + rw * 0.5f;
    float cy = ry + rh * 0.5f;
    float bx = rw * 0.5f - rad;
    float by = rh * 0.5f - rad;
    int x0 = (int)floorf(rx - 2.0f);
    int y0 = (int)floorf(ry - 2.0f);
    int x1 = (int)ceilf(rx + rw + 2.0f);
    int y1 = (int)ceilf(ry + rh + 2.0f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= RX_W) x1 = RX_W - 1;
    if (y1 >= RX_H) y1 = RX_H - 1;

    float half_bw = border_w * 0.5f;
    for (int y = y0; y <= y1; y++) {
        float py = fabsf(((float)y + 0.5f) - cy) - by;
        float qy = py > 0.0f ? py : 0.0f;
        uint8_t *drow = canvas + (size_t)y * RX_W * 4;
        for (int x = x0; x <= x1; x++) {
            float px = fabsf(((float)x + 0.5f) - cx) - bx;
            float qx = px > 0.0f ? px : 0.0f;
            float inside = (px > py ? px : py);
            if (inside > 0.0f) inside = 0.0f;
            float sdf = sqrtf(qx * qx + qy * qy) + inside - rad;

            float fa = 0.0f;
            if (sdf < 0.5f) {
                float cov = 0.5f - sdf;
                if (cov > 1.0f) cov = 1.0f;
                fa = cov * fill_alpha;
            }
            float ba = 0.0f;
            float bd = fabsf(sdf) - half_bw;
            if (bd < 0.5f) {
                float cov = 0.5f - bd;
                if (cov > 1.0f) cov = 1.0f;
                ba = cov * border_alpha;
            }
            float a = fa + ba * (1.0f - fa);
            if (a > 0.002f) {
                uint8_t u8 = (uint8_t)(a * 255.0f + 0.5f);
                rx_blend_color(drow + (size_t)x * 4, cr, cg, cb, u8);
            }
        }
    }
}

static void rx_draw_pill(uint8_t *canvas, float rx, float ry, float rw, float rh, float rad,
                         float fill_alpha, float border_alpha, float border_w) {
    rx_draw_pill_color(canvas, rx, ry, rw, rh, rad, fill_alpha, border_alpha, border_w, 255, 255, 255);
}

static void rx_draw_spinner(uint8_t *canvas, float cx, float cy, int phase, float alpha_scale) {
    const float r_in = 4.2f * RX_K;
    const float r_out = 9.0f * RX_K;
    const float half_w = 1.0f * RX_K;
    int x0 = (int)floorf(cx - 13.0f * RX_K), x1 = (int)ceilf(cx + 13.0f * RX_K);
    int y0 = (int)floorf(cy - 13.0f * RX_K), y1 = (int)ceilf(cy + 13.0f * RX_K);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= RX_W) x1 = RX_W - 1;
    if (y1 >= RX_H) y1 = RX_H - 1;

    float cos_t[12], sin_t[12], sp_alpha[12];
    for (int i = 0; i < 12; i++) {
        float ang = (float)i * (6.2831853f / 12.0f);
        cos_t[i] = cosf(ang);
        sin_t[i] = sinf(ang);
        int age = (phase - i + 12) % 12;
        sp_alpha[i] = (0.92f - (float)age * (0.78f / 11.0f)) * alpha_scale;
    }

    for (int y = y0; y <= y1; y++) {
        float dy = ((float)y + 0.5f) - cy;
        uint8_t *drow = canvas + (size_t)y * RX_W * 4;
        for (int x = x0; x <= x1; x++) {
            float dx = ((float)x + 0.5f) - cx;
            float r2 = dx * dx + dy * dy;
            if (r2 < 8.0f * RX_K * RX_K || r2 > 130.0f * RX_K * RX_K) continue;
            float best = 0.0f;
            for (int i = 0; i < 12; i++) {
                float u = dx * sin_t[i] - dy * cos_t[i];
                if (u < r_in - 2.0f * RX_K || u > r_out + 2.0f * RX_K) continue;
                float v = dx * cos_t[i] + dy * sin_t[i];
                float cu = u < r_in ? r_in : (u > r_out ? r_out : u);
                float du = u - cu;
                float d = sqrtf(du * du + v * v) - half_w;
                if (d < 0.6f) {
                    float cov = (0.6f - d) / 1.2f; /* AA edge stays 1 px: do not scale */
                    if (cov > 1.0f) cov = 1.0f;
                    float a = cov * sp_alpha[i];
                    if (a > best) best = a;
                }
            }
            if (best > 0.004f) {
                rx_blend_white(drow + (size_t)x * 4, (uint8_t)(best * 255.0f + 0.5f));
            }
        }
    }
}

static const GlyphEntry *rx_find_glyph(const RxResources *res, uint32_t cp) {
    uint32_t lo = 0, hi = res->glyph_count;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        uint32_t mcp = res->glyphs[mid].codepoint;
        if (mcp == cp) return &res->glyphs[mid];
        if (mcp < cp) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static int rx_utf8_next(const char *s, int *pos, uint32_t *out_cp) {
    const unsigned char *p = (const unsigned char *)s + *pos;
    if (p[0] == 0) return 0;
    if (p[0] < 0x80) {
        *out_cp = p[0];
        *pos += 1;
    } else if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        *out_cp = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
        *pos += 2;
    } else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        *out_cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
        *pos += 3;
    } else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        *out_cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                  ((uint32_t)(p[2] & 0x3F) << 6) | (uint32_t)(p[3] & 0x3F);
        *pos += 4;
    } else {
        *out_cp = 0xFFFD;
        *pos += 1;
    }
    return 1;
}

static void rx_clean_device_name(const char *raw, char *out, size_t out_sz) {
    char tmp[128];
    size_t w = 0;
    int pos = 0;
    uint32_t cp = 0;
    while (rx_utf8_next(raw, &pos, &cp)) {
        if (cp > 0xFFFF || cp < 0x20) continue;
        if (cp == 0xFE0F || cp == 0x200D) continue;
        if (cp < 0x80) {
            if (w + 1 < sizeof(tmp)) tmp[w++] = (char)cp;
        } else if (cp < 0x800) {
            if (w + 2 < sizeof(tmp)) {
                tmp[w++] = (char)(0xC0 | (cp >> 6));
                tmp[w++] = (char)(0x80 | (cp & 0x3F));
            }
        } else {
            if (w + 3 < sizeof(tmp)) {
                tmp[w++] = (char)(0xE0 | (cp >> 12));
                tmp[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                tmp[w++] = (char)(0x80 | (cp & 0x3F));
            }
        }
    }
    tmp[w] = '\0';

    const char *start = tmp;
    while (*start == ' ') start++;
    size_t len = strlen(start);
    while (len > 0 && start[len - 1] == ' ') len--;
    if (out_sz == 0) return;
    if (len >= out_sz) {
        len = out_sz - 1;
        while (len > 0 && (((unsigned char)start[len] & 0xC0u) == 0x80u)) {
            len--;
        }
    }
    memcpy(out, start, len);
    out[len] = '\0';
}

static void rx_draw_glyph(uint8_t *canvas, const RxResources *res, const GlyphEntry *g,
                          int pen_x, int baseline_y, uint8_t alpha_scale) {
    if (!g || g->w == 0 || g->h == 0) return;
    const uint8_t *packed = res->font_buf + g->data_off;
    int idx = 0;
    for (int y = 0; y < g->h; y++) {
        int cy = baseline_y + g->yoff + y;
        if (cy < 0 || cy >= RX_H) { idx += g->w; continue; }
        uint8_t *drow = canvas + (size_t)cy * RX_W * 4;
        for (int x = 0; x < g->w; x++) {
            uint8_t byte = packed[idx >> 1];
            uint8_t v4 = (idx & 1) ? (byte & 0x0F) : (byte >> 4);
            idx++;
            if (v4 == 0) continue;
            int cx = pen_x + g->xoff + x;
            if (cx < 0 || cx >= RX_W) continue;
            unsigned a8 = (unsigned)v4 * 17u;
            uint8_t out_a = (uint8_t)((a8 * (unsigned)alpha_scale + 127u) / 255u);
            rx_blend_white(drow + (size_t)cx * 4, out_a);
        }
    }
}

static void rx_draw_utf8_text(uint8_t *canvas, const RxResources *res, const char *text,
                              int x, int center_y, int max_w, uint8_t alpha_scale) {
    int baseline_y = center_y + (int)(8.0f * RX_K);
    uint32_t cps[96];
    int count = 0;
    int pos = 0;
    uint32_t cp = 0;
    while (count < 95 && rx_utf8_next(text, &pos, &cp)) {
        if (cp > 0xFFFF || cp < 0x20) continue;
        cps[count++] = cp;
    }

    const GlyphEntry *qmark = rx_find_glyph(res, '?');
    int total_w = 0;
    for (int i = 0; i < count; i++) {
        const GlyphEntry *g = rx_find_glyph(res, cps[i]);
        if (!g) g = qmark;
        total_w += g ? (int)g->advance : (int)(12.0f * RX_K);
    }

    const GlyphEntry *ell = rx_find_glyph(res, 0x2026);
    int ell_w = ell ? (int)ell->advance : (int)(18.0f * RX_K);
    int need_ell = (total_w > max_w);
    int limit_w = need_ell ? (max_w - ell_w) : max_w;

    int pen_x = x;
    for (int i = 0; i < count; i++) {
        const GlyphEntry *g = rx_find_glyph(res, cps[i]);
        if (!g) g = qmark;
        int adv = g ? (int)g->advance : (int)(12.0f * RX_K);
        if (pen_x - x + adv > limit_w) break;
        if (g) rx_draw_glyph(canvas, res, g, pen_x, baseline_y, alpha_scale);
        pen_x += adv;
    }
    if (need_ell && ell) {
        rx_draw_glyph(canvas, res, ell, pen_x, baseline_y, alpha_scale);
    }
}

static inline float rx_sample_glyph_alpha(const RxResources *res, const GlyphEntry *g, float sx, float sy) {
    if (sx < -0.5f || sy < -0.5f || sx > (float)g->w - 0.5f || sy > (float)g->h - 0.5f) return 0.0f;
    int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
    float fx = sx - (float)x0, fy = sy - (float)y0;
    const uint8_t *packed = res->font_buf + g->data_off;
    float s = 0.0f;
    for (int dy = 0; dy <= 1; dy++) {
        int yy = y0 + dy;
        if (yy < 0 || yy >= g->h) continue;
        float wy = dy ? fy : (1.0f - fy);
        for (int dx = 0; dx <= 1; dx++) {
            int xx = x0 + dx;
            if (xx < 0 || xx >= g->w) continue;
            int idx = yy * g->w + xx;
            uint8_t byte = packed[idx >> 1];
            uint8_t v4 = (idx & 1) ? (byte & 0x0F) : (byte >> 4);
            float wx = dx ? fx : (1.0f - fx);
            s += ((float)v4 / 15.0f) * wx * wy;
        }
    }
    return s;
}

static void rx_draw_glyph_scaled(uint8_t *canvas, const RxResources *res, const GlyphEntry *g,
                                 float dst_x, float dst_y, float scale, uint8_t alpha_scale) {
    if (!g || g->w == 0 || g->h == 0 || scale <= 0.01f) return;
    float dw = (float)g->w * scale;
    float dh = (float)g->h * scale;
    int x0 = (int)floorf(dst_x), y0 = (int)floorf(dst_y);
    int x1 = (int)ceilf(dst_x + dw), y1 = (int)ceilf(dst_y + dh);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= RX_W) x1 = RX_W - 1;
    if (y1 >= RX_H) y1 = RX_H - 1;
    float inv_s = 1.0f / scale;
    float step = 0.25f * inv_s;
    for (int y = y0; y <= y1; y++) {
        float sy_c = (((float)y + 0.5f) - dst_y) * inv_s - 0.5f;
        uint8_t *drow = canvas + (size_t)y * RX_W * 4;
        for (int x = x0; x <= x1; x++) {
            float sx_c = (((float)x + 0.5f) - dst_x) * inv_s - 0.5f;
            /* L5 fix: 2x2 area supersampling so 0.42x downsampled digit strokes stay uniform */
            float a = 0.25f * (
                rx_sample_glyph_alpha(res, g, sx_c - step, sy_c - step) +
                rx_sample_glyph_alpha(res, g, sx_c + step, sy_c - step) +
                rx_sample_glyph_alpha(res, g, sx_c - step, sy_c + step) +
                rx_sample_glyph_alpha(res, g, sx_c + step, sy_c + step)
            );
            if (a > 0.01f) {
                uint8_t out_a = (uint8_t)(a * (float)alpha_scale + 0.5f);
                rx_blend_white(drow + (size_t)x * 4, out_a);
            }
        }
    }
}

/* Option A: Co-located Radial Countdown Ring + Optically Centered Tabular Second */
static void rx_draw_countdown_ring(uint8_t *canvas, const RxResources *res,
                                   float cx, float cy, int rem_sec, int total_sec, float alpha_scale) {
    if (rem_sec <= 0 || total_sec <= 0) return;
    if (rem_sec > total_sec) rem_sec = total_sec;
    const float radius = 14.0f * RX_K;
    const float half_w = 1.10f * RX_K;
    const float pi = 3.14159265f;
    const float two_pi = 6.28318530f;
    float frac = (float)rem_sec / (float)total_sec;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    float sweep = frac * two_pi;

    float cap0_x = cx;
    float cap0_y = cy - radius;
    float end_ang = -pi * 0.5f + sweep;
    float cap1_x = cx + radius * cosf(end_ang);
    float cap1_y = cy + radius * sinf(end_ang);

    int x0 = (int)floorf(cx - radius - 4.0f), x1 = (int)ceilf(cx + radius + 4.0f);
    int y0 = (int)floorf(cy - radius - 4.0f), y1 = (int)ceilf(cy + radius + 4.0f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= RX_W) x1 = RX_W - 1;
    if (y1 >= RX_H) y1 = RX_H - 1;

    for (int y = y0; y <= y1; y++) {
        float dy = ((float)y + 0.5f) - cy;
        uint8_t *drow = canvas + (size_t)y * RX_W * 4;
        for (int x = x0; x <= x1; x++) {
            float dx = ((float)x + 0.5f) - cx;
            float r = sqrtf(dx * dx + dy * dy);
            float rd = fabsf(r - radius) - half_w;
            if (rd > 1.2f) continue;

            float track_cov = 0.5f - rd;
            if (track_cov < 0.0f) track_cov = 0.0f;
            if (track_cov > 1.0f) track_cov = 1.0f;

            float ang = atan2f(dy, dx) + pi * 0.5f;
            if (ang < 0.0f) ang += two_pi;

            float arc_cov = 0.0f;
            if (frac >= 0.999f) {
                arc_cov = track_cov;
            } else if (ang <= sweep) {
                arc_cov = track_cov;
            } else {
                float d0 = sqrtf((dx + cx - cap0_x) * (dx + cx - cap0_x) + (dy + cy - cap0_y) * (dy + cy - cap0_y)) - half_w;
                float d1 = sqrtf((dx + cx - cap1_x) * (dx + cx - cap1_x) + (dy + cy - cap1_y) * (dy + cy - cap1_y)) - half_w;
                float dcap = d0 < d1 ? d0 : d1;
                if (dcap < 0.5f) {
                    arc_cov = 0.5f - dcap;
                    if (arc_cov > 1.0f) arc_cov = 1.0f;
                }
            }

            float a = track_cov * 0.14f;
            float fg = arc_cov * 0.92f;
            if (fg > a) a = fg;
            a *= alpha_scale;
            if (a > 0.004f) {
                rx_blend_white(drow + (size_t)x * 4, (uint8_t)(a * 255.0f + 0.5f));
            }
        }
    }

    char num[8];
    int nlen = snprintf(num, sizeof(num), "%d", rem_sec);
    if (nlen <= 0 || nlen > 2) return;
    const GlyphEntry *gs[2] = { NULL, NULL };
    float scale = (nlen == 1) ? 0.52f : 0.42f;
    float cell_w = 0.0f;
    for (uint32_t d = '0'; d <= '9'; d++) {
        const GlyphEntry *dg = rx_find_glyph(res, d);
        if (dg && (float)dg->w * scale > cell_w) cell_w = (float)dg->w * scale;
    }
    for (int i = 0; i < nlen; i++) {
        gs[i] = rx_find_glyph(res, (uint32_t)(unsigned char)num[i]);
        if (!gs[i]) return;
    }
    /* L5 fix: true fixed-cell tabular advance so digits containing '1' never jitter horizontally */
    float gap = (nlen == 2) ? 0.8f * RX_K : 0.0f;
    float total_w = (float)nlen * cell_w + gap;
    float cur_x = cx - total_w * 0.5f;
    uint8_t txt_a = (uint8_t)(0.94f * alpha_scale * 255.0f + 0.5f);
    for (int i = 0; i < nlen; i++) {
        float gw = (float)gs[i]->w * scale;
        float gh = (float)gs[i]->h * scale;
        float x_off = (cell_w - gw) * 0.5f;
        rx_draw_glyph_scaled(canvas, res, gs[i], cur_x + x_off, cy - gh * 0.5f, scale, txt_a);
        cur_x += cell_w + gap;
    }
}

/* Live status shown left of the spinner while a row is active */
enum { RX_ST_CONNECTING = 0, RX_ST_PHONE = 1, RX_ST_START_AA = 2, RX_ST_START_CP = 3 };
#define RX_STATUS_SCALE  0.74f
#define RX_SPINNER_HALF  (13.0f * RX_K)

static inline const char *rx_status_text(int status, int pairing) {
    switch (status) {
    case RX_ST_PHONE:    return "Phone connected\xE2\x80\xA6";
    case RX_ST_START_AA: return "Starting Android Auto\xE2\x80\xA6";
    case RX_ST_START_CP: return "Starting CarPlay\xE2\x80\xA6";
    default:             return pairing ? NULL : "Connecting\xE2\x80\xA6"; /* pairing row has its own label */
    }
}

static int rx_status_width(const RxResources *res, const char *text) {
    float w = 0.0f;
    int pos = 0;
    uint32_t cp = 0;
    while (text && rx_utf8_next(text, &pos, &cp)) {
        const GlyphEntry *g = rx_find_glyph(res, cp);
        if (g) w += (float)g->advance * RX_STATUS_SCALE;
    }
    return (int)ceilf(w);
}

/* Draws the status text so that it ends at right_x */
static void rx_draw_status(uint8_t *canvas, const RxResources *res, const char *text,
                           int right_x, int center_y, uint8_t alpha) {
    if (!text) return;
    float pen = (float)(right_x - rx_status_width(res, text));
    float baseline = (float)center_y + 8.0f * RX_K * RX_STATUS_SCALE;
    int pos = 0;
    uint32_t cp = 0;
    while (rx_utf8_next(text, &pos, &cp)) {
        const GlyphEntry *g = rx_find_glyph(res, cp);
        if (!g) continue;
        rx_draw_glyph_scaled(canvas, res, g, pen + (float)g->xoff * RX_STATUS_SCALE,
                             baseline + (float)g->yoff * RX_STATUS_SCALE, RX_STATUS_SCALE, alpha);
        pen += (float)g->advance * RX_STATUS_SCALE;
    }
}

/* Spinner centre for the active row. The caller draws the spinner itself (see get_or_encode_frame), so an
 * animation step only has to touch this small area instead of the whole frame. */
static inline void rx_spinner_center(const MenuRow *rows, int row_count, int spinner_row, float *cx, float *cy) {
    RxLayout lay;
    rx_compute_layout(rows, row_count, &lay);
    float ry = lay.start_y + (float)spinner_row * (lay.row_h + lay.gap);
    *cx = lay.stage_x + lay.stage_w - 49.0f;
    *cy = (float)(int)roundf(ry + lay.row_h * 0.5f);
}

/*
 * Renders a complete 1920x720 modern minimalist frame into premultiplied RGBA canvas.
 * The spinner of an active row is left out: the caller draws it.
 */
static void rx_render_frame(uint8_t *canvas, const RxResources *res,
                            const MenuRow *rows, int row_count,
                            int focus_idx, int pressed,
                            int oem_pressed,
                            int spinner_row, int status,
                            int pairing_active, int timeout_row,
                            int delete_row,
                            int countdown_sec, int countdown_total) {
    memset(canvas, 0, (size_t)RX_W * RX_H * 4);

    /* 1. Left Brand Zone (cx=380): Pure floating brand emblem (tap -> OEM UI) + Bluetooth ID */
    if (oem_pressed) {
        rx_draw_pill(canvas,
                     RX_OEM_CARD_X + 6.0f, RX_OEM_CARD_Y + 4.0f,
                     RX_OEM_CARD_W - 12.0f, RX_OEM_CARD_H - 9.0f,
                     RX_OEM_CARD_R - 3.0f,
                     0.082f, 0.26f, 1.7f);
    }
    rx_blit_sprite(canvas, res, AS_BRAND_EMBLEM, (int)RX_LOGO_X, (int)RX_LOGO_Y, oem_pressed ? 215 : 255);
    rx_blit_sprite(canvas, res, pairing_active ? AS_BT_PAIRING : AS_BT_IDLE, (int)RX_BT_X, (int)RX_BT_Y, 255);

    /* 2. Center subtle vertical hairline divider */
    rx_draw_divider(canvas, 700, 137, 583, 0.12f);

    if (row_count <= 0) return;
    if (focus_idx < 0) focus_idx = 0;
    if (focus_idx >= row_count) focus_idx = row_count - 1;

    /* 3. Adaptive right-side 1920x720 touch-friendly row geometry */
    RxLayout lay;
    rx_compute_layout(rows, row_count, &lay);

    /* 4. Unfocused subtle touch surfaces + active focus capsule */
    for (int i = 0; i < row_count; i++) {
        float ry = lay.start_y + (float)i * (lay.row_h + lay.gap);
        if (i == focus_idx) {
            int is_del_focus = (delete_row >= 0 && delete_row == focus_idx);
            float inset_x = pressed ? 7.0f : 0.0f;
            float inset_y = pressed ? 3.0f : 0.0f;
            if (is_del_focus) {
                rx_draw_pill_color(canvas,
                                   lay.stage_x + inset_x, ry + inset_y,
                                   lay.stage_w - inset_x * 2.0f, lay.row_h - inset_y * 2.0f,
                                   lay.radius - (pressed ? 2.2f : 0.0f),
                                   pressed ? 0.135f : 0.09f,
                                   pressed ? 0.58f  : 0.45f,
                                   1.8f,
                                   255, 69, 58);
            } else {
                rx_draw_pill(canvas,
                             lay.stage_x + inset_x, ry + inset_y,
                             lay.stage_w - inset_x * 2.0f, lay.row_h - inset_y * 2.0f,
                             lay.radius - (pressed ? 2.2f : 0.0f),
                             pressed ? 0.105f : 0.072f,
                             pressed ? 0.42f  : 0.30f,
                             1.8f);
            }
        } else {
            /* Ultra-subtle card outline so direct touchscreen tap zones feel clear yet minimalist */
            rx_draw_pill(canvas,
                         lay.stage_x, ry, lay.stage_w, lay.row_h, lay.radius,
                         0.022f, 0.065f, 1.45f);
        }
    }

    /* 5. Row icons, names, and right-side status indicators */
    int any_active = (spinner_row >= 0);
    for (int i = 0; i < row_count; i++) {
        float ry = lay.start_y + (float)i * (lay.row_h + lay.gap);
        int cy = (int)roundf(ry + lay.row_h * 0.5f);
        int is_focused = (i == focus_idx);
        uint8_t row_alpha = is_focused ? 255 : (delete_row >= 0 ? 82 : (any_active ? 105 : 138));

        int icon_cx = (int)roundf(lay.stage_x + (lay.is_fallback2 ? 81.0f : 67.0f));
        int text_x  = (int)roundf(lay.stage_x + (lay.is_fallback2 ? 151.0f : 125.0f));
        int max_text_w = (int)roundf(lay.stage_w - (lay.is_fallback2 ? 215.0f : 206.0f));
        /* Keep the name clear of the right-side label, whatever width that sprite was built at */
        if (i == delete_row || i == timeout_row) {
            int lbl_w = res->assets[i == delete_row ? AS_LBL_DELETE : AS_LBL_TIMEOUT].w;
            int avail = (int)roundf(lay.stage_x + lay.stage_w) - text_x - lbl_w - (int)(32.0f * RX_K);
            if (avail < max_text_w) max_text_w = avail;
        }
        const char *status_txt = (i == spinner_row) ? rx_status_text(status, pairing_active) : NULL;
        int status_right = (int)roundf(lay.stage_x + lay.stage_w - 49.0f - RX_SPINNER_HALF - 12.0f);
        if (status_txt) {
            int avail = status_right - rx_status_width(res, status_txt) - (int)(16.0f * RX_K) - text_x;
            if (avail < max_text_w) max_text_w = avail;
        }
        if (max_text_w < 87) max_text_w = 87;

        const MenuRow *row = &rows[i];
        if (row->kind == ROW_FALLBACK_CP) {
            rx_blit_sprite(canvas, res, AS_CP_54, icon_cx - 39, cy - 39, row_alpha);
            AssetEntry le = res->assets[AS_LBL_CP];
            rx_blit_sprite(canvas, res, AS_LBL_CP, text_x - 6, cy - le.h / 2, row_alpha);
        } else if (row->kind == ROW_FALLBACK_AA) {
            rx_blit_sprite(canvas, res, AS_AA_50, icon_cx - 36, cy - 36, row_alpha);
            AssetEntry le = res->assets[AS_LBL_AA];
            rx_blit_sprite(canvas, res, AS_LBL_AA, text_x - 6, cy - le.h / 2, row_alpha);
        } else if (row->kind == ROW_DEVICE_CP) {
            int sid = (row_count <= 3 && is_focused) ? AS_CP_44 : AS_CP_38;
            AssetEntry ie = res->assets[sid];
            rx_blit_sprite(canvas, res, sid, icon_cx - ie.w / 2, cy - ie.h / 2, row_alpha);
            rx_draw_utf8_text(canvas, res, row->name, text_x, cy, max_text_w, row_alpha);
        } else if (row->kind == ROW_DEVICE_AA) {
            int sid = (row_count <= 3 && is_focused) ? AS_AA_42 : AS_AA_36;
            AssetEntry ie = res->assets[sid];
            rx_blit_sprite(canvas, res, sid, icon_cx - ie.w / 2, cy - ie.h / 2, row_alpha);
            rx_draw_utf8_text(canvas, res, row->name, text_x, cy, max_text_w, row_alpha);
        } else if (row->kind == ROW_ADD_NEW) {
            int sid = (row_count <= 3) ? AS_PLUS_36 : AS_PLUS_32;
            AssetEntry ie = res->assets[sid];
            uint8_t pa = is_focused ? 245 : (delete_row >= 0 ? 78 : (any_active ? 98 : 126));
            rx_blit_sprite(canvas, res, sid, icon_cx - ie.w / 2, cy - ie.h / 2, pa);
            int lid = (pairing_active && i == spinner_row) ? AS_LBL_PAIRING : AS_LBL_ADD_NEW;
            AssetEntry le = res->assets[lid];
            uint8_t ta = (pairing_active && i == spinner_row) ? 245 : (is_focused ? 230 : (delete_row >= 0 ? 76 : 122));
            rx_blit_sprite(canvas, res, lid, text_x - 6, cy - le.h / 2, ta);
        }

        if (i == delete_row) {
            AssetEntry de = res->assets[AS_LBL_DELETE];
            int dx = (int)roundf(lay.stage_x + lay.stage_w - 32.0f) - de.w + 6;
            rx_blit_sprite(canvas, res, AS_LBL_DELETE, dx, cy - de.h / 2, 255);
        } else if (i == spinner_row) {
            rx_draw_status(canvas, res, status_txt, status_right, cy, is_focused ? 178 : 110);
        } else if (i == timeout_row) {
            AssetEntry te = res->assets[AS_LBL_TIMEOUT];
            int tx = (int)roundf(lay.stage_x + lay.stage_w - 32.0f) - te.w + 6;
            rx_blit_sprite(canvas, res, AS_LBL_TIMEOUT, tx, cy - te.h / 2, 128);
        } else if (i == 0 && countdown_sec > 0 && countdown_total > 0 &&
                   spinner_row < 0 && delete_row < 0 && timeout_row < 0) {
            float sp_cx = lay.stage_x + lay.stage_w - 49.0f;
            rx_draw_countdown_ring(canvas, res, sp_cx, (float)cy, countdown_sec, countdown_total, 1.0f);
        }
    }
}

/* Single-Mode CarPlay Launch Screen geometry (1920x720, 0-saved-iPhone fallback) */
#define RX_CP_LOGO_X      324.0f  /* cx = 444 */
#define RX_CP_LOGO_Y      240.0f
#define RX_CP_BT_X        314.0f
#define RX_CP_BT_Y        458.0f
#define RX_CP_OEM_X       280.0f
#define RX_CP_OEM_Y       205.0f
#define RX_CP_OEM_W       328.0f
#define RX_CP_OEM_H       244.0f
#define RX_CP_CARD_X      880.0f
#define RX_CP_CARD_Y      270.0f
#define RX_CP_CARD_W      800.0f
#define RX_CP_CARD_H      180.0f
#define RX_CP_CARD_R      41.0f
#define RX_CP_SPIN_X      1622.0f
#define RX_CP_SPIN_Y      360.0f

static inline int rx_hit_test_cp_only(int x, int y) {
    if ((float)x >= RX_CP_OEM_X - 9.0f && (float)x <= RX_CP_OEM_X + RX_CP_OEM_W + 9.0f &&
        (float)y >= RX_CP_OEM_Y - 9.0f && (float)y <= RX_CP_OEM_Y + RX_CP_OEM_H + 9.0f) {
        return RX_HIT_OEM_BACK;
    }
    if ((float)x >= RX_CP_CARD_X - 12.0f && (float)x <= RX_CP_CARD_X + RX_CP_CARD_W + 12.0f &&
        (float)y >= RX_CP_CARD_Y - 12.0f && (float)y <= RX_CP_CARD_Y + RX_CP_CARD_H + 12.0f) {
        return 0;
    }
    return RX_HIT_NONE;
}

static void rx_render_cp_launch(uint8_t *canvas, const RxResources *res,
                                int pressed, int oem_pressed,
                                int connecting, int status,
                                int countdown_sec, int countdown_total) {
    memset(canvas, 0, (size_t)RX_W * RX_H * 4);

    /* Left floating brand emblem (still tappable to return to the OEM UI) */
    if (oem_pressed) {
        rx_draw_pill(canvas,
                     RX_CP_OEM_X + 6.0f, RX_CP_OEM_Y + 4.0f,
                     RX_CP_OEM_W - 12.0f, RX_CP_OEM_H - 9.0f,
                     RX_OEM_CARD_R - 3.0f,
                     0.082f, 0.26f, 1.7f);
    }
    rx_blit_sprite(canvas, res, AS_BRAND_EMBLEM, (int)RX_CP_LOGO_X, (int)RX_CP_LOGO_Y, oem_pressed ? 215 : 255);
    rx_blit_sprite(canvas, res, connecting ? AS_BT_PAIRING : AS_BT_IDLE, (int)RX_CP_BT_X, (int)RX_CP_BT_Y, 255);

    /* Center subtle divider */
    rx_draw_divider(canvas, 770, 197, 523, 0.13f);

    /* Right CarPlay launch capsule */
    float ix = pressed ? 7.0f : 0.0f;
    float iy = pressed ? 3.0f : 0.0f;
    rx_draw_pill(canvas,
                 RX_CP_CARD_X + ix, RX_CP_CARD_Y + iy,
                 RX_CP_CARD_W - ix * 2.0f, RX_CP_CARD_H - iy * 2.0f,
                 RX_CP_CARD_R - (pressed ? 2.2f : 0.0f),
                 pressed ? 0.095f : 0.055f,
                 pressed ? 0.38f  : 0.22f,
                 1.8f);

    const int cy = 360;
    rx_blit_sprite(canvas, res, AS_CP_54, 924, cy - 39, 255);
    AssetEntry le = res->assets[AS_LBL_CP];
    rx_blit_sprite(canvas, res, AS_LBL_CP, 1031, cy - le.h / 2, 255);
    if (connecting) {
        rx_draw_status(canvas, res, rx_status_text(status, 0), (int)(RX_CP_SPIN_X - RX_SPINNER_HALF - 12.0f), cy, 178);
    } else if (countdown_sec > 0 && countdown_total > 0) {
        rx_draw_countdown_ring(canvas, res, RX_CP_SPIN_X, (float)cy, countdown_sec, countdown_total, 1.0f);
    }
}

#endif /* JOLION_RENDER_H */
