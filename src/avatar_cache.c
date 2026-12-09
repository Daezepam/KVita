#include "avatar_cache.h"
#include "app_config.h"
#include "kick_api.h"
#include "logger.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <setjmp.h>

#include <webp/decode.h>
#include <jpeglib.h>
#include <png.h>

#define MAX_AVATAR_SLOTS 32

typedef enum {
    AV_EMPTY = 0,
    AV_PENDING,
    AV_DECODED,
    AV_READY,
    AV_FAILED
} AvatarState;

typedef struct {
    char slug[64];
    char url[512];
    AvatarState state;
    uint8_t *rgba_56; // Buffer temporal decodificado (56x56x4)
    vita2d_texture *tex;
} AvatarSlot;

static AvatarSlot g_slots[MAX_AVATAR_SLOTS];
static SceKernelLwMutexWork g_mutex;
static SceUID g_worker_thid = -1;
static volatile int g_worker_running = 0;

static void sanitize_slug(const char *slug, char *out, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; slug[i] && j + 1 < max_len; i++) {
        unsigned char c = (unsigned char)slug[i];
        if (isalnum(c) || c == '_' || c == '-') {
            out[j++] = (char)tolower(c);
        } else {
            out[j++] = '_';
        }
    }
    out[j] = '\0';
}

static void cache_path_for_slug(const char *slug, char *out, size_t max_len) {
    char safe[64];
    sanitize_slug(slug, safe, sizeof(safe));
    snprintf(out, max_len, "%s/%s.rgba", CACHE_DIR, safe);
}

// Reescalado bilinear/area + mascara circular suave a 56x56 RGBA
static uint8_t *build_circular_56(const uint8_t *src, int src_w, int src_h) {
    if (!src || src_w <= 0 || src_h <= 0) return NULL;
    uint8_t *dst = (uint8_t *)malloc(AVATAR_TEX_SIZE * AVATAR_TEX_SIZE * 4);
    if (!dst) return NULL;

    const float center = (float)(AVATAR_TEX_SIZE - 1) * 0.5f;
    const float radius = (float)AVATAR_TEX_SIZE * 0.5f - 1.0f;

    for (int y = 0; y < AVATAR_TEX_SIZE; y++) {
        float sy = ((float)y + 0.5f) * (float)src_h / (float)AVATAR_TEX_SIZE - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        int y0 = (int)sy;
        int y1 = (y0 + 1 < src_h) ? (y0 + 1) : y0;
        float fy = sy - (float)y0;

        for (int x = 0; x < AVATAR_TEX_SIZE; x++) {
            float dx = (float)x - center;
            float dy = (float)y - center;
            float dist = sqrtf(dx * dx + dy * dy);

            uint8_t *p = &dst[(y * AVATAR_TEX_SIZE + x) * 4];
            if (dist > radius + 0.75f) {
                p[0] = p[1] = p[2] = p[3] = 0;
                continue;
            }

            float sx = ((float)x + 0.5f) * (float)src_w / (float)AVATAR_TEX_SIZE - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            int x0 = (int)sx;
            int x1 = (x0 + 1 < src_w) ? (x0 + 1) : x0;
            float fx = sx - (float)x0;

            const uint8_t *c00 = &src[(y0 * src_w + x0) * 4];
            const uint8_t *c10 = &src[(y0 * src_w + x1) * 4];
            const uint8_t *c01 = &src[(y1 * src_w + x0) * 4];
            const uint8_t *c11 = &src[(y1 * src_w + x1) * 4];

            for (int c = 0; c < 4; c++) {
                float top = (float)c00[c] * (1.0f - fx) + (float)c10[c] * fx;
                float bot = (float)c01[c] * (1.0f - fx) + (float)c11[c] * fx;
                float val = top * (1.0f - fy) + bot * fy;
                p[c] = (uint8_t)(val + 0.5f);
            }

            // Anti-aliasing en borde del circulo
            if (dist > radius - 0.75f) {
                float alpha_scale = (radius + 0.75f - dist) / 1.5f;
                if (alpha_scale < 0.0f) alpha_scale = 0.0f;
                if (alpha_scale > 1.0f) alpha_scale = 1.0f;
                p[3] = (uint8_t)((float)p[3] * alpha_scale);
            }
        }
    }
    return dst;
}

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} PngMemReader;

static void png_mem_read_fn(png_structp png_ptr, png_bytep out_bytes, png_size_t count) {
    PngMemReader *r = (PngMemReader *)png_get_io_ptr(png_ptr);
    if (!r || r->pos + count > r->size) {
        png_error(png_ptr, "EOF");
        return;
    }
    memcpy(out_bytes, r->data + r->pos, count);
    r->pos += count;
}

static uint8_t *decode_png_rgba(const uint8_t *data, size_t size, int *w, int *h) {
    if (size < 8 || png_sig_cmp(data, 0, 8) != 0) return NULL;
    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) return NULL;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return NULL;
    }
    uint8_t *rgba = NULL;
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(png_ptr))) {
        free(rows);
        free(rgba);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return NULL;
    }

    PngMemReader reader = { data, size, 0 };
    png_set_read_fn(png_ptr, &reader, png_mem_read_fn);
    png_read_info(png_ptr, info_ptr);

    png_uint_32 pw = 0, ph = 0;
    int bit_depth = 0, color_type = 0;
    png_get_IHDR(png_ptr, info_ptr, &pw, &ph, &bit_depth, &color_type, NULL, NULL, NULL);
    if (pw == 0 || ph == 0 || pw > 2048 || ph > 2048) {
        png_error(png_ptr, "bad size");
    }

    if (bit_depth == 16) png_set_strip_16(png_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png_ptr);
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png_ptr);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png_ptr, 0xFF, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png_ptr);
    }
    png_read_update_info(png_ptr, info_ptr);

    rgba = (uint8_t *)malloc(pw * ph * 4);
    rows = (png_bytep *)malloc(sizeof(png_bytep) * ph);
    if (!rgba || !rows) png_error(png_ptr, "oom");
    for (png_uint_32 y = 0; y < ph; y++) {
        rows[y] = rgba + y * pw * 4;
    }
    png_read_image(png_ptr, rows);
    free(rows);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    *w = (int)pw;
    *h = (int)ph;
    return rgba;
}

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf setjmp_buffer;
} JpgErrMgr;

static void jpg_err_exit(j_common_ptr cinfo) {
    JpgErrMgr *myerr = (JpgErrMgr *)cinfo->err;
    longjmp(myerr->setjmp_buffer, 1);
}

static uint8_t *decode_jpeg_rgba(const uint8_t *data, size_t size, int *w, int *h) {
    if (size < 3 || data[0] != 0xFF || data[1] != 0xD8) return NULL;
    struct jpeg_decompress_struct cinfo;
    JpgErrMgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpg_err_exit;

    uint8_t *rgba = NULL;
    uint8_t *row_buf = NULL;
    if (setjmp(jerr.setjmp_buffer)) {
        free(row_buf);
        free(rgba);
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, (unsigned long)size);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    int jw = (int)cinfo.output_width;
    int jh = (int)cinfo.output_height;
    if (jw <= 0 || jh <= 0 || jw > 2048 || jh > 2048) {
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    rgba = (uint8_t *)malloc((size_t)jw * (size_t)jh * 4);
    row_buf = (uint8_t *)malloc((size_t)jw * 3);
    if (!rgba || !row_buf) {
        free(row_buf);
        free(rgba);
        jpeg_destroy_decompress(&cinfo);
        return NULL;
    }

    int y = 0;
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW ptr = row_buf;
        jpeg_read_scanlines(&cinfo, &ptr, 1);
        for (int x = 0; x < jw; x++) {
            uint8_t *dst = &rgba[(y * jw + x) * 4];
            dst[0] = row_buf[x * 3 + 0];
            dst[1] = row_buf[x * 3 + 1];
            dst[2] = row_buf[x * 3 + 2];
            dst[3] = 255;
        }
        y++;
    }

    free(row_buf);
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *w = jw;
    *h = jh;
    return rgba;
}

static uint8_t *decode_any_to_56(const uint8_t *data, size_t size) {
    int w = 0, h = 0;
    uint8_t *raw = NULL;
    int is_webp = 0;

    if (size >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
        raw = WebPDecodeRGBA(data, size, &w, &h);
        is_webp = 1;
    } else if (size >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
        raw = decode_png_rgba(data, size, &w, &h);
    } else {
        raw = decode_jpeg_rgba(data, size, &w, &h);
    }

    if (!raw) return NULL;
    uint8_t *scaled = build_circular_56(raw, w, h);
    if (is_webp) WebPFree(raw);
    else free(raw);
    return scaled;
}

static int avatar_worker_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    while (g_worker_running) {
        int target_idx = -1;
        char slug[64] = "";
        char url[512] = "";

        sceKernelLockLwMutex(&g_mutex, 1, NULL);
        for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
            if (g_slots[i].state == AV_PENDING) {
                target_idx = i;
                snprintf(slug, sizeof(slug), "%s", g_slots[i].slug);
                snprintf(url, sizeof(url), "%s", g_slots[i].url);
                break;
            }
        }
        sceKernelUnlockLwMutex(&g_mutex, 1);

        if (target_idx < 0) {
            sceKernelDelayThread(40 * 1000);
            continue;
        }

        uint8_t *decoded = NULL;
        char cache_file[256];
        cache_path_for_slug(slug, cache_file, sizeof(cache_file));

        // 1. Intentar leer desde cache en disco
        const size_t expected = AVATAR_TEX_SIZE * AVATAR_TEX_SIZE * 4;
        FILE *cf = fopen(cache_file, "rb");
        if (cf) {
            uint8_t *buf = (uint8_t *)malloc(expected);
            if (buf && fread(buf, 1, expected, cf) == expected) {
                decoded = buf;
            } else {
                free(buf);
            }
            fclose(cf);
        }

        // 2. Si no esta en cache, descargar y decodificar
        if (!decoded && url[0]) {
            void *net_buf = NULL;
            size_t net_sz = 0;
            if (kick_curl_fetch_url(url, &net_buf, &net_sz) == 0 && net_buf && net_sz > 0) {
                decoded = decode_any_to_56((const uint8_t *)net_buf, net_sz);
                free(net_buf);

                if (decoded) {
                    FILE *wf = fopen(cache_file, "wb");
                    if (wf) {
                        fwrite(decoded, 1, expected, wf);
                        fclose(wf);
                    }
                }
            } else {
                if (net_buf) free(net_buf);
            }
        }

        sceKernelLockLwMutex(&g_mutex, 1, NULL);
        if (strcasecmp(g_slots[target_idx].slug, slug) == 0 && g_slots[target_idx].state == AV_PENDING) {
            if (decoded) {
                g_slots[target_idx].rgba_56 = decoded;
                g_slots[target_idx].state = AV_DECODED;
                decoded = NULL;
            } else {
                g_slots[target_idx].state = AV_FAILED;
            }
        }
        sceKernelUnlockLwMutex(&g_mutex, 1);

        if (decoded) free(decoded);
    }

    return 0;
}

void avatar_cache_init(void) {
    memset(g_slots, 0, sizeof(g_slots));
    sceKernelCreateLwMutex(&g_mutex, "AvatarMutex", 0, 0, NULL);
    g_worker_running = 1;
    g_worker_thid = sceKernelCreateThread("AvatarWorker", avatar_worker_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (g_worker_thid >= 0) {
        sceKernelStartThread(g_worker_thid, 0, NULL);
    }
}

void avatar_cache_fini(void) {
    g_worker_running = 0;
    if (g_worker_thid >= 0) {
        sceKernelWaitThreadEnd(g_worker_thid, NULL, NULL);
        sceKernelDeleteThread(g_worker_thid);
        g_worker_thid = -1;
    }

    sceKernelLockLwMutex(&g_mutex, 1, NULL);
    for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
        if (g_slots[i].rgba_56) {
            free(g_slots[i].rgba_56);
            g_slots[i].rgba_56 = NULL;
        }
        if (g_slots[i].tex) {
            vita2d_free_texture(g_slots[i].tex);
            g_slots[i].tex = NULL;
        }
        g_slots[i].state = AV_EMPTY;
    }
    sceKernelUnlockLwMutex(&g_mutex, 1);
    sceKernelDeleteLwMutex(&g_mutex);
}

void avatar_cache_tick(void) {
    sceKernelLockLwMutex(&g_mutex, 1, NULL);
    for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
        if (g_slots[i].state == AV_DECODED && g_slots[i].rgba_56) {
            vita2d_texture *tex = vita2d_create_empty_texture(AVATAR_TEX_SIZE, AVATAR_TEX_SIZE);
            if (tex) {
                uint8_t *dst = (uint8_t *)vita2d_texture_get_datap(tex);
                unsigned int stride = vita2d_texture_get_stride(tex);
                for (int y = 0; y < AVATAR_TEX_SIZE; y++) {
                    memcpy(dst + y * stride,
                           g_slots[i].rgba_56 + y * AVATAR_TEX_SIZE * 4,
                           AVATAR_TEX_SIZE * 4);
                }
                vita2d_texture_set_filters(tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
                g_slots[i].tex = tex;
                g_slots[i].state = AV_READY;
            } else {
                g_slots[i].state = AV_FAILED;
            }
            free(g_slots[i].rgba_56);
            g_slots[i].rgba_56 = NULL;
        }
    }
    sceKernelUnlockLwMutex(&g_mutex, 1);
}

vita2d_texture *avatar_cache_get(const char *slug, const char *url) {
    if (!slug || !slug[0]) return NULL;

    vita2d_texture *ret = NULL;
    sceKernelLockLwMutex(&g_mutex, 1, NULL);

    int free_idx = -1;
    for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
        if (g_slots[i].state != AV_EMPTY && strcasecmp(g_slots[i].slug, slug) == 0) {
            if (g_slots[i].state == AV_READY) {
                ret = g_slots[i].tex;
            } else if (g_slots[i].state == AV_FAILED && url && url[0] && g_slots[i].url[0] == '\0') {
                // Reintentar si antes no tenia URL
                snprintf(g_slots[i].url, sizeof(g_slots[i].url), "%s", url);
                g_slots[i].state = AV_PENDING;
            }
            sceKernelUnlockLwMutex(&g_mutex, 1);
            return ret;
        }
        if (free_idx < 0 && g_slots[i].state == AV_EMPTY) {
            free_idx = i;
        }
    }

    // Si esta lleno, reciclar el primer slot listo o fallido
    if (free_idx < 0) {
        for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
            if (g_slots[i].state == AV_READY || g_slots[i].state == AV_FAILED) {
                free_idx = i;
                break;
            }
        }
    }

    if (free_idx >= 0) {
        if (g_slots[free_idx].tex) {
            vita2d_free_texture(g_slots[free_idx].tex);
            g_slots[free_idx].tex = NULL;
        }
        if (g_slots[free_idx].rgba_56) {
            free(g_slots[free_idx].rgba_56);
            g_slots[free_idx].rgba_56 = NULL;
        }
        memset(&g_slots[free_idx], 0, sizeof(AvatarSlot));
        snprintf(g_slots[free_idx].slug, sizeof(g_slots[free_idx].slug), "%s", slug);
        if (url && url[0]) {
            snprintf(g_slots[free_idx].url, sizeof(g_slots[free_idx].url), "%s", url);
        }
        g_slots[free_idx].state = AV_PENDING;
    }

    sceKernelUnlockLwMutex(&g_mutex, 1);
    return NULL;
}

void avatar_cache_clear(void) {
    sceKernelLockLwMutex(&g_mutex, 1, NULL);
    for (int i = 0; i < MAX_AVATAR_SLOTS; i++) {
        if (g_slots[i].rgba_56) {
            free(g_slots[i].rgba_56);
            g_slots[i].rgba_56 = NULL;
        }
        if (g_slots[i].tex) {
            vita2d_free_texture(g_slots[i].tex);
            g_slots[i].tex = NULL;
        }
        g_slots[i].state = AV_EMPTY;
        g_slots[i].slug[0] = '\0';
        g_slots[i].url[0] = '\0';
    }
    sceKernelUnlockLwMutex(&g_mutex, 1);

    SceUID dfd = sceIoDopen(CACHE_DIR);
    if (dfd >= 0) {
        SceIoDirent dir;
        memset(&dir, 0, sizeof(dir));
        while (sceIoDread(dfd, &dir) > 0) {
            if (strcmp(dir.d_name, ".") == 0 || strcmp(dir.d_name, "..") == 0) continue;
            char full[256];
            snprintf(full, sizeof(full), "%s/%s", CACHE_DIR, dir.d_name);
            sceIoRemove(full);
        }
        sceIoDclose(dfd);
    }
    kvita_log("Cache de avatares borrado");
}
