// =============================================================================
// KVita - cache de imagenes en atlas (miniaturas de directos y emotes)
// =============================================================================
#include "img_cache.h"
#include "kick_api.h"
#include "logger.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#include <webp/decode.h>
#include <jpeglib.h>
#include <png.h>

typedef enum { IC_EMPTY = 0, IC_PENDING, IC_LOADING, IC_DECODED, IC_READY, IC_FAILED } IcState;

typedef struct {
    char key[48];
    char url[1024];
    IcState state;
    uint8_t *pixels;        // celda decodificada (cw x ch RGBA) esperando a subirse
    unsigned last_used;
    unsigned requested;
} IcSlot;

typedef struct {
    int cw, ch;             // celda
    int cols, rows;         // celdas en el atlas
    int fit_contain;        // 0 = cover (recorta), 1 = contain (con transparencia)
    vita2d_texture *atlas;
    IcSlot *slots;
    int nslots;
} IcPool;

static IcPool g_pools[IMG_POOL_COUNT];
static SceKernelLwMutexWork g_mx;
static SceUID g_thid = -1;
static volatile int g_run = 0;
static volatile int g_inited = 0;
static unsigned g_tick = 0;
static unsigned g_req_counter = 0;

#define LOCK()   sceKernelLockLwMutex(&g_mx, 1, NULL)
#define UNLOCK() sceKernelUnlockLwMutex(&g_mx, 1)

// ---------------------------------------------------------------------------
// Decodificadores (con reduccion temprana para no gastar CPU en imagenes grandes)
// ---------------------------------------------------------------------------
typedef struct { const uint8_t *d; size_t n, pos; } PngRd;

static void png_rd(png_structp p, png_bytep out, png_size_t cnt) {
    PngRd *r = (PngRd *)png_get_io_ptr(p);
    if (!r || r->pos + cnt > r->n) { png_error(p, "EOF"); return; }
    memcpy(out, r->d + r->pos, cnt);
    r->pos += cnt;
}

static uint8_t *dec_png(const uint8_t *data, size_t size, int *w, int *h) {
    if (size < 8 || png_sig_cmp(data, 0, 8) != 0) return NULL;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return NULL;
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, NULL, NULL); return NULL; }
    uint8_t *rgba = NULL;
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(png))) {
        free(rows);
        free(rgba);
        png_destroy_read_struct(&png, &info, NULL);
        return NULL;
    }
    PngRd rd = { data, size, 0 };
    png_set_read_fn(png, &rd, png_rd);
    png_read_info(png, info);
    png_uint_32 pw = 0, ph = 0;
    int bd = 0, ct = 0;
    png_get_IHDR(png, info, &pw, &ph, &bd, &ct, NULL, NULL, NULL);
    if (pw == 0 || ph == 0 || pw > 2048 || ph > 2048) png_error(png, "size");
    if (bd == 16) png_set_strip_16(png);
    if (ct == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (ct == PNG_COLOR_TYPE_GRAY && bd < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (ct == PNG_COLOR_TYPE_RGB || ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_PALETTE) png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    if (ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    png_read_update_info(png, info);
    rgba = (uint8_t *)malloc((size_t)pw * ph * 4);
    rows = (png_bytep *)malloc(sizeof(png_bytep) * ph);
    if (!rgba || !rows) png_error(png, "oom");
    for (png_uint_32 y = 0; y < ph; y++) rows[y] = rgba + (size_t)y * pw * 4;
    png_read_image(png, rows);
    free(rows);
    png_destroy_read_struct(&png, &info, NULL);
    *w = (int)pw;
    *h = (int)ph;
    return rgba;
}

typedef struct { struct jpeg_error_mgr pub; jmp_buf jb; } JpgErr;
static void jpg_exit(j_common_ptr c) { longjmp(((JpgErr *)c->err)->jb, 1); }

static uint8_t *dec_jpeg(const uint8_t *data, size_t size, int want_w, int want_h, int *w, int *h) {
    if (size < 3 || data[0] != 0xFF || data[1] != 0xD8) return NULL;
    struct jpeg_decompress_struct ci;
    JpgErr je;
    ci.err = jpeg_std_error(&je.pub);
    je.pub.error_exit = jpg_exit;
    uint8_t *rgba = NULL, *row = NULL;
    if (setjmp(je.jb)) {
        free(row);
        free(rgba);
        jpeg_destroy_decompress(&ci);
        return NULL;
    }
    jpeg_create_decompress(&ci);
    jpeg_mem_src(&ci, data, (unsigned long)size);
    jpeg_read_header(&ci, TRUE);
    ci.out_color_space = JCS_RGB;
    // Reduccion DCT (1/2, 1/4, 1/8): mucho mas rapido que decodificar a tamano completo
    int denom = 1;
    while (denom < 8 && (int)ci.image_width / (denom * 2) >= want_w && (int)ci.image_height / (denom * 2) >= want_h) denom *= 2;
    ci.scale_num = 1;
    ci.scale_denom = (unsigned)denom;
    ci.dct_method = JDCT_IFAST;
    jpeg_start_decompress(&ci);
    int jw = (int)ci.output_width, jh = (int)ci.output_height;
    if (jw <= 0 || jh <= 0 || jw > 2048 || jh > 2048) { jpeg_destroy_decompress(&ci); return NULL; }
    rgba = (uint8_t *)malloc((size_t)jw * jh * 4);
    row = (uint8_t *)malloc((size_t)jw * 3);
    if (!rgba || !row) { free(row); free(rgba); jpeg_destroy_decompress(&ci); return NULL; }
    int y = 0;
    while (ci.output_scanline < ci.output_height) {
        JSAMPROW p = row;
        jpeg_read_scanlines(&ci, &p, 1);
        uint8_t *d = rgba + (size_t)y * jw * 4;
        for (int x = 0; x < jw; x++) {
            d[x * 4 + 0] = row[x * 3 + 0];
            d[x * 4 + 1] = row[x * 3 + 1];
            d[x * 4 + 2] = row[x * 3 + 2];
            d[x * 4 + 3] = 255;
        }
        y++;
    }
    free(row);
    jpeg_finish_decompress(&ci);
    jpeg_destroy_decompress(&ci);
    *w = jw;
    *h = jh;
    return rgba;
}

// ---------------------------------------------------------------------------
// WebP animado: se arma un WebP fijo con el PRIMER fotograma (chunk ANMF) y se decodifica ese
// ---------------------------------------------------------------------------
static uint32_t rd24(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16); }
static uint32_t rd32(const uint8_t *p) { return rd24(p) | ((uint32_t)p[3] << 24); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void wr24(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; }

static uint8_t *webp_first_frame(const uint8_t *data, size_t size, size_t *out_size) {
    size_t pos = 12;
    while (pos + 8 <= size) {
        uint32_t clen = rd32(data + pos + 4);
        size_t body = pos + 8;
        if (body + clen > size) break;
        if (memcmp(data + pos, "ANMF", 4) == 0 && clen > 16) {
            uint32_t fw = rd24(data + body + 6) + 1, fh = rd24(data + body + 9) + 1;
            const uint8_t *fr = data + body + 16;
            size_t frlen = clen - 16;
            int has_alph = (frlen >= 4 && memcmp(fr, "ALPH", 4) == 0);
            // RIFF + WEBP + (VP8X si hay ALPH) + chunks del fotograma
            size_t vp8x = has_alph ? 18 : 0;
            size_t total = 12 + vp8x + frlen;
            uint8_t *o = (uint8_t *)malloc(total);
            if (!o) return NULL;
            memcpy(o, "RIFF", 4);
            wr32(o + 4, (uint32_t)(total - 8));
            memcpy(o + 8, "WEBP", 4);
            size_t q = 12;
            if (has_alph) {
                memcpy(o + q, "VP8X", 4);
                wr32(o + q + 4, 10);
                memset(o + q + 8, 0, 10);
                o[q + 8] = 0x10;                  // tiene alfa
                wr24(o + q + 12, fw - 1);
                wr24(o + q + 15, fh - 1);
                q += 18;
            }
            memcpy(o + q, fr, frlen);
            *out_size = total;
            return o;
        }
        pos = body + clen + (clen & 1);
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// GIF (primer fotograma): emotes animados de Kick que llegan como GIF
// ---------------------------------------------------------------------------
static uint8_t *dec_gif(const uint8_t *d, size_t n, int *w, int *h) {
    if (n < 13 || memcmp(d, "GIF8", 4) != 0) return NULL;
    int sw = d[6] | (d[7] << 8), sh = d[8] | (d[9] << 8);
    if (sw <= 0 || sh <= 0 || sw > 2048 || sh > 2048) return NULL;
    uint8_t gpal[768], lpal[768];
    int gcount = 0;
    size_t p = 13;
    if (d[10] & 0x80) {
        gcount = 2 << (d[10] & 7);
        if (p + gcount * 3 > n) return NULL;
        memcpy(gpal, d + p, gcount * 3);
        p += gcount * 3;
    }
    int transp = -1;
    while (p < n) {
        uint8_t b = d[p++];
        if (b == 0x21) {                         // extension
            if (p >= n) return NULL;
            uint8_t label = d[p++];
            if (label == 0xF9 && p + 5 < n && d[p] == 4) {
                if (d[p + 1] & 1) transp = d[p + 4];
            }
            while (p < n && d[p]) p += d[p] + 1; // saltar sub-bloques
            p++;
        } else if (b == 0x2C) {                  // imagen
            if (p + 9 > n) return NULL;
            int ix = d[p] | (d[p + 1] << 8), iy = d[p + 2] | (d[p + 3] << 8);
            int iw = d[p + 4] | (d[p + 5] << 8), ih = d[p + 6] | (d[p + 7] << 8);
            uint8_t fl = d[p + 8];
            p += 9;
            const uint8_t *pal = gpal;
            int pcount = gcount;
            if (fl & 0x80) {
                pcount = 2 << (fl & 7);
                if (p + pcount * 3 > n) return NULL;
                memcpy(lpal, d + p, pcount * 3);
                pal = lpal;
                p += pcount * 3;
            }
            int interlaced = (fl & 0x40) != 0;
            if (p >= n || iw <= 0 || ih <= 0) return NULL;
            int min_code = d[p++];
            if (min_code < 2 || min_code > 8) return NULL;

            // juntar los sub-bloques de datos LZW
            size_t cap = 0, len = 0;
            for (size_t q = p; q < n && d[q]; q += d[q] + 1) cap += d[q];
            uint8_t *lz = (uint8_t *)malloc(cap + 4);
            if (!lz) return NULL;
            while (p < n && d[p]) {
                size_t k = d[p];
                if (p + 1 + k > n) break;
                memcpy(lz + len, d + p + 1, k);
                len += k;
                p += k + 1;
            }

            // LZW
            uint8_t *idx = (uint8_t *)malloc((size_t)iw * ih);
            static uint16_t prefix[4096];
            static uint8_t suffix[4096], stack[4097];
            if (!idx) { free(lz); return NULL; }
            int clear = 1 << min_code, eoi = clear + 1, avail = clear + 2;
            int csize = min_code + 1, cmask = (1 << csize) - 1, old = -1, first = 0;
            for (int i = 0; i < clear; i++) { prefix[i] = 0; suffix[i] = (uint8_t)i; }
            size_t bitpos = 0, outp = 0, total = (size_t)iw * ih;
            while (outp < total) {
                if ((bitpos + csize + 7) / 8 > len) break;
                uint32_t raw = 0;
                for (int k = 0; k < 3 && bitpos / 8 + k < len; k++) raw |= (uint32_t)lz[bitpos / 8 + k] << (8 * k);
                int code = (raw >> (bitpos & 7)) & cmask;
                bitpos += csize;
                if (code == clear) { csize = min_code + 1; cmask = (1 << csize) - 1; avail = clear + 2; old = -1; continue; }
                if (code == eoi) break;
                if (old == -1) { idx[outp++] = suffix[code]; old = first = code; continue; }
                int in = code, sp = 0;
                if (code >= avail) { stack[sp++] = (uint8_t)first; code = old; }
                while (code >= clear && sp < 4096) { stack[sp++] = suffix[code]; code = prefix[code]; }
                first = suffix[code];
                stack[sp++] = (uint8_t)first;
                while (sp > 0 && outp < total) idx[outp++] = stack[--sp];
                if (avail < 4096) {
                    prefix[avail] = (uint16_t)old;
                    suffix[avail] = (uint8_t)first;
                    avail++;
                    if ((avail & cmask) == 0 && avail < 4096) { csize++; cmask = (1 << csize) - 1; }
                }
                old = in;
            }
            free(lz);

            uint8_t *rgba = (uint8_t *)calloc((size_t)sw * sh, 4);
            if (!rgba) { free(idx); return NULL; }
            for (int r = 0; r < ih; r++) {
                int row = r;
                if (interlaced) {   // orden de filas entrelazado: 0,8,..  4,12,..  2,6,..  1,3,..
                    int g1 = (ih + 7) / 8, g2 = (ih + 3) / 8, g3 = (ih + 1) / 4;
                    if (r < g1) row = r * 8;
                    else if (r < g1 + g2) row = (r - g1) * 8 + 4;
                    else if (r < g1 + g2 + g3) row = (r - g1 - g2) * 4 + 2;
                    else row = (r - g1 - g2 - g3) * 2 + 1;
                }
                int y = iy + row;
                if (y < 0 || y >= sh) continue;
                for (int x = 0; x < iw; x++) {
                    int xx = ix + x;
                    if (xx < 0 || xx >= sw) continue;
                    int c = idx[(size_t)r * iw + x];
                    if (c == transp || c >= pcount) continue;
                    uint8_t *o = rgba + ((size_t)y * sw + xx) * 4;
                    o[0] = pal[c * 3]; o[1] = pal[c * 3 + 1]; o[2] = pal[c * 3 + 2]; o[3] = 255;
                }
            }
            free(idx);
            *w = sw;
            *h = sh;
            return rgba;
        } else {
            break;   // 0x3B (fin) u otra cosa
        }
    }
    return NULL;
}

static uint8_t *dec_webp(const uint8_t *data, size_t size, int want_w, int want_h, int *w, int *h) {
    WebPDecoderConfig cfg;
    if (!WebPInitDecoderConfig(&cfg)) return NULL;
    if (WebPGetFeatures(data, size, &cfg.input) != VP8_STATUS_OK) return NULL;
    if (cfg.input.has_animation) {
        // emote animado: mostrar el primer fotograma
        size_t fsz = 0;
        uint8_t *frame = webp_first_frame(data, size, &fsz);
        if (!frame) return NULL;
        uint8_t *r = dec_webp(frame, fsz, want_w, want_h, w, h);
        free(frame);
        return r;
    }
    int sw = cfg.input.width, sh = cfg.input.height;
    if (sw <= 0 || sh <= 0) return NULL;
    // Reducir al decodificar si la imagen es mucho mas grande que la celda
    if (sw > want_w * 2 && sh > want_h * 2) {
        float k = (float)sw / (float)want_w;
        float k2 = (float)sh / (float)want_h;
        float kk = (k < k2 ? k : k2) / 1.5f;
        if (kk > 1.0f) {
            cfg.options.use_scaling = 1;
            cfg.options.scaled_width = (int)((float)sw / kk);
            cfg.options.scaled_height = (int)((float)sh / kk);
        }
    }
    cfg.output.colorspace = MODE_RGBA;
    if (WebPDecode(data, size, &cfg) != VP8_STATUS_OK) return NULL;
    int ow = cfg.output.width, oh = cfg.output.height;
    uint8_t *copy = (uint8_t *)malloc((size_t)ow * oh * 4);
    if (copy) {
        for (int y = 0; y < oh; y++) {
            memcpy(copy + (size_t)y * ow * 4, cfg.output.u.RGBA.rgba + (size_t)y * cfg.output.u.RGBA.stride, (size_t)ow * 4);
        }
    }
    WebPFreeDecBuffer(&cfg.output);
    *w = ow;
    *h = oh;
    return copy;
}

// Reescala (promedio por area) a la celda: cover = recorta al centro, contain = encaja con transparencia
static uint8_t *fit_to_cell(const uint8_t *src, int sw, int sh, int cw, int ch, int contain) {
    uint8_t *dst = (uint8_t *)calloc((size_t)cw * ch, 4);
    if (!dst) return NULL;
    float sx0 = 0, sy0 = 0, sww = (float)sw, shh = (float)sh;
    int dx0 = 0, dy0 = 0, dw = cw, dh = ch;
    float src_ar = (float)sw / (float)sh, dst_ar = (float)cw / (float)ch;
    if (!contain) {
        if (src_ar > dst_ar) { sww = (float)sh * dst_ar; sx0 = ((float)sw - sww) * 0.5f; }
        else                 { shh = (float)sw / dst_ar; sy0 = ((float)sh - shh) * 0.5f; }
    } else {
        if (src_ar > dst_ar) { dh = (int)((float)cw / src_ar + 0.5f); dy0 = (ch - dh) / 2; }
        else                 { dw = (int)((float)ch * src_ar + 0.5f); dx0 = (cw - dw) / 2; }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }
    float fx = sww / (float)dw, fy = shh / (float)dh;
    for (int y = 0; y < dh; y++) {
        int ya = (int)(sy0 + y * fy), yb = (int)(sy0 + (y + 1) * fy);
        if (yb <= ya) yb = ya + 1;
        if (yb > sh) yb = sh;
        for (int x = 0; x < dw; x++) {
            int xa = (int)(sx0 + x * fx), xb = (int)(sx0 + (x + 1) * fx);
            if (xb <= xa) xb = xa + 1;
            if (xb > sw) xb = sw;
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            int step = ((xb - xa) * (yb - ya) > 64) ? 2 : 1;   // muestrear la mitad en reducciones grandes
            for (int yy = ya; yy < yb; yy += step) {
                const uint8_t *p = src + ((size_t)yy * sw + xa) * 4;
                for (int xx = xa; xx < xb; xx += step, p += 4 * step) {
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; n++;
                }
            }
            if (!n) n = 1;
            uint8_t *d = dst + ((size_t)(y + dy0) * cw + (x + dx0)) * 4;
            d[0] = (uint8_t)(r / n);
            d[1] = (uint8_t)(g / n);
            d[2] = (uint8_t)(b / n);
            d[3] = (uint8_t)(a / n);
        }
    }
    return dst;
}

static uint8_t *decode_to_cell(const uint8_t *data, size_t size, const IcPool *p) {
    int w = 0, h = 0;
    uint8_t *raw = NULL;
    if (size >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) raw = dec_webp(data, size, p->cw, p->ch, &w, &h);
    else if (size >= 8 && data[0] == 0x89 && data[1] == 'P') raw = dec_png(data, size, &w, &h);
    else if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8) raw = dec_jpeg(data, size, p->cw, p->ch, &w, &h);
    else if (size >= 6 && memcmp(data, "GIF8", 4) == 0) raw = dec_gif(data, size, &w, &h);
    if (!raw) return NULL;   // formato no soportado
    uint8_t *cell = fit_to_cell(raw, w, h, p->cw, p->ch, p->fit_contain);
    free(raw);
    return cell;
}

// ---------------------------------------------------------------------------
// Hilo de descarga
// ---------------------------------------------------------------------------
static int worker(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    KickHttp *http = kick_http_new(NULL);

    while (g_run) {
        int pi = -1, si = -1;
        unsigned best = 0;
        char url[1024];

        LOCK();
        // La peticion mas reciente primero (lo que se ve ahora mismo)
        for (int p = 0; p < IMG_POOL_COUNT; p++) {
            for (int i = 0; i < g_pools[p].nslots; i++) {
                IcSlot *s = &g_pools[p].slots[i];
                if (s->state == IC_PENDING && (si < 0 || s->requested > best)) {
                    pi = p;
                    si = i;
                    best = s->requested;
                }
            }
        }
        if (si >= 0) {
            g_pools[pi].slots[si].state = IC_LOADING;
            snprintf(url, sizeof(url), "%s", g_pools[pi].slots[si].url);
        }
        UNLOCK();

        if (si < 0) {
            sceKernelDelayThread(30 * 1000);
            continue;
        }

        uint8_t *cell = NULL;
        void *buf = NULL;
        size_t n = 0;
        if (http && kick_http_get(http, url, &buf, &n, NULL) == 0 && buf && n > 0) {
            cell = decode_to_cell((const uint8_t *)buf, n, &g_pools[pi]);
        }
        if (buf) free(buf);

        LOCK();
        IcSlot *s = &g_pools[pi].slots[si];
        if (s->state == IC_LOADING && strcmp(s->url, url) == 0) {
            if (cell) {
                s->pixels = cell;
                s->state = IC_DECODED;
                cell = NULL;
            } else {
                s->state = IC_FAILED;
            }
        }
        UNLOCK();
        if (cell) free(cell);
    }

    if (http) kick_http_free(http);
    return 0;
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
static void pool_setup(IcPool *p, int cw, int ch, int atlas_w, int atlas_h, int contain) {
    memset(p, 0, sizeof(*p));
    p->cw = cw;
    p->ch = ch;
    p->cols = atlas_w / cw;
    p->rows = atlas_h / ch;
    p->fit_contain = contain;
    p->nslots = p->cols * p->rows;
    p->slots = (IcSlot *)calloc((size_t)p->nslots, sizeof(IcSlot));
    p->atlas = vita2d_create_empty_texture((unsigned)atlas_w, (unsigned)atlas_h);
    if (p->atlas) {
        vita2d_texture_set_filters(p->atlas, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
        memset(vita2d_texture_get_datap(p->atlas), 0, (size_t)vita2d_texture_get_stride(p->atlas) * (size_t)atlas_h);
    } else {
        p->nslots = 0;
    }
}

void img_cache_init(void) {
    if (g_inited) return;
    sceKernelCreateLwMutex(&g_mx, "KVitaImgCache", 0, 0, NULL);
    // Miniaturas: 288x162 en un atlas de 1024x1024 => 3 x 6 = 18 celdas (4 MB)
    pool_setup(&g_pools[IMG_POOL_THUMB], 288, 162, 1024, 1024, 0);
    // Emotes: 28x28 en 512x512 => 18 x 18 = 324 celdas (1 MB)
    pool_setup(&g_pools[IMG_POOL_EMOTE], 28, 28, 512, 512, 1);
    g_run = 1;
    g_thid = sceKernelCreateThread("KVitaImgDl", worker, 0x60, 128 * 1024, 0, 0, NULL);
    if (g_thid >= 0) sceKernelStartThread(g_thid, 0, NULL);
    g_inited = 1;
}

void img_cache_fini(void) {
    if (!g_inited) return;
    g_run = 0;
    if (g_thid >= 0) {
        sceKernelWaitThreadEnd(g_thid, NULL, NULL);
        sceKernelDeleteThread(g_thid);
        g_thid = -1;
    }
    vita2d_wait_rendering_done();
    for (int p = 0; p < IMG_POOL_COUNT; p++) {
        for (int i = 0; i < g_pools[p].nslots; i++) free(g_pools[p].slots[i].pixels);
        free(g_pools[p].slots);
        if (g_pools[p].atlas) vita2d_free_texture(g_pools[p].atlas);
        memset(&g_pools[p], 0, sizeof(IcPool));
    }
    sceKernelDeleteLwMutex(&g_mx);
    g_inited = 0;
}

void img_cache_tick(void) {
    if (!g_inited) return;
    g_tick++;
    int uploads = 0;
    LOCK();
    for (int p = 0; p < IMG_POOL_COUNT && uploads < 6; p++) {
        IcPool *pl = &g_pools[p];
        if (!pl->atlas) continue;
        uint8_t *base = (uint8_t *)vita2d_texture_get_datap(pl->atlas);
        unsigned stride = vita2d_texture_get_stride(pl->atlas);
        for (int i = 0; i < pl->nslots && uploads < 6; i++) {
            IcSlot *s = &pl->slots[i];
            if (s->state != IC_DECODED || !s->pixels) continue;
            int cx = (i % pl->cols) * pl->cw, cy = (i / pl->cols) * pl->ch;
            for (int y = 0; y < pl->ch; y++) {
                memcpy(base + (size_t)(cy + y) * stride + (size_t)cx * 4, s->pixels + (size_t)y * pl->cw * 4, (size_t)pl->cw * 4);
            }
            free(s->pixels);
            s->pixels = NULL;
            s->state = IC_READY;
            uploads++;
        }
    }
    UNLOCK();
}

int img_cache_get(ImgPool pool, const char *key, const char *url, ImgRef *out) {
    if (!g_inited || pool < 0 || pool >= IMG_POOL_COUNT || !key || !key[0]) return -1;
    IcPool *pl = &g_pools[pool];
    if (!pl->atlas || pl->nslots <= 0) return -1;

    int ret = 0;
    LOCK();
    int found = -1, empty = -1, lru = -1;
    unsigned lru_t = 0xFFFFFFFFu;
    for (int i = 0; i < pl->nslots; i++) {
        IcSlot *s = &pl->slots[i];
        if (s->state != IC_EMPTY && strcmp(s->key, key) == 0) { found = i; break; }
        if (s->state == IC_EMPTY) { if (empty < 0) empty = i; continue; }
        // Reciclable: lista o fallida y no usada en este frame ni el anterior
        if ((s->state == IC_READY || s->state == IC_FAILED || s->state == IC_PENDING) &&
            s->last_used + 1 < g_tick && s->last_used < lru_t) {
            lru = i;
            lru_t = s->last_used;
        }
    }

    if (found >= 0) {
        IcSlot *s = &pl->slots[found];
        s->last_used = g_tick;
        if (s->state == IC_READY) {
            if (out) {
                out->tex = pl->atlas;
                out->u = (float)((found % pl->cols) * pl->cw);
                out->v = (float)((found / pl->cols) * pl->ch);
                out->w = (float)pl->cw;
                out->h = (float)pl->ch;
            }
            ret = 1;
        } else if (s->state == IC_FAILED) {
            ret = -1;
        } else if (s->state == IC_PENDING) {
            s->requested = ++g_req_counter;  // sigue visible: subir prioridad
        }
        UNLOCK();
        return ret;
    }

    if (!url || !url[0]) { UNLOCK(); return -1; }
    int idx = (empty >= 0) ? empty : lru;
    if (idx >= 0) {
        IcSlot *s = &pl->slots[idx];
        free(s->pixels);
        memset(s, 0, sizeof(*s));
        snprintf(s->key, sizeof(s->key), "%s", key);
        snprintf(s->url, sizeof(s->url), "%s", url);
        s->state = IC_PENDING;
        s->last_used = g_tick;
        s->requested = ++g_req_counter;
    }
    UNLOCK();
    return 0;
}

void img_cache_draw(const ImgRef *r, float x, float y, float w, float h) {
    if (!r || !r->tex || r->w <= 0 || r->h <= 0) return;
    vita2d_draw_texture_part_scale(r->tex, x, y, r->u, r->v, r->w, r->h, w / r->w, h / r->h);
}

void img_cache_drop_pool(ImgPool pool) {
    if (!g_inited || pool < 0 || pool >= IMG_POOL_COUNT) return;
    IcPool *pl = &g_pools[pool];
    LOCK();
    for (int i = 0; i < pl->nslots; i++) {
        IcSlot *s = &pl->slots[i];
        if (s->state == IC_LOADING) {
            s->url[0] = '\0';          // el hilo vera que ya no corresponde
            s->key[0] = '\0';
            s->state = IC_FAILED;
            s->last_used = 0;
            continue;
        }
        free(s->pixels);
        memset(s, 0, sizeof(*s));
    }
    UNLOCK();
}
