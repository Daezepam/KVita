// =============================================================================
// KVita - Reproductor HLS (Parte 3)
//
// Hilos por sesion:
//   * KVitaPlayer  (worker):  pasos 1-3 + demux/decodificacion FFmpeg continua
//   * KVitaHlsDl   (descarga): sigue la media playlist y baja los segmentos .ts
//                              EN ORDEN (por #EXT-X-MEDIA-SEQUENCE) a una cola
//   * KVitaAudio   (audio):   saca PCM 48 kHz estereo por sceAudioOut (BGM)
//
// El hilo principal (vita2d) solo llama a player_tick() / player_draw_video():
// elige el frame cuyo PTS toca segun el reloj (audio si existe, si no reloj de
// pared), lo copia a una textura y la GPU lo escala a 960x544.
// =============================================================================
#include "video_player.h"
#include "kick_api.h"
#include "vods.h"
#include "logger.h"
#include "i18n.h"
#include "hw_avcdec.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>

#include <psp2/audioout.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <vita2d.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Ajustes de rendimiento (cambiar aqui si algo va mal en la consola)
// ---------------------------------------------------------------------------
// Hilos de FFmpeg para H.264. DEBE ser 1 en la Vita: los pthreads que crea FFmpeg
// nacen con 32 KB de pila y el decodificador H.264 crashea dentro de ellos
// (C2-12828-1 en ff_h264_queue_decode_slice, visto en el core dump).
#define KV_DECODE_THREADS     1
#define KV_FAST_DECODE        1     // 1 = sin loop filter (mucho mas rapido, leve perdida de nitidez)
#define KV_FRAME_SLOTS        8     // frames en cola (en modo HW: texturas en CDRAM escritas por el decodificador)
#define KV_SEG_QUEUE_MAX      6     // segmentos .ts descargados por adelantado
#define KV_LIVE_START_SEGS    2     // al entrar, empezar N segmentos antes del final (latencia vs. colchon)
#define KV_RESYNC_PAUSE_US    (3ULL * 1000000ULL) // pausa mas larga que esto => al reanudar salta al directo

#define AUDIO_RATE            48000
#define AUDIO_GRAIN           1024
#define AUDIO_RING_FRAMES     AUDIO_RATE          // 1 s de colchon
#define AUDIO_PREBUFFER       (AUDIO_RATE / 5)    // 200 ms antes de empezar a sonar

#define URL_MAX               2048
#define MAX_PL_SEGMENTS       24

#define KV_ERR_NOVIDEO        (-30001)
#define KV_ERR_CODEC          (-30002)
#define KV_ERR_MEM            (-30003)
#define KV_ERR_HW             (-30004)  // el decodificador por hardware no da imagenes: usar software
#define KV_ERR_HD             (-30005)  // el decodificador HD (720p60) no da imagenes: usar el publico

#ifndef SCE_KERNEL_CPU_MASK_USER_1
#define SCE_KERNEL_CPU_MASK_USER_1 0x00020000
#endif
#ifndef SCE_KERNEL_CPU_MASK_USER_2
#define SCE_KERNEL_CPU_MASK_USER_2 0x00040000
#endif

// ---------------------------------------------------------------------------
// Estado compartido (protegido por g_mx salvo los flags volatile simples)
// ---------------------------------------------------------------------------
static SceKernelLwMutexWork g_mx;
static int g_inited = 0;

#define LOCK()   sceKernelLockLwMutex(&g_mx, 1, NULL)
#define UNLOCK() sceKernelUnlockLwMutex(&g_mx, 1)

// Peticion pendiente (la lanza player_tick cuando la sesion anterior termino)
static char          g_req_slug[64];
static QualityPreset g_req_quality = QUALITY_480;
static volatile int  g_pending_start = 0;

// Control de sesion
static volatile int         g_stop = 0;        // cancelar todo (usuario)
static volatile int         g_child_quit = 0;  // terminar hilos hijos (descarga / audio)
static volatile int         g_restart = 0;     // reabrir decodificador y saltar al directo
static volatile int         g_paused = 0;
static volatile PlayerState g_state = PLAYER_IDLE;
static volatile int         g_video_h = 0;
static SceUInt64            g_pause_start_us = 0;

static SceUID       g_worker_thid = -1;
static volatile int g_worker_alive = 0;
static char          g_slug[64];
static QualityPreset g_quality = QUALITY_480;

// Cola de segmentos .ts
typedef struct Segment {
    uint8_t *data;
    size_t size;
    size_t pos;
    long long seq;
    struct Segment *next;
} Segment;

// ---- Modo VOD (video grabado): se reproduce desde un segmento dado y se puede saltar ----
static int                g_req_vod = 0;
static char               g_req_vod_id[64];
static long long          g_req_vod_seq = 0;
static volatile int       g_vod = 0;            // la sesion actual es un VOD
static char               g_vod_id[64];
static volatile long long g_vod_cur_seq = 0;    // segmento que se esta reproduciendo
static volatile long long g_vod_seek = -1;      // destino pendiente de un salto
static volatile long long g_vod_total = 0;      // segmentos del video
static volatile int       g_vod_seg_dur = 10;   // segundos por segmento (EXTINF)
static volatile long long g_vod_from = 0;       // primer segmento a descargar
static char               g_vod_cache_id[64];   // ultimo VOD resuelto y su lista maestra (token ~1 h)
static char              *g_vod_cache_url = NULL;
static uint64_t           g_vod_cache_at = 0;
static long long          g_vod_target = -1;    // destino elegido con los botones (aun sin aplicar)
static uint64_t           g_vod_target_at = 0;  // momento en que se aplica (espera a que dejes de pulsar)

static Segment     *g_seg_head = NULL;
static Segment     *g_seg_tail = NULL;
static int          g_seg_count = 0;
static SceUID       g_dl_thid = -1;
static volatile int g_dl_alive = 0;
static volatile int g_dl_fatal = 0;
static volatile int g_dl_flush = 0;
static char         g_dl_err_code[32];
static StrId        g_dl_err_sum = STR_ERR_STREAM_ENDED;
static char         g_dl_err_detail[256];
static char         g_variant_url[URL_MAX];

// Cola de frames RGBA (orden de presentacion)
enum { SLOT_FREE = 0, SLOT_READY = 1, SLOT_SHOWING = 2, SLOT_RETIRING = 3 };
typedef struct {
    uint8_t *buf;            // modo software: RGBA en RAM
    vita2d_texture *tex;     // modo hardware: textura (CDRAM) donde escribe sceAvcdec
    double pts;
    int state;
    unsigned retire_tick;
} FrameSlot;

static FrameSlot g_slots[KV_FRAME_SLOTS];
static int g_nslots = KV_FRAME_SLOTS;       // slots en uso (el pool HW puede tener menos si no cabe en CDRAM)
static int g_q_read = 0, g_q_write = 0, g_q_count = 0;
static int g_fw = 0, g_fh = 0;
static int g_shown_in_session = 0;

// Decodificacion por hardware
static volatile int g_hw_mode = 0;        // 1 = la sesion actual usa sceAvcdec
static volatile int g_hw_off = 0;         // el HW fallo en este canal: el resto de sesiones van por software
static volatile int g_hd_off = 0;         // el HD interno fallo: usar el decodificador publico
static volatile int g_audio_only = 0;     // modo podcast: sin decodificar video
static volatile int g_vis_w = 0, g_vis_h = 0;
// Pool de texturas (lo crea/libera el hilo principal, que es el duenio de vita2d)
static volatile int g_pool_req = 0, g_pool_ready = 0, g_pool_failed = 0, g_pool_release = 0;
static int g_pool_req_w = 0, g_pool_req_h = 0;
static int g_pool_w = 0, g_pool_h = 0;
static int g_disp_slot = -1;              // slot que se esta mostrando (modo HW)
static unsigned g_tick = 0;

// Estadisticas para el log
static unsigned g_stat_vframes = 0, g_stat_aframes = 0, g_stat_shown = 0;

// Audio
static int16_t     *g_aring = NULL;
static int          g_aring_read = 0, g_aring_write = 0, g_aring_fill = 0; // en frames estereo
static double       g_audio_pts_end = 0.0;
static int          g_has_audio = 0;
static int          g_audio_started = 0;
static SceUID       g_audio_thid = -1;
static volatile int g_audio_run = 0;

// Reloj de pared (solo si el stream no tiene audio)
static int       g_wall_valid = 0;
static double    g_wall_pts = 0.0;
static SceUInt64 g_wall_us = 0;

// Solo hilo principal
static vita2d_texture *g_tex = NULL;
static int             g_tex_w = 0, g_tex_h = 0;
static int             g_has_shown = 0;
static SceUInt64       g_last_frame_us = 0;

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------
static SceUInt64 now_us(void) {
    return sceKernelGetProcessTimeWide();
}

static void sleep_ms(int ms) {
    sceKernelDelayThread((SceUInt)ms * 1000);
}

static void set_state(PlayerState st) {
    if (!g_stop) g_state = st;
}

static void set_error(const char *code, StrId summary, const char *detail) {
    if (g_stop) return;
    kvita_set_last_error(code, summary, detail);
    g_state = PLAYER_ERROR;
}

// Codigo legible a partir del retorno de kick_http_get
static void code_for(char *out, size_t n, const char *prefix, int r) {
    int v = -r;
    if (r == KICK_ERR_INIT)            snprintf(out, n, "E-MEM");
    else if (v >= 100 && v < 600)      snprintf(out, n, "E-%s-%d", prefix, v);
    else if (v > 0 && v < 100)         snprintf(out, n, "E-NET-%d", v);
    else                               snprintf(out, n, "E-%s-%d", prefix, r);
}

static StrId summary_for(int r) {
    int v = -r;
    if (r == KICK_ERR_INIT) return STR_ERR_MEMORY;
    if (v == 404 || v == 410) return STR_ERR_STREAM_ENDED;
    return STR_ERR_NETWORK;
}

// Copia URL sin query (los tokens de Kick no deben ir al log)
static void url_for_log(const char *url, char *out, size_t n) {
    snprintf(out, n, "%s", url ? url : "");
    char *q = strchr(out, '?');
    if (q) *q = '\0';
}

// Iterador de lineas seguro para hilos (strtok no lo es)
static char *next_line(char **cursor) {
    char *p = *cursor;
    if (!p || !*p) return NULL;
    char *start = p;
    while (*p && *p != '\n' && *p != '\r') p++;
    if (*p) {
        *p++ = '\0';
        while (*p == '\n' || *p == '\r') p++;
    }
    *cursor = p;
    // recortar espacios
    while (*start == ' ' || *start == '\t') start++;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t')) start[--len] = '\0';
    return start;
}

// Resuelve URLs relativas propagando la query (token) de la URL base
static void resolve_relative_url(const char *base_url, const char *rel, char *out, size_t max_len) {
    const char *query_in_base = strchr(base_url, '?');

    if (strncmp(rel, "http://", 7) == 0 || strncmp(rel, "https://", 8) == 0) {
        snprintf(out, max_len, "%s", rel);
    } else if (rel[0] == '/' && rel[1] == '/') {
        snprintf(out, max_len, "https:%s", rel);
    } else if (rel[0] == '/') {
        const char *scheme_end = strstr(base_url, "://");
        const char *host_start = scheme_end ? scheme_end + 3 : base_url;
        const char *slash = strchr(host_start, '/');
        size_t host_len = slash ? (size_t)(slash - base_url) : strlen(base_url);
        if (host_len >= max_len) host_len = max_len - 1;
        memcpy(out, base_url, host_len);
        out[host_len] = '\0';
        strncat(out, rel, max_len - strlen(out) - 1);
    } else {
        const char *end = query_in_base ? query_in_base : base_url + strlen(base_url);
        const char *last_slash = NULL;
        for (const char *p = end - 1; p >= base_url; p--) {
            if (*p == '/') { last_slash = p; break; }
        }
        if (!last_slash) {
            snprintf(out, max_len, "%s", rel);
        } else {
            size_t prefix = (size_t)(last_slash - base_url) + 1;
            if (prefix >= max_len) prefix = max_len - 1;
            memcpy(out, base_url, prefix);
            out[prefix] = '\0';
            strncat(out, rel, max_len - strlen(out) - 1);
        }
    }

    if (query_in_base && strchr(out, '?') == NULL) {
        strncat(out, query_in_base, max_len - strlen(out) - 1);
    }
}

// ---------------------------------------------------------------------------
// Reloj de presentacion (llamar con g_mx tomado)
// ---------------------------------------------------------------------------
static int clock_get_locked(double *out) {
    if (g_has_audio) {
        if (!g_audio_started) return 0;
        *out = g_audio_pts_end - (double)(g_aring_fill + AUDIO_GRAIN) / (double)AUDIO_RATE;
        return 1;
    }
    if (!g_wall_valid) return 0;
    if (g_paused) {
        *out = g_wall_pts;
    } else {
        *out = g_wall_pts + (double)(now_us() - g_wall_us) / 1000000.0;
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Playlists HLS
// ---------------------------------------------------------------------------
// Elige la variante: altura exacta (360/480) > la mayor por debajo > la menor por encima.
// A igualdad de altura prefiere menos fps (30 antes que 60).
static int choose_variant(char *text, const char *master_url, QualityPreset q,
                          char *out_url, size_t out_len, int *out_h) {
    const int target = (q == QUALITY_360) ? 360 : (q == QUALITY_720) ? 720 : 480;
    char best_uri[URL_MAX] = "";
    int best_h = -1, best_fps = 999, best_rank = 99;
    char any_uri[URL_MAX] = "";

    int pending = 0, cur_h = 0, cur_fps = 30;
    int saw_stream_inf = 0;
    char *cursor = text;
    char *line;

    while ((line = next_line(&cursor)) != NULL) {
        if (strncmp(line, "#EXT-X-STREAM-INF:", 18) == 0) {
            saw_stream_inf = 1;
            pending = 1;
            cur_h = 0;
            cur_fps = 30;
            const char *res = strstr(line, "RESOLUTION=");
            if (res) {
                int w = 0, h = 0;
                if (sscanf(res + 11, "%dx%d", &w, &h) == 2) cur_h = h;
            }
            const char *fr = strstr(line, "FRAME-RATE=");
            if (fr) cur_fps = (int)(atof(fr + 11) + 0.5);
            if (strstr(line, "audio_only")) cur_h = 0;
            continue;
        }
        if (line[0] == '#' || line[0] == '\0') continue;
        if (!pending) continue;
        pending = 0;

        if (!any_uri[0]) snprintf(any_uri, sizeof(any_uri), "%s", line);
        if (cur_h <= 0) continue;

        int rank;
        if (cur_h == target)      rank = 0;
        else if (cur_h < target)  rank = 1;
        else                      rank = 2;

        int better = 0;
        if (best_h < 0 || rank < best_rank) {
            better = 1;
        } else if (rank == best_rank) {
            if (rank == 1 && cur_h > best_h) better = 1;           // la mayor por debajo
            else if (rank == 2 && cur_h < best_h) better = 1;      // la menor por encima
            else if (cur_h == best_h && cur_fps < best_fps) better = 1;
        }
        if (better) {
            snprintf(best_uri, sizeof(best_uri), "%s", line);
            best_h = cur_h;
            best_fps = cur_fps;
            best_rank = rank;
        }
    }

    if (!saw_stream_inf) {
        // Ya era una media playlist
        snprintf(out_url, out_len, "%s", master_url);
        *out_h = 0;
        return 0;
    }

    const char *chosen = best_uri[0] ? best_uri : any_uri;
    if (!chosen[0]) return -1;
    resolve_relative_url(master_url, chosen, out_url, out_len);
    *out_h = (best_h > 0) ? best_h : 0;
    return 0;
}

typedef struct {
    long long seq;
    char url[URL_MAX];
} SegRef;

// Parsea una media playlist. Devuelve el numero de segmentos (los ultimos max_refs).
// min_seq >= 0 (VOD): guarda los max_refs segmentos a partir de min_seq (en vez de los ultimos)
// y en *out_total el numero total de segmentos.
static int parse_media_playlist_ex(char *text, const char *base_url, SegRef *refs, int max_refs,
                                   int *out_has_seq, int *out_target, int *out_ended,
                                   long long min_seq, long long *out_total, int *out_segdur) {
    long long media_seq = 0;
    int has_seq = 0, target = 2, ended = 0;
    int count = 0;
    long long idx = 0;
    char *cursor = text;
    char *line;

    while ((line = next_line(&cursor)) != NULL) {
        if (line[0] == '#') {
            if (strncmp(line, "#EXT-X-MEDIA-SEQUENCE:", 22) == 0) {
                media_seq = atoll(line + 22);
                has_seq = 1;
            } else if (strncmp(line, "#EXT-X-TARGETDURATION:", 22) == 0) {
                target = atoi(line + 22);
            } else if (strncmp(line, "#EXT-X-ENDLIST", 14) == 0) {
                ended = 1;
            } else if (out_segdur && strncmp(line, "#EXTINF:", 8) == 0 && *out_segdur <= 0) {
                int d = (int)(atof(line + 8) + 0.5);
                if (d > 0) *out_segdur = d;
            }
            continue;
        }
        if (line[0] == '\0') continue;

        if (min_seq >= 0) {
            long long sq = media_seq + idx;
            idx++;
            if (sq < min_seq || count >= max_refs) continue;
            refs[count].seq = sq;
            resolve_relative_url(base_url, line, refs[count].url, sizeof(refs[count].url));
            count++;
            continue;
        }
        if (count == max_refs) {
            memmove(&refs[0], &refs[1], sizeof(SegRef) * (size_t)(max_refs - 1));
            count--;
        }
        refs[count].seq = media_seq + idx;
        resolve_relative_url(base_url, line, refs[count].url, sizeof(refs[count].url));
        count++;
        idx++;
    }

    if (out_total) *out_total = idx;
    if (target < 1) target = 1;
    if (target > 10) target = 10;
    if (out_has_seq) *out_has_seq = has_seq;
    if (out_target) *out_target = target;
    if (out_ended) *out_ended = ended;
    return count;
}

static int parse_media_playlist(char *text, const char *base_url, SegRef *refs, int max_refs,
                                int *out_has_seq, int *out_target, int *out_ended) {
    return parse_media_playlist_ex(text, base_url, refs, max_refs, out_has_seq, out_target, out_ended, -1, NULL, NULL);
}

// ---------------------------------------------------------------------------
// Cola de segmentos
// ---------------------------------------------------------------------------
static void seg_queue_clear_locked(void) {
    Segment *s = g_seg_head;
    while (s) {
        Segment *n = s->next;
        free(s->data);
        free(s);
        s = n;
    }
    g_seg_head = g_seg_tail = NULL;
    g_seg_count = 0;
}

static int seg_queue_push(uint8_t *data, size_t size, long long seq) {
    Segment *s = (Segment *)malloc(sizeof(Segment));
    if (!s) return -1;
    s->data = data;
    s->size = size;
    s->pos = 0;
    s->seq = seq;
    s->next = NULL;
    LOCK();
    if (g_seg_tail) g_seg_tail->next = s;
    else g_seg_head = s;
    g_seg_tail = s;
    g_seg_count++;
    UNLOCK();
    return 0;
}

static int seg_queue_count(void) {
    LOCK();
    int c = g_seg_count;
    UNLOCK();
    return c;
}

static void dl_set_fatal(const char *code, StrId sum, const char *detail) {
    LOCK();
    snprintf(g_dl_err_code, sizeof(g_dl_err_code), "%s", code);
    g_dl_err_sum = sum;
    snprintf(g_dl_err_detail, sizeof(g_dl_err_detail), "%s", detail ? detail : "");
    g_dl_fatal = 1;
    UNLOCK();
    kvita_log("HLS fatal %s: %s", code, detail ? detail : "");
}

// Espera ms en pasos cortos; devuelve 1 si hay que salir o vaciar
static int dl_wait(int ms) {
    for (int t = 0; t < ms; t += 20) {
        if (g_child_quit || g_dl_flush) return 1;
        sleep_ms(20);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Hilo de descarga HLS
// ---------------------------------------------------------------------------
static int downloader_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    KickHttp *http = kick_http_new(&g_child_quit);
    SegRef *refs = (SegRef *)malloc(sizeof(SegRef) * MAX_PL_SEGMENTS);
    if (!http || !refs) {
        dl_set_fatal("E-MEM", STR_ERR_MEMORY, "downloader alloc");
        goto done;
    }

    long long last_seq = -1;
    char last_url[URL_MAX] = "";
    int pl_err = 0, seg_err = 0;
    char logbuf[256];

    while (!g_child_quit) {
        if (g_dl_flush) {
            LOCK();
            seg_queue_clear_locked();
            UNLOCK();
            last_seq = -1;
            last_url[0] = '\0';
            if (g_vod) {
                long long to = (g_vod_seek >= 0) ? g_vod_seek : g_vod_cur_seq;
                g_vod_seek = -1;
                g_vod_from = to;
                g_vod_cur_seq = to;
                kvita_log("VOD: saltando al segmento %lld", to);
            } else {
                kvita_log("HLS: cola vaciada, saltando al directo");
            }
            g_dl_flush = 0;
        }
        if (g_paused) { sleep_ms(50); continue; }
        if (seg_queue_count() >= KV_SEG_QUEUE_MAX) { sleep_ms(50); continue; }

        // 1. Recargar media playlist
        void *pl = NULL;
        size_t pl_size = 0;
        int r = kick_http_get(http, g_variant_url, &pl, &pl_size, NULL);
        if (r != 0 || !pl) {
            if (g_child_quit) break;
            pl_err++;
            kvita_log("HLS: error playlist %d (intento %d)", r, pl_err);
            int v = -r;
            if (pl_err >= 8 || ((v == 403 || v == 404 || v == 410) && pl_err >= 3)) {
                char code[32];
                code_for(code, sizeof(code), "HLS", r);
                snprintf(logbuf, sizeof(logbuf), "media playlist ret=%d tras %d intentos", r, pl_err);
                dl_set_fatal(code, summary_for(r), logbuf);
                break;
            }
            dl_wait(1000);
            continue;
        }
        pl_err = 0;

        int has_seq = 0, target = 2, ended = 0;
        int n;
        if (g_vod) {
            long long total = 0;
            int sd = 0;
            long long from = (last_seq >= 0) ? last_seq + 1 : g_vod_from;
            n = parse_media_playlist_ex((char *)pl, g_variant_url, refs, MAX_PL_SEGMENTS, &has_seq, &target, &ended,
                                        from, &total, &sd);
            g_vod_total = total;
            if (sd > 0) g_vod_seg_dur = sd;
            if (n == 0 && total > 0 && from >= total) {     // fin del video
                free(pl);
                dl_set_fatal("E-VOD-END", STR_ERR_STREAM_ENDED, "fin del VOD");
                break;
            }
            if (n == 0) {                                     // lista sin segmentos: aun procesandose
                kvita_log("VOD: lista sin segmentos (total %lld, desde %lld): %.300s", total, from, (char *)pl);
                free(pl);
                dl_set_fatal("E-VOD-EMPTY", STR_ERR_VOD_NOT_READY, "VOD sin segmentos");
                break;
            }
        } else {
            n = parse_media_playlist((char *)pl, g_variant_url, refs, MAX_PL_SEGMENTS, &has_seq, &target, &ended);
        }
        free(pl);

        if (n <= 0) {
            pl_err++;
            if (pl_err >= 8) {
                dl_set_fatal("E-HLS-EMPTY", STR_ERR_STREAM_ENDED, "media playlist sin segmentos");
                break;
            }
            dl_wait(1000);
            continue;
        }

        // 2. Decidir desde que segmento seguir
        int start = 0;
        if (g_vod) {
            start = 0;                       // la ventana ya empieza en el siguiente segmento
        } else if (has_seq) {
            if (last_seq < 0) {
                start = n - KV_LIVE_START_SEGS;
                if (start < 0) start = 0;
            } else {
                while (start < n && refs[start].seq <= last_seq) start++;
                if (start == 0 && refs[0].seq > last_seq + 1) {
                    kvita_log("HLS: hueco de %lld segmentos", refs[0].seq - last_seq - 1);
                }
            }
        } else {
            int found = -1;
            if (last_url[0]) {
                for (int i = n - 1; i >= 0; i--) {
                    if (strcmp(refs[i].url, last_url) == 0) { found = i; break; }
                }
            }
            if (found >= 0) start = found + 1;
            else {
                start = n - KV_LIVE_START_SEGS;
                if (start < 0) start = 0;
            }
        }

        // 3. Descargar segmentos nuevos en orden
        int new_count = 0;
        for (int i = start; i < n && !g_child_quit && !g_dl_flush; i++) {
            while (!g_child_quit && !g_dl_flush && seg_queue_count() >= KV_SEG_QUEUE_MAX) sleep_ms(30);
            if (g_child_quit || g_dl_flush) break;

            void *seg = NULL;
            size_t seg_size = 0;
            int sr = kick_http_get(http, refs[i].url, &seg, &seg_size, NULL);
            last_seq = refs[i].seq;
            snprintf(last_url, sizeof(last_url), "%s", refs[i].url);

            if (sr != 0 || !seg || seg_size < 188) {
                if (seg) free(seg);
                if (g_child_quit) break;
                seg_err++;
                url_for_log(refs[i].url, logbuf, sizeof(logbuf));
                kvita_log("HLS: error segmento %d: %s", sr, logbuf);
                if (seg_err >= 6) {
                    char code[32];
                    code_for(code, sizeof(code), "SEG", sr);
                    char det[256];
                    snprintf(det, sizeof(det), "segmento ret=%d (%d seguidos)", sr, seg_err);
                    dl_set_fatal(code, summary_for(sr), det);
                    goto done;
                }
                continue;
            }

            seg_err = 0;
            if (seg_queue_push((uint8_t *)seg, seg_size, refs[i].seq) != 0) {
                free(seg);
                dl_set_fatal("E-MEM", STR_ERR_MEMORY, "seg_queue_push");
                goto done;
            }
            new_count++;
        }

        if (ended && new_count == 0 && !g_vod) {
            dl_set_fatal("E-HLS-END", STR_ERR_STREAM_ENDED, "EXT-X-ENDLIST");
            break;
        }

        // 4. Esperar a la siguiente recarga (en VOD no hace falta: la cola marca el ritmo)
        if (g_vod && new_count > 0) continue;
        int wait = (new_count > 0) ? target * 500 : target * 300;
        if (wait < 300) wait = 300;
        if (wait > 2000) wait = 2000;
        dl_wait(wait);
    }

done:
    if (refs) free(refs);
    if (http) kick_http_free(http);
    g_dl_alive = 0;
    return 0;
}

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------
static int audio_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, AUDIO_GRAIN, AUDIO_RATE, SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) {
        kvita_log("Audio: sceAudioOutOpenPort fallo 0x%08X (solo video)", port);
        LOCK();
        g_has_audio = 0;
        UNLOCK();
        return 0;
    }
    kvita_log("Audio: puerto 0x%08X abierto (48 kHz estereo)", port);
    int vols[2] = { SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB };
    sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vols);

    int16_t *out = (int16_t *)memalign(64, AUDIO_GRAIN * 2 * sizeof(int16_t));
    if (!out) {
        kvita_log("Audio: sin memoria para el buffer de salida");
        sceAudioOutReleasePort(port);
        LOCK();
        g_has_audio = 0;
        UNLOCK();
        return 0;
    }

    while (g_audio_run && !g_child_quit) {
        int have = 0;
        LOCK();
        int need = g_audio_started ? AUDIO_GRAIN : AUDIO_PREBUFFER;
        if (!g_paused && g_aring && g_aring_fill >= need) {
            int first = AUDIO_RING_FRAMES - g_aring_read;
            if (first > AUDIO_GRAIN) first = AUDIO_GRAIN;
            memcpy(out, g_aring + g_aring_read * 2, (size_t)first * 4);
            if (first < AUDIO_GRAIN) {
                memcpy(out + first * 2, g_aring, (size_t)(AUDIO_GRAIN - first) * 4);
            }
            g_aring_read = (g_aring_read + AUDIO_GRAIN) % AUDIO_RING_FRAMES;
            g_aring_fill -= AUDIO_GRAIN;
            g_audio_started = 1;
            have = 1;
        }
        UNLOCK();

        if (!have) memset(out, 0, AUDIO_GRAIN * 4);
        sceAudioOutOutput(port, out); // bloquea ~21 ms: marca el ritmo
    }

    sceAudioOutOutput(port, NULL);
    sceAudioOutReleasePort(port);
    free(out);
    return 0;
}

// Empuja PCM al anillo (espera si esta lleno). pts_start en segundos.
static int audio_push(const int16_t *pcm, int frames, double pts_start) {
    int off = 0;
    while (off < frames) {
        if (g_stop || g_restart) return -1;
        LOCK();
        int space = AUDIO_RING_FRAMES - g_aring_fill;
        if (space > 0 && g_aring) {
            int n = frames - off;
            if (n > space) n = space;
            int first = AUDIO_RING_FRAMES - g_aring_write;
            if (first > n) first = n;
            memcpy(g_aring + g_aring_write * 2, pcm + off * 2, (size_t)first * 4);
            if (first < n) memcpy(g_aring, pcm + (off + first) * 2, (size_t)(n - first) * 4);
            g_aring_write = (g_aring_write + n) % AUDIO_RING_FRAMES;
            g_aring_fill += n;
            off += n;
            g_audio_pts_end = pts_start + (double)off / (double)AUDIO_RATE;
        }
        int has_audio = g_has_audio;
        UNLOCK();
        if (!has_audio) return 0; // el audio se desactivo: descartar
        if (off < frames) sleep_ms(3);
    }
    return 0;
}

static void audio_thread_start(void) {
    g_audio_run = 1;
    // Prioridad 0x40: la mas alta permitida a una app de usuario (0x40..0xBF). Con 0x30 la
    // creacion fallaba y no habia sonido.
    g_audio_thid = sceKernelCreateThread("KVitaAudio", audio_thread, 0x40, 64 * 1024, 0, SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (g_audio_thid >= 0) {
        sceKernelStartThread(g_audio_thid, 0, NULL);
        kvita_log("Audio: hilo iniciado");
    } else {
        kvita_log("Audio: no se pudo crear el hilo 0x%08X (solo video)", (unsigned)g_audio_thid);
        g_audio_run = 0;
        LOCK();
        g_has_audio = 0;
        UNLOCK();
    }
}

static void audio_thread_stop(void) {
    g_audio_run = 0;
    if (g_audio_thid >= 0) {
        sceKernelWaitThreadEnd(g_audio_thid, NULL, NULL);
        sceKernelDeleteThread(g_audio_thid);
        g_audio_thid = -1;
    }
}

// ---------------------------------------------------------------------------
// Cola de frames
// ---------------------------------------------------------------------------
static void frames_reset_locked(void) {
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        if (g_slots[i].state == SLOT_READY) g_slots[i].state = SLOT_FREE;
    }
    g_q_read = g_q_write = g_q_count = 0;
}

static int any_slot_showing_locked(void) {
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        if (g_slots[i].state == SLOT_SHOWING) return 1;
    }
    return 0;
}

static void frames_free_locked(void) {
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        if (g_slots[i].buf) free(g_slots[i].buf);
        g_slots[i].buf = NULL;
        g_slots[i].state = SLOT_FREE;
    }
    g_q_read = g_q_write = g_q_count = 0;
    g_fw = g_fh = 0;
}

// (Re)crea los buffers RGBA para un tamano dado. Espera a que el hilo principal suelte el suyo.
static int frames_alloc(int w, int h) {
    for (;;) {
        if (g_stop || g_restart) return -1;
        LOCK();
        if (!any_slot_showing_locked()) break;
        UNLOCK();
        sleep_ms(2);
    }
    // g_mx tomado
    frames_free_locked();
    size_t sz = (size_t)w * (size_t)h * 4;
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        g_slots[i].buf = (uint8_t *)memalign(64, sz);
        if (!g_slots[i].buf) {
            frames_free_locked();
            UNLOCK();
            return KV_ERR_MEM;
        }
    }
    g_fw = w;
    g_fh = h;
    g_nslots = KV_FRAME_SLOTS;
    UNLOCK();
    kvita_log("Video: buffers %dx%d x%d", w, h, KV_FRAME_SLOTS);
    return 0;
}

// Devuelve un slot libre para escribir. Si la cola esta llena y el audio se esta
// quedando sin datos, descarta el frame mas viejo para no bloquear el audio.
static int frame_slot_acquire(void) {
    for (;;) {
        if (g_stop || g_restart) return -1;
        LOCK();
        if (g_q_count < g_nslots && g_slots[g_q_write].state == SLOT_FREE) {
            int idx = g_q_write;
            UNLOCK();
            return idx;
        }
        if (g_q_count == g_nslots) {
            int audio_low = g_has_audio && (!g_audio_started || g_aring_fill < AUDIO_RATE / 4);
            if (audio_low && !g_paused) {
                g_slots[g_q_read].state = SLOT_FREE;
                g_q_read = (g_q_read + 1) % g_nslots;
                g_q_count--;
                UNLOCK();
                continue;
            }
        }
        UNLOCK();
        sleep_ms(2);
    }
}

static void frame_slot_commit(int idx, double pts) {
    LOCK();
    g_slots[idx].pts = pts;
    g_slots[idx].state = SLOT_READY;
    g_q_write = (idx + 1) % g_nslots;
    g_q_count++;
    UNLOCK();
}

// Dos slots consecutivos libres (el decodificador HW puede entregar 2 imagenes por llamada)
static int frame_slot_acquire2(int *i0, int *i1) {
    for (;;) {
        if (g_stop || g_restart) return -1;
        LOCK();
        int a = g_q_write, b = (g_q_write + 1) % g_nslots;
        if (g_q_count <= g_nslots - 2 && g_slots[a].state == SLOT_FREE && g_slots[b].state == SLOT_FREE) {
            *i0 = a;
            *i1 = b;
            UNLOCK();
            return 0;
        }
        if (g_q_count > 0 && !g_paused) {
            int audio_low = g_has_audio && (!g_audio_started || g_aring_fill < AUDIO_RATE / 4);
            if (audio_low) {
                g_slots[g_q_read].state = SLOT_FREE;
                g_q_read = (g_q_read + 1) % g_nslots;
                g_q_count--;
                UNLOCK();
                continue;
            }
        }
        UNLOCK();
        sleep_ms(2);
    }
}

// Pide al hilo principal un pool de texturas w x h y espera a que este listo
static int pool_ensure(int w, int h) {
    LOCK();
    if (g_pool_ready && !g_pool_release && !g_pool_req && !g_pool_failed && g_pool_w == w && g_pool_h == h) {
        UNLOCK();
        return 0;
    }
    g_pool_req_w = w;
    g_pool_req_h = h;
    g_pool_failed = 0;
    g_pool_ready = 0;
    g_pool_req = 1;
    UNLOCK();
    for (int t = 0; t < 3000; t += 5) {
        if (g_stop) return -1;
        if (g_pool_ready) return g_pool_failed ? -1 : 0;
        sleep_ms(5);
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Decodificacion
// ---------------------------------------------------------------------------
static int avio_read_cb(void *opaque, uint8_t *buf, int buf_size) {
    (void)opaque;
    for (;;) {
        if (g_stop || g_restart) return AVERROR_EOF;
        LOCK();
        Segment *s = g_seg_head;
        if (s) {
            if (s->pos == 0 && g_vod) g_vod_cur_seq = s->seq;
            size_t left = s->size - s->pos;
            int n = (left < (size_t)buf_size) ? (int)left : buf_size;
            memcpy(buf, s->data + s->pos, (size_t)n);
            s->pos += (size_t)n;
            if (s->pos >= s->size) {
                g_seg_head = s->next;
                if (!g_seg_head) g_seg_tail = NULL;
                g_seg_count--;
                free(s->data);
                free(s);
            }
            UNLOCK();
            return n;
        }
        int fatal = g_dl_fatal;
        UNLOCK();
        if (fatal) return AVERROR_EOF;
        sleep_ms(5);
    }
}

static int interrupt_cb(void *opaque) {
    (void)opaque;
    return (g_stop || g_restart) ? 1 : 0;
}

typedef struct {
    AVFormatContext *fmt;
    AVIOContext *avio;
    AVCodecContext *vctx;
    AVCodecContext *actx;
    struct SwsContext *sws;
    SwrContext *swr;
    AVFrame *frame;
    AVPacket *pkt;
    int vidx, aidx;
    int16_t *pcm;
    int pcm_cap;          // en frames estereo
    double last_vpts;
    double next_apts;
    int late_drops;
    int video_since_audio;
    int sws_w, sws_h, sws_fmt;
    int audio_thread_on;
    int hw;                 // 1 = video por sceAvcdec
    int hw_errors;
    int hw_have_key;
    unsigned hw_pics, hw_pics_seen, hd_units;
    double frame_dur;
    int swr_rate, swr_fmt, swr_ch, swr_fail;
} DecodeSession;

static void session_close(DecodeSession *d) {
    if (d->audio_thread_on) {
        audio_thread_stop();
        d->audio_thread_on = 0;
    }
    if (d->sws) sws_freeContext(d->sws);
    if (d->swr) swr_free(&d->swr);
    if (d->vctx) avcodec_free_context(&d->vctx);
    if (d->actx) avcodec_free_context(&d->actx);
    if (d->frame) av_frame_free(&d->frame);
    if (d->pkt) av_packet_free(&d->pkt);
    if (d->fmt) avformat_close_input(&d->fmt);
    if (d->avio) {
        av_freep(&d->avio->buffer);
        avio_context_free(&d->avio);
    }
    if (d->pcm) free(d->pcm);
    if (d->hw) hwdec_close();
    memset(d, 0, sizeof(*d));
}

static int open_video_codec(DecodeSession *d) {
    AVCodecParameters *par = d->fmt->streams[d->vidx]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec) return KV_ERR_CODEC;
    d->vctx = avcodec_alloc_context3(codec);
    if (!d->vctx) return KV_ERR_MEM;
    avcodec_parameters_to_context(d->vctx, par);
    d->vctx->thread_count = KV_DECODE_THREADS;
    d->vctx->thread_type  = (KV_DECODE_THREADS > 1) ? (FF_THREAD_FRAME | FF_THREAD_SLICE) : 0;
#if KV_FAST_DECODE
    d->vctx->skip_loop_filter = AVDISCARD_ALL;
    d->vctx->flags2 |= AV_CODEC_FLAG2_FAST;
#endif
    int r = avcodec_open2(d->vctx, codec, NULL);
    if (r < 0) return KV_ERR_CODEC;
    kvita_log("Video: %s %dx%d", codec->name, d->vctx->width, d->vctx->height);
    return 0;
}

static int open_audio_codec(DecodeSession *d) {
    AVCodecParameters *par = d->fmt->streams[d->aidx]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec) return -1;
    d->actx = avcodec_alloc_context3(codec);
    if (!d->actx) return -1;
    avcodec_parameters_to_context(d->actx, par);
    if (avcodec_open2(d->actx, codec, NULL) < 0) return -1;
    // El conversor (swr) se crea con el primer frame decodificado: en directo, al abrir,
    // FFmpeg a menudo aun no conoce canales / frecuencia y swr fallaba (=> sin audio).

    d->pcm_cap = 8192;
    d->pcm = (int16_t *)malloc((size_t)d->pcm_cap * 4);
    if (!d->pcm) return -1;
    kvita_log("Audio: %s %d Hz %d ch", codec->name, d->actx->sample_rate, d->actx->ch_layout.nb_channels);
    return 0;
}

static int handle_video_frame(DecodeSession *d, int *got_frame) {
    AVFrame *f = d->frame;
    AVRational tb = d->fmt->streams[d->vidx]->time_base;
    double pts;
    if (f->best_effort_timestamp != AV_NOPTS_VALUE) pts = (double)f->best_effort_timestamp * av_q2d(tb);
    else pts = d->last_vpts + 1.0 / 30.0;
    d->last_vpts = pts;

    // Si vamos tarde respecto al reloj, saltar conversion (y frames no-referencia)
    LOCK();
    double clk = 0.0;
    int cv = clock_get_locked(&clk);
    int shown = g_shown_in_session;
    UNLOCK();
    if (cv && shown && pts < clk - 0.12 && pts > clk - 1.5) {
        d->late_drops++;
        if (d->late_drops >= 4) d->vctx->skip_frame = AVDISCARD_NONREF;
        return 0;
    }
    d->late_drops = 0;
    if (d->vctx->skip_frame != AVDISCARD_DEFAULT) d->vctx->skip_frame = AVDISCARD_DEFAULT;

    if (f->width != g_fw || f->height != g_fh) {
        int r = frames_alloc(f->width, f->height);
        if (r != 0) return (r == KV_ERR_MEM) ? r : 0;
    }

    if (!d->sws || d->sws_w != f->width || d->sws_h != f->height || d->sws_fmt != f->format) {
        d->sws = sws_getCachedContext(d->sws, f->width, f->height, (enum AVPixelFormat)f->format,
                                      f->width, f->height, AV_PIX_FMT_RGBA,
                                      SWS_POINT, NULL, NULL, NULL);
        if (!d->sws) return KV_ERR_CODEC;
        d->sws_w = f->width;
        d->sws_h = f->height;
        d->sws_fmt = f->format;
    }

    int idx = frame_slot_acquire();
    if (idx < 0) return 0;

    uint8_t *dst[4] = { g_slots[idx].buf, NULL, NULL, NULL };
    int dst_ls[4] = { f->width * 4, 0, 0, 0 };
    sws_scale(d->sws, (const uint8_t * const *)f->data, f->linesize, 0, f->height, dst, dst_ls);
    frame_slot_commit(idx, pts);
    g_stat_vframes++;

    if (!*got_frame) {
        *got_frame = 1;
        set_state(PLAYER_PLAYING);
    }

    // Si hay pista de audio pero no produce nada, pasar a reloj de pared
    if (d->aidx >= 0) {
        d->video_since_audio++;
        if (d->video_since_audio > 150) {
            LOCK();
            if (g_has_audio) {
                g_has_audio = 0;
                g_wall_valid = 0;
                kvita_log("Audio: sin datos, sigo solo con video");
            }
            UNLOCK();
            d->video_since_audio = 0;
        }
    }
    return 0;
}

static void handle_audio_frame(DecodeSession *d) {
    AVFrame *f = d->frame;
    AVRational tb = d->fmt->streams[d->aidx]->time_base;
    double pts = (f->best_effort_timestamp != AV_NOPTS_VALUE)
               ? (double)f->best_effort_timestamp * av_q2d(tb)
               : d->next_apts;

    if (f->sample_rate <= 0 || f->nb_samples <= 0) return;
    int ch = f->ch_layout.nb_channels;
    if (!d->swr || d->swr_rate != f->sample_rate || d->swr_fmt != f->format || d->swr_ch != ch) {
        if (d->swr) swr_free(&d->swr);
        AVChannelLayout in_l;
        memset(&in_l, 0, sizeof(in_l));
        if (ch > 0) av_channel_layout_copy(&in_l, &f->ch_layout);
        else av_channel_layout_default(&in_l, 2);
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        int r = swr_alloc_set_opts2(&d->swr, &stereo, AV_SAMPLE_FMT_S16, AUDIO_RATE,
                                    &in_l, (enum AVSampleFormat)f->format, f->sample_rate, 0, NULL);
        if (r >= 0 && d->swr) r = swr_init(d->swr);
        av_channel_layout_uninit(&in_l);
        if (r < 0 || !d->swr) {
            if (d->swr) swr_free(&d->swr);
            if (d->swr_fail++ < 3) kvita_log("Audio: swr fallo (%d Hz, %d ch, fmt %d) ret=%d", f->sample_rate, ch, f->format, r);
            return;
        }
        d->swr_rate = f->sample_rate;
        d->swr_fmt = f->format;
        d->swr_ch = ch;
        kvita_log("Audio: conversor listo %d Hz, %d canales, fmt %d -> 48000 Hz estereo", f->sample_rate, ch, f->format);
    }

    int out_max = swr_get_out_samples(d->swr, f->nb_samples);
    if (out_max <= 0) return;
    if (out_max > d->pcm_cap) {
        int16_t *np = (int16_t *)realloc(d->pcm, (size_t)out_max * 4);
        if (!np) return;
        d->pcm = np;
        d->pcm_cap = out_max;
    }

    uint8_t *out[1] = { (uint8_t *)d->pcm };
    int n = swr_convert(d->swr, out, out_max, (const uint8_t **)f->extended_data, f->nb_samples);
    if (n <= 0) return;

    d->video_since_audio = 0;
    d->next_apts = pts + (double)n / (double)AUDIO_RATE;
    g_stat_aframes++;
    audio_push(d->pcm, n, pts);
}

// Video por hardware: la unidad de acceso va directa a sceAvcdec, que escribe en las texturas
// 1 si la unidad de acceso trae SPS (NAL tipo 7): el decodificador debe empezar por una de estas
static int au_has_sps(const uint8_t *b, int n) {
    for (int i = 0; i + 3 < n; i++) {
        if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1 && (b[i + 3] & 0x1F) == 7) return 1;
    }
    return 0;
}

// Slot libre sin esperar (para sacar imagenes extra del decodificador HD)
static int frame_slot_try_acquire(void) {
    LOCK();
    int idx = -1;
    if (g_q_count < g_nslots && g_slots[g_q_write].state == SLOT_FREE) idx = g_q_write;
    UNLOCK();
    return idx;
}

static void hw_commit_picture(DecodeSession *d, int slot, int64_t opts, int *got_frame) {
    double pts = (opts >= 0) ? (double)opts / 90000.0 : d->last_vpts + d->frame_dur;
    d->last_vpts = pts;
    frame_slot_commit(slot, pts);
    g_stat_vframes++;
    d->hw_pics++;
    if (!*got_frame) {
        *got_frame = 1;
        kvita_log("HW%s: primera imagen %dx%d", hwdec_is_hd() ? " (HD)" : "", g_vis_w, g_vis_h);
        set_state(PLAYER_PLAYING);
    }
}

// HD: no dejar que el decodificador acumule mas de 12 unidades sin sacar imagenes
static void hd_keep_close(DecodeSession *d, int *got_frame) {
    int empty = 0;
    while (hwdec_pending() >= 12 && !g_stop && !g_restart) {
        int si = frame_slot_acquire();
        if (si < 0) return;
        int64_t op = HWDEC_NO_PTS;
        int vw = g_vis_w, vh = g_vis_h;
        int g = hwdec_get_ready(vita2d_texture_get_datap(g_slots[si].tex), &op, &vw, &vh);
        if (g < 0) return;
        if (g > 0) {
            if (vw > 0) g_vis_w = vw;
            if (vh > 0) g_vis_h = vh;
            hw_commit_picture(d, si, op, got_frame);
            empty = 0;
            continue;
        }
        if (++empty > 60) return;      // ~0.1 s sin nada listo
        sceKernelDelayThread(1500);
    }
}

// Video por hardware: la unidad de acceso va directa a sceAvcdec, que escribe en las texturas
static int hw_handle_packet(DecodeSession *d, AVPacket *pkt, int *got_frame) {
    // Esperar al primer keyframe con SPS/PPS
    if (!d->hw_have_key) {
        if (!au_has_sps(pkt->data, pkt->size)) return 0;
        d->hw_have_key = 1;
    }

    int hd = hwdec_is_hd();
    if (hd) hd_keep_close(d, got_frame);

    AVRational tb = d->fmt->streams[d->vidx]->time_base;
    int64_t pts90 = (pkt->pts != AV_NOPTS_VALUE) ? av_rescale_q(pkt->pts, tb, (AVRational){ 1, 90000 }) : HWDEC_NO_PTS;

    int n = 0;
    for (int tries = 0; tries < 300; tries++) {
        int si = frame_slot_acquire();
        if (si < 0) return 0;
        void *dst[2] = { vita2d_texture_get_datap(g_slots[si].tex), NULL };
        int64_t opts[2] = { HWDEC_NO_PTS, HWDEC_NO_PTS };
        int vw = g_vis_w, vh = g_vis_h;
        int again = 0;

        n = hwdec_decode(pkt->data, (size_t)pkt->size, pts90, dst, 1, opts, &vw, &vh, &again);
        if (n < 0) break;
        if (vw > 0) g_vis_w = vw;
        if (vh > 0) g_vis_h = vh;
        if (n > 0) hw_commit_picture(d, si, opts[0], got_frame);
        if (!again) break;
        sceKernelDelayThread(1500);    // decodificador HD lleno: dar la misma unidad otra vez
    }

    if (n < 0) {
        d->hw_errors++;
        if (d->hw_errors <= 5) kvita_log("HW: decode %d bytes -> 0x%08X", pkt->size, (unsigned)n);
        if (!*got_frame && d->hw_errors > 30) return hd ? KV_ERR_HD : KV_ERR_HW;
        return 0;
    }

    // HD: sacar las imagenes que ya esten listas mientras haya slots libres
    if (hd) {
        for (int k = 0; k < 4; k++) {
            int si = frame_slot_try_acquire();
            if (si < 0) break;
            int64_t op = HWDEC_NO_PTS;
            int vw = g_vis_w, vh = g_vis_h;
            int g = hwdec_get_ready(vita2d_texture_get_datap(g_slots[si].tex), &op, &vw, &vh);
            if (g <= 0) break;
            if (vw > 0) g_vis_w = vw;
            if (vh > 0) g_vis_h = vh;
            hw_commit_picture(d, si, op, got_frame);
        }
        d->hd_units++;
        // El HD acepta unidades pero no da imagenes: volver al decodificador publico
        if (!*got_frame && d->hd_units > 120) return KV_ERR_HD;
    }

    if (d->aidx >= 0 && d->hw_pics > d->hw_pics_seen) {
        d->video_since_audio += d->hw_pics - d->hw_pics_seen;
        d->hw_pics_seen = d->hw_pics;
        if (d->video_since_audio > 150) {
            LOCK();
            if (g_has_audio) {
                g_has_audio = 0;
                g_wall_valid = 0;
                kvita_log("Audio: sin datos, sigo solo con video");
            }
            UNLOCK();
            d->video_since_audio = 0;
        }
    }
    return 0;
}

// Una sesion = un avformat_open_input sobre el flujo continuo de segmentos.
static int run_decode_session(int *got_frame) {
    DecodeSession d;
    memset(&d, 0, sizeof(d));
    d.vidx = d.aidx = -1;
    int ret = 0;

    d.fmt = avformat_alloc_context();
    uint8_t *iobuf = (uint8_t *)av_malloc(64 * 1024);
    if (!d.fmt || !iobuf) {
        if (iobuf) av_free(iobuf);
        if (d.fmt) avformat_free_context(d.fmt);
        return KV_ERR_MEM;
    }
    d.avio = avio_alloc_context(iobuf, 64 * 1024, 0, NULL, avio_read_cb, NULL, NULL);
    if (!d.avio) {
        av_free(iobuf);
        avformat_free_context(d.fmt);
        return KV_ERR_MEM;
    }
    d.fmt->pb = d.avio;
    d.fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    d.fmt->interrupt_callback.callback = interrupt_cb;
    d.fmt->probesize = 1024 * 1024;
    d.fmt->max_analyze_duration = 2 * AV_TIME_BASE;

    const AVInputFormat *ts_fmt = av_find_input_format("mpegts");
    ret = avformat_open_input(&d.fmt, NULL, ts_fmt, NULL);
    if (ret < 0) {
        // avformat_open_input libera fmt al fallar; el AVIO es nuestro
        d.fmt = NULL;
        goto out;
    }

    ret = avformat_find_stream_info(d.fmt, NULL);
    if (ret < 0) goto out;

    d.vidx = av_find_best_stream(d.fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (d.vidx < 0) { ret = KV_ERR_NOVIDEO; goto out; }
    d.aidx = av_find_best_stream(d.fmt, AVMEDIA_TYPE_AUDIO, -1, d.vidx, NULL, 0);

    {
        AVCodecParameters *vp = d.fmt->streams[d.vidx]->codecpar;
        AVRational fr = d.fmt->streams[d.vidx]->avg_frame_rate;
        double fps = (fr.num > 0 && fr.den > 0) ? av_q2d(fr) : 30.0;
        if (fps < 10.0 || fps > 120.0) fps = 30.0;
        d.frame_dur = 1.0 / fps;
        // 720p a mas de 30 fps: el decodificador publico pierde ~15% de imagenes => HD interno
        int want_hd = (!g_hd_off && vp->height >= 700 && fps > 31.0);
        if (!g_audio_only && !g_hw_off && vp->codec_id == AV_CODEC_ID_H264 && vp->width > 0 && vp->height > 0) {
            int hr = hwdec_open(vp->width, vp->height, want_hd);
            if (hr != 0 && want_hd) {
                kvita_log("HD: no disponible, pruebo el decodificador publico");
                hr = hwdec_open(vp->width, vp->height, 0);
            }
            if (hr == 0 && pool_ensure(hwdec_coded_w(), hwdec_coded_h()) == 0) {
                d.hw = 1;
                g_vis_w = vp->width;
                g_vis_h = vp->height;
            } else {
                kvita_log("HW: no disponible (ret=0x%08X, pool=%d), uso FFmpeg por software", (unsigned)hr, g_pool_failed);
                hwdec_close();
            }
        }
    }
    g_hw_mode = d.hw;
    if (g_audio_only && d.aidx >= 0) {
        // Modo podcast: no se decodifica video (ahorra CPU/bateria); el reloj es el audio
        d.fmt->streams[d.vidx]->discard = AVDISCARD_ALL;
        kvita_log("Modo audio: video descartado");
    } else if (!d.hw) {
        ret = open_video_codec(&d);
        if (ret < 0) goto out;
    }

    if (d.aidx >= 0 && open_audio_codec(&d) != 0) {
        kvita_log("Audio: no se pudo abrir el decodificador, solo video");
        if (d.actx) avcodec_free_context(&d.actx);
        if (d.swr) swr_free(&d.swr);
        d.aidx = -1;
    }

    // Descartar pistas que no usamos
    for (unsigned int i = 0; i < d.fmt->nb_streams; i++) {
        if ((int)i != d.vidx && (int)i != d.aidx) d.fmt->streams[i]->discard = AVDISCARD_ALL;
    }
    int audio_only = (g_audio_only && d.aidx >= 0);

    d.frame = av_frame_alloc();
    d.pkt = av_packet_alloc();
    if (!d.frame || !d.pkt) { ret = KV_ERR_MEM; goto out; }

    LOCK();
    g_has_audio = (d.aidx >= 0);
    UNLOCK();
    if (d.aidx >= 0) {
        audio_thread_start();
        d.audio_thread_on = 1;
    }

    SceUInt64 stat_us = now_us();
    while (!g_stop && !g_restart) {
        ret = av_read_frame(d.fmt, d.pkt);
        if (ret < 0) break;

        if ((now_us() - stat_us) > 5000000ULL) {
            stat_us = now_us();
            LOCK();
            kvita_log("Stats: %s video %u, mostrados %u, audio %u frames, has_audio=%d sonando=%d colchon=%d ms, segs=%d",
                      d.hw ? "HW" : "SW", g_stat_vframes, g_stat_shown, g_stat_aframes, g_has_audio, g_audio_started,
                      g_aring_fill * 1000 / AUDIO_RATE, g_seg_count);
            UNLOCK();
        }

        if (d.pkt->stream_index == d.vidx && audio_only) {
            // descartado
        } else if (d.pkt->stream_index == d.vidx && d.hw) {
            int hr = hw_handle_packet(&d, d.pkt, got_frame);
            if (hr < 0) { ret = hr; av_packet_unref(d.pkt); goto out; }
        } else if (d.pkt->stream_index == d.vidx) {
            if (avcodec_send_packet(d.vctx, d.pkt) >= 0) {
                while (avcodec_receive_frame(d.vctx, d.frame) >= 0) {
                    int hr = handle_video_frame(&d, got_frame);
                    av_frame_unref(d.frame);
                    if (hr < 0) { ret = hr; av_packet_unref(d.pkt); goto out; }
                }
            }
        } else if (d.pkt->stream_index == d.aidx && d.actx) {
            int sr = avcodec_send_packet(d.actx, d.pkt);
            if (sr < 0 && d.swr_fail < 3) { kvita_log("Audio: send_packet ret=%d", sr); }
            if (sr >= 0) {
                while (avcodec_receive_frame(d.actx, d.frame) >= 0) {
                    handle_audio_frame(&d);
                    av_frame_unref(d.frame);
                    if (audio_only && !*got_frame) {
                        *got_frame = 1;
                        set_state(PLAYER_PLAYING);
                    }
                }
            }
        }
        av_packet_unref(d.pkt);
    }

out:
    session_close(&d);
    return ret;
}

// Limpia colas y pide al descargador que salte al directo
static void flush_for_resync(void) {
    LOCK();
    frames_reset_locked();
    g_aring_read = g_aring_write = g_aring_fill = 0;
    g_audio_started = 0;
    g_wall_valid = 0;
    g_shown_in_session = 0;
    UNLOCK();

    g_dl_flush = 1;
    for (int t = 0; t < 3000 && g_dl_flush && g_dl_alive && !g_stop; t += 10) sleep_ms(10);
}

// ---------------------------------------------------------------------------
// Hilo principal de la sesion
// ---------------------------------------------------------------------------
static int worker_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    char code[32];
    char detail[256];
    char *master_url = (char *)malloc(URL_MAX * 2);
    KickHttp *http = kick_http_new(&g_stop);

    LOCK();
    if (!g_aring) g_aring = (int16_t *)memalign(64, (size_t)AUDIO_RING_FRAMES * 4);
    int ring_ok = (g_aring != NULL);
    UNLOCK();

    if (!master_url || !http || !ring_ok) {
        set_error("E-MEM", STR_ERR_MEMORY, "worker alloc");
        goto out;
    }

    // ---- Paso 1: CONECTANDO CON KICK ----
    set_state(PLAYER_STEP_CONNECT);
    int r;
    if (g_vod) {
        kvita_log("Player: abriendo VOD %s (calidad %s) desde segmento %lld", g_vod_id, g_quality == QUALITY_360 ? "360" : "480", g_vod_from);
        if (g_vod_cache_url && !strcmp(g_vod_cache_id, g_vod_id) && now_us() - g_vod_cache_at < 40ULL * 60 * 1000000ULL) {
            snprintf(master_url, URL_MAX * 2, "%s", g_vod_cache_url);     // mismo video: reutilizar
            r = 0;
            kvita_log("VOD: reutilizando lista maestra");
        } else {
            r = vods_resolve_manifest(g_slug, g_vod_id, master_url, URL_MAX * 2);
            if (r == 0) {
                if (!g_vod_cache_url) g_vod_cache_url = (char *)malloc(URL_MAX * 2);
                if (g_vod_cache_url) {
                    snprintf(g_vod_cache_url, URL_MAX * 2, "%s", master_url);
                    snprintf(g_vod_cache_id, sizeof(g_vod_cache_id), "%s", g_vod_id);
                    g_vod_cache_at = now_us();
                }
            }
        }
        if (g_stop) goto out;
        if (r != 0) {
            snprintf(detail, sizeof(detail), "vod playback ret=%d", r);
            code_for(code, sizeof(code), "VOD", r);
            set_error(code, STR_ERR_NETWORK, detail);
            goto out;
        }
    } else {
    kvita_log("Player: abriendo canal %s (calidad %s)", g_slug, g_quality == QUALITY_360 ? "360" : "480");
    r = kick_get_stream_url_ex(http, g_slug, master_url, URL_MAX * 2);
    if (g_stop) goto out;
    if (r != 0) {
        snprintf(detail, sizeof(detail), "api/v2/channels/%s/livestream ret=%d", g_slug, r);
        if (r == KICK_ERR_NO_PLAYBACK) {
            set_error("E-OFFLINE", STR_ERR_CHANNEL_OFFLINE, detail);
        } else if (r == KICK_ERR_PARSE) {
            set_error("E-API-PARSE", STR_ERR_OFFLINE_OR_NET, detail);
        } else if (r == -404) {
            set_error("E-API-404", STR_ERR_OFFLINE_OR_NET, detail);
        } else {
            code_for(code, sizeof(code), "API", r);
            set_error(code, (r == KICK_ERR_INIT) ? STR_ERR_MEMORY : STR_ERR_NETWORK, detail);
        }
        goto out;
    }
    }

    // ---- Paso 2: OBTENIENDO STREAM ----
    set_state(PLAYER_STEP_STREAM);
    void *pl = NULL;
    size_t pl_size = 0;
    r = kick_http_get(http, master_url, &pl, &pl_size, NULL);
    if (g_stop) { if (pl) free(pl); goto out; }
    if (r != 0 || !pl) {
        code_for(code, sizeof(code), "HLS", r);
        snprintf(detail, sizeof(detail), "master playlist ret=%d", r);
        set_error(code, summary_for(r), detail);
        goto out;
    }

    int vh = 0;
    r = choose_variant((char *)pl, master_url, g_quality, g_variant_url, sizeof(g_variant_url), &vh);
    free(pl);
    if (r != 0) {
        set_error("E-HLS-NOVAR", STR_ERR_STREAM_ENDED, "master playlist sin variantes");
        goto out;
    }
    g_video_h = vh;
    url_for_log(g_variant_url, detail, sizeof(detail));
    kvita_log("Player: variante %dp -> %s", vh, detail);

    // Comprobar que la media playlist responde y tiene segmentos
    pl = NULL;
    r = kick_http_get(http, g_variant_url, &pl, &pl_size, NULL);
    if (g_stop) { if (pl) free(pl); goto out; }
    if (r != 0 || !pl) {
        code_for(code, sizeof(code), "HLS", r);
        snprintf(detail, sizeof(detail), "media playlist ret=%d", r);
        set_error(code, summary_for(r), detail);
        goto out;
    }
    {
        SegRef *tmp = (SegRef *)malloc(sizeof(SegRef) * 4);
        int n = tmp ? parse_media_playlist((char *)pl, g_variant_url, tmp, 4, NULL, NULL, NULL) : -1;
        if (tmp) free(tmp);
        free(pl);
        if (n <= 0) {
            set_error("E-HLS-EMPTY", STR_ERR_STREAM_ENDED, "media playlist sin segmentos");
            goto out;
        }
    }
    kick_http_free(http);
    http = NULL;

    // Arrancar descarga continua
    g_dl_alive = 1;
    g_dl_thid = sceKernelCreateThread("KVitaHlsDl", downloader_thread, 0x50, 128 * 1024, 0, SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (g_dl_thid < 0) {
        g_dl_alive = 0;
        set_error("E-THREAD", STR_ERR_MEMORY, "create downloader");
        goto out;
    }
    sceKernelStartThread(g_dl_thid, 0, NULL);

    // ---- Paso 3: INICIANDO VIDEO (hasta el primer frame) ----
    set_state(PLAYER_STEP_VIDEO);

    int failed_sessions = 0;
    while (!g_stop) {
        int got_frame = 0;
        int dr = run_decode_session(&got_frame);
        if (g_stop) break;

        if (g_restart) {
            kvita_log(g_vod ? "Player: VOD reanudando" : "Player: reanudando en directo");
            flush_for_resync();
            g_restart = 0;
            continue;
        }

        if (g_dl_fatal) {
            LOCK();
            snprintf(code, sizeof(code), "%s", g_dl_err_code);
            snprintf(detail, sizeof(detail), "%s", g_dl_err_detail);
            StrId sum = g_dl_err_sum;
            UNLOCK();
            set_error(code, sum, detail);
            break;
        }

        if (dr == KV_ERR_HD) {
            kvita_log("HD: sin imagenes, cambio al decodificador publico");
            g_hd_off = 1;
            flush_for_resync();
            continue;
        }
        if (dr == KV_ERR_HW) {
            kvita_log("HW: sin imagenes, cambio a decodificacion por software");
            g_hw_off = 1;
            flush_for_resync();
            continue;
        }

        failed_sessions = got_frame ? 0 : failed_sessions + 1;
        char averr[96] = "";
        if (dr < 0 && dr > -30000) av_strerror(dr, averr, sizeof(averr));
        kvita_log("Player: sesion de decodificacion termino (ret=%d %s), fallos=%d", dr, averr, failed_sessions);

        if (dr == KV_ERR_MEM) {
            set_error("E-MEM", STR_ERR_MEMORY, "buffers de video");
            break;
        }
        if (failed_sessions >= 3) {
            if (dr == KV_ERR_NOVIDEO)      snprintf(code, sizeof(code), "E-DEC-NOVIDEO");
            else if (dr == KV_ERR_CODEC)   snprintf(code, sizeof(code), "E-DEC-CODEC");
            else                           snprintf(code, sizeof(code), "E-DEC-%d", -dr);
            snprintf(detail, sizeof(detail), "ffmpeg ret=%d %s", dr, averr);
            set_error(code, STR_ERR_DECODER, detail);
            break;
        }
        flush_for_resync();
    }

out:
    // Parar hijos y liberar todo lo de la sesion
    g_child_quit = 1;
    if (g_dl_thid >= 0) {
        sceKernelWaitThreadEnd(g_dl_thid, NULL, NULL);
        sceKernelDeleteThread(g_dl_thid);
        g_dl_thid = -1;
    }
    audio_thread_stop();
    if (http) kick_http_free(http);
    if (master_url) free(master_url);

    if (!g_hw_mode) {
        // Esperar a que la pantalla suelte la ultima imagen. En modo audio el hilo principal
        // ya no dibuja video y nunca la suelta: antes esto se quedaba esperando para siempre
        // (la sesion no cerraba y ningun canal volvia a cargar). Tope: 300 ms.
        for (int t = 0;; t += 2) {
            LOCK();
            if (!any_slot_showing_locked()) break;
            if (t >= 300) { kvita_log("Player: la pantalla no solto la imagen, se libera igual"); break; }
            UNLOCK();
            sleep_ms(2);
        }
    } else {
        LOCK();
    }
    seg_queue_clear_locked();
    if (g_hw_mode) {
        // Las texturas las libera el hilo principal (despues de que la GPU termine)
        g_pool_release = 1;
        frames_reset_locked();
    } else {
        frames_free_locked();
    }
    g_aring_read = g_aring_write = g_aring_fill = 0;
    g_audio_started = 0;
    g_has_audio = 0;
    g_wall_valid = 0;
    UNLOCK();

    kvita_log("Player: sesion terminada");
    g_worker_alive = 0;
    return 0;
}

// ---------------------------------------------------------------------------
// API publica (hilo principal)
// ---------------------------------------------------------------------------
static void pool_free_textures(void);

void player_init(void) {
    if (g_inited) return;
    sceKernelCreateLwMutex(&g_mx, "KVitaPlayerMx", 0, 0, NULL);
    memset(g_slots, 0, sizeof(g_slots));
    g_state = PLAYER_IDLE;
    g_inited = 1;
}

static void try_launch(void) {
    if (!g_pending_start) return;
    if (g_worker_thid >= 0) {
        if (g_worker_alive) {      // la sesion anterior aun se esta cerrando
            static uint64_t warned = 0;
            if (now_us() - warned > 5000000ULL) { kvita_log("Player: esperando a que cierre la sesion anterior"); warned = now_us(); }
            return;
        }
        sceKernelWaitThreadEnd(g_worker_thid, NULL, NULL);
        sceKernelDeleteThread(g_worker_thid);
        g_worker_thid = -1;
    }

    snprintf(g_slug, sizeof(g_slug), "%s", g_req_slug);
    g_quality = g_req_quality;
    g_vod = g_req_vod;
    snprintf(g_vod_id, sizeof(g_vod_id), "%s", g_req_vod_id);
    g_vod_from = g_req_vod_seq;
    g_vod_cur_seq = g_req_vod_seq;
    g_vod_seek = -1;
    g_vod_target = -1;
    g_vod_total = 0;
    g_pending_start = 0;

    g_stop = 0;
    g_child_quit = 0;
    g_restart = 0;
    g_paused = 0;
    g_dl_fatal = 0;
    g_dl_flush = 0;
    g_video_h = 0;
    g_has_shown = 0;
    g_shown_in_session = 0;
    g_last_frame_us = now_us();
    g_vis_w = g_vis_h = 0;
    g_hw_off = 0;
    g_hd_off = 0;
    g_stat_vframes = g_stat_aframes = g_stat_shown = 0;
    g_state = PLAYER_STEP_CONNECT;

    g_worker_alive = 1;
    g_worker_thid = sceKernelCreateThread("KVitaPlayer", worker_thread, 0x48, 512 * 1024, 0, SCE_KERNEL_CPU_MASK_USER_1, NULL);
    if (g_worker_thid < 0) {
        g_worker_alive = 0;
        set_error("E-THREAD", STR_ERR_MEMORY, "create worker");
        return;
    }
    sceKernelStartThread(g_worker_thid, 0, NULL);
}

void player_start(const char *slug, QualityPreset quality) {
    if (!g_inited) player_init();
    if (!slug || !slug[0]) return;

    // Si habia algo reproduciendose, pedir que pare
    if (g_worker_thid >= 0 && g_worker_alive) {
        g_stop = 1;
        g_child_quit = 1;
    }

    snprintf(g_req_slug, sizeof(g_req_slug), "%s", slug);
    g_req_quality = quality;
    g_req_vod = 0;
    g_pending_start = 1;
    g_state = PLAYER_STEP_CONNECT;
    try_launch();
}

// VOD: start_sec = segundo desde el que empezar (para cambiar de calidad sin perder el punto)
void player_start_vod(const char *slug, const char *video_id, int start_sec, QualityPreset quality) {
    if (!g_inited) player_init();
    if (!video_id || !video_id[0]) return;
    if (g_worker_thid >= 0 && g_worker_alive) {
        g_stop = 1;
        g_child_quit = 1;
    }
    snprintf(g_req_slug, sizeof(g_req_slug), "%s", slug ? slug : "");
    snprintf(g_req_vod_id, sizeof(g_req_vod_id), "%s", video_id);
    int sd = g_vod_seg_dur > 0 ? g_vod_seg_dur : 10;
    g_req_vod_seq = start_sec > 0 ? start_sec / sd : 0;
    g_req_quality = quality;
    g_req_vod = 1;
    g_pending_start = 1;
    g_state = PLAYER_STEP_CONNECT;
    try_launch();
}

int player_is_vod(void) { return g_vod; }

void player_vod_position(int *pos_sec, int *dur_sec) {
    int sd = g_vod_seg_dur > 0 ? g_vod_seg_dur : 10;
    long long cur = (g_vod_target >= 0) ? g_vod_target : (g_vod_seek >= 0) ? g_vod_seek : g_vod_cur_seq;
    if (pos_sec) *pos_sec = (int)(cur * sd);
    if (dur_sec) *dur_sec = (int)(g_vod_total * sd);
}

// Salto relativo en segundos (se redondea a segmentos de ~10 s). Los saltos seguidos se
// acumulan y solo se aplica el destino final 0,7 s despues de la ultima pulsacion: asi
// saltar 20 minutos a golpes de L/R es UNA recarga, no veinte.
void player_vod_seek(int delta_sec) {
    if (!g_vod || g_state == PLAYER_ERROR || g_state == PLAYER_IDLE) return;
    int sd = g_vod_seg_dur > 0 ? g_vod_seg_dur : 10;
    long long base = (g_vod_target >= 0) ? g_vod_target : (g_vod_seek >= 0) ? g_vod_seek : g_vod_cur_seq;
    long long to = base + delta_sec / sd;
    if (to < 0) to = 0;
    if (g_vod_total > 0 && to > g_vod_total - 1) to = g_vod_total - 1;
    g_vod_target = to;
    g_vod_target_at = now_us() + 700000ULL;
}

// 1 cuando ya paso la espera tras el ultimo salto: devuelve el segundo destino. main.c
// reinicia entonces el VOD desde ahi (mismo camino que al abrirlo, el mas fiable).
int player_vod_take_pending(int *target_sec) {
    if (!g_vod || g_vod_target < 0 || now_us() < g_vod_target_at) return 0;
    long long to = g_vod_target;
    g_vod_target = -1;
    if (to == g_vod_cur_seq) return 0;
    int sd = g_vod_seg_dur > 0 ? g_vod_seg_dur : 10;
    if (target_sec) *target_sec = (int)(to * sd);
    return 1;
}

void player_stop(void) {
    g_pending_start = 0;
    g_stop = 1;
    g_child_quit = 1;
    g_paused = 0;
    g_state = PLAYER_IDLE;
}

void player_fini(void) {
    player_stop();
    if (g_worker_thid >= 0) {
        sceKernelWaitThreadEnd(g_worker_thid, NULL, NULL);
        sceKernelDeleteThread(g_worker_thid);
        g_worker_thid = -1;
    }
    if (g_tex) {
        vita2d_wait_rendering_done();
        vita2d_free_texture(g_tex);
        g_tex = NULL;
    }
    pool_free_textures();
    if (g_inited) {
        LOCK();
        if (g_aring) { free(g_aring); g_aring = NULL; }
        UNLOCK();
        sceKernelDeleteLwMutex(&g_mx);
        g_inited = 0;
    }
}

PlayerState player_get_state(void) {
    return g_state;
}

void player_set_paused(int paused) {
    if (g_state != PLAYER_PLAYING) return;
    LOCK();
    if (paused && !g_paused) {
        if (!g_has_audio && g_wall_valid) {
            double c;
            if (clock_get_locked(&c)) g_wall_pts = c;
        }
        g_paused = 1;
        g_pause_start_us = now_us();
    } else if (!paused && g_paused) {
        g_paused = 0;
        g_wall_us = now_us();
        if (!g_vod && now_us() - g_pause_start_us > KV_RESYNC_PAUSE_US) g_restart = 1;
        g_last_frame_us = now_us();
    }
    UNLOCK();
}

int player_is_paused(void) {
    return g_paused;
}

// Modo podcast: deja de decodificar video (o vuelve a hacerlo). Reabre la sesion en el directo.
void player_set_audio_only(int on) {
    on = on ? 1 : 0;
    if (g_audio_only == on) return;
    g_audio_only = on;
    kvita_log("Modo audio %s", on ? "ON" : "OFF");
    if (!g_vod && (g_state == PLAYER_PLAYING || g_state == PLAYER_STEP_VIDEO)) {
        g_paused = 0;
        g_restart = 1;
        g_last_frame_us = now_us();
    }
}

int player_is_audio_only(void) {
    return g_audio_only;
}

int player_is_buffering(void) {
    if (g_state != PLAYER_PLAYING || g_paused) return 0;
    if (g_audio_only) return !g_audio_started;
    if (!g_has_shown) return 1;
    return (now_us() - g_last_frame_us) > 1200000ULL;
}

int player_get_video_height(void) {
    if (g_hw_mode && g_vis_h > 0) return g_vis_h;
    if (g_tex_h > 0) return g_tex_h;
    return g_video_h;
}

// ---- Pool de texturas para el modo HW (solo hilo principal) ----
static void pool_free_textures(void) {
    int any = 0;
    for (int i = 0; i < KV_FRAME_SLOTS; i++) if (g_slots[i].tex) any = 1;
    if (!any) return;
    vita2d_wait_rendering_done();
    LOCK();
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        if (g_slots[i].tex) vita2d_free_texture(g_slots[i].tex);
        g_slots[i].tex = NULL;
        if (g_slots[i].state != SLOT_READY || g_hw_mode) g_slots[i].state = SLOT_FREE;
    }
    if (g_hw_mode) g_q_read = g_q_write = g_q_count = 0;
    g_disp_slot = -1;
    g_pool_w = g_pool_h = 0;
    UNLOCK();
}

static void pool_service(void) {
    if (g_pool_release) {
        pool_free_textures();
        g_pool_ready = 0;
        g_pool_release = 0;
        g_has_shown = 0;
    }
    if (!g_pool_req) return;

    int w = g_pool_req_w, h = g_pool_req_h;
    pool_free_textures();
    g_has_shown = 0;

    // El decodificador necesita escribir en CDRAM: forzar ese tipo de memoria para estas texturas
    SceKernelMemBlockType prev = vita2d_texture_get_alloc_memblock_type();
    vita2d_texture_set_alloc_memblock_type(SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW);
    // Hasta 8 texturas; a 720p (3.7 MB cada una) se aceptan 6 o 4 si la CDRAM no da para mas
    vita2d_texture *tex[KV_FRAME_SLOTS];
    memset(tex, 0, sizeof(tex));
    int made = 0;
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        tex[i] = vita2d_create_empty_texture((unsigned)w, (unsigned)h);
        if (!tex[i]) break;
        if (vita2d_texture_get_stride(tex[i]) != (unsigned)(w * 4)) {
            vita2d_free_texture(tex[i]);
            tex[i] = NULL;
            made = 0;
            break;
        }
        vita2d_texture_set_filters(tex[i], SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
        made++;
    }
    vita2d_texture_set_alloc_memblock_type(prev);
    int ok = (made >= 4);

    LOCK();
    if (ok) {
        for (int i = 0; i < KV_FRAME_SLOTS; i++) {
            g_slots[i].tex = tex[i];
            g_slots[i].state = SLOT_FREE;
        }
        g_nslots = made;
        g_q_read = g_q_write = g_q_count = 0;
        g_pool_w = w;
        g_pool_h = h;
        g_pool_failed = 0;
    } else {
        g_pool_failed = 1;
    }
    g_pool_req = 0;
    g_pool_ready = 1;
    UNLOCK();

    if (!ok) {
        for (int i = 0; i < KV_FRAME_SLOTS; i++) if (tex[i]) vita2d_free_texture(tex[i]);
        kvita_log("HW: solo %d texturas %dx%d en CDRAM (hacen falta 4)", made, w, h);
    } else {
        kvita_log("HW: %d texturas %dx%d listas", made, w, h);
    }
}

static void upload_slot_to_texture(int idx, int w, int h) {
    if (!g_tex || g_tex_w != w || g_tex_h != h) {
        if (g_tex) {
            vita2d_wait_rendering_done();
            vita2d_free_texture(g_tex);
            g_tex = NULL;
        }
        g_tex = vita2d_create_empty_texture((unsigned int)w, (unsigned int)h);
        if (!g_tex) {
            g_tex_w = g_tex_h = 0;
            return;
        }
        vita2d_texture_set_filters(g_tex, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
        g_tex_w = w;
        g_tex_h = h;
    } else {
        // Evita escribir mientras la GPU aun dibuja el frame anterior
        vita2d_wait_rendering_done();
    }

    uint8_t *dst = (uint8_t *)vita2d_texture_get_datap(g_tex);
    unsigned int stride = vita2d_texture_get_stride(g_tex);
    const uint8_t *src = g_slots[idx].buf;
    size_t row = (size_t)w * 4;
    if (stride == row) {
        memcpy(dst, src, row * (size_t)h);
    } else {
        for (int y = 0; y < h; y++) {
            memcpy(dst + (size_t)y * stride, src + (size_t)y * row, row);
        }
    }
}

void player_tick(void) {
    if (!g_inited) return;
    g_tick++;
    pool_service();
    try_launch();

    // Modo HW: liberar las texturas que dejaron de mostrarse hace 2+ frames (la GPU ya no las lee)
    LOCK();
    for (int i = 0; i < KV_FRAME_SLOTS; i++) {
        if (g_slots[i].state == SLOT_RETIRING && (g_tick - g_slots[i].retire_tick) >= 2) g_slots[i].state = SLOT_FREE;
    }
    UNLOCK();

    PlayerState st = g_state;
    if (st != PLAYER_PLAYING && st != PLAYER_STEP_VIDEO) return;

    int pick = -1;
    LOCK();
    double clk = 0.0;
    int cv = clock_get_locked(&clk);
    while (g_q_count > 0) {
        FrameSlot *s = &g_slots[g_q_read];
        int take = 0, anchor = 0;

        if (!g_shown_in_session) {
            take = 1;
            anchor = 1;                      // primer frame: mostrarlo ya
        } else if (!cv) {
            if (!g_has_audio) { take = 1; anchor = 1; }
        } else if (s->pts <= clk + 0.008) {
            take = 1;
        } else if (s->pts > clk + 1.5) {
            take = 1;                        // salto de timestamps: resincronizar
            anchor = 1;
        }
        if (!take) break;

        if (pick >= 0) g_slots[pick].state = SLOT_FREE; // frame atrasado: se descarta
        pick = g_q_read;
        s->state = SLOT_SHOWING;
        g_q_read = (g_q_read + 1) % g_nslots;
        g_q_count--;

        if (anchor) {
            g_shown_in_session = 1;
            if (!g_has_audio) {
                g_wall_valid = 1;
                g_wall_pts = s->pts;
                g_wall_us = now_us();
            }
            break;
        }
    }
    int w = g_fw, h = g_fh;
    int hw = g_hw_mode;
    if (pick >= 0 && hw) {
        // La textura del slot se dibuja tal cual; la anterior se retira (se libera en 2 frames)
        if (g_disp_slot >= 0 && g_disp_slot != pick && g_slots[g_disp_slot].state == SLOT_SHOWING) {
            g_slots[g_disp_slot].state = SLOT_RETIRING;
            g_slots[g_disp_slot].retire_tick = g_tick;
        }
        g_disp_slot = pick;
    }
    UNLOCK();

    if (pick < 0) return;

    if (!hw) {
        if (w > 0 && h > 0) upload_slot_to_texture(pick, w, h);
        LOCK();
        g_slots[pick].state = SLOT_FREE;
        UNLOCK();
    }

    g_stat_shown++;
    g_has_shown = 1;
    g_last_frame_us = now_us();
}

int player_draw_video_rect(float rx, float ry, float rw, float rh) {
    vita2d_texture *tex = NULL;
    int vw = 0, vh = 0;
    if (g_hw_mode) {
        int ds = g_disp_slot;
        if (ds < 0 || !g_slots[ds].tex || !g_has_shown) return 0;
        tex = g_slots[ds].tex;
        vw = g_vis_w > 0 ? g_vis_w : g_pool_w;
        vh = g_vis_h > 0 ? g_vis_h : g_pool_h;
        if (vw > g_pool_w) vw = g_pool_w;
        if (vh > g_pool_h) vh = g_pool_h;
    } else {
        if (!g_tex || !g_has_shown || g_tex_w <= 0 || g_tex_h <= 0) return 0;
        tex = g_tex;
        vw = g_tex_w;
        vh = g_tex_h;
    }
    if (vw <= 0 || vh <= 0) return 0;
    float sx = rw / (float)vw;
    float sy = rh / (float)vh;
    float sc = (sx < sy) ? sx : sy;
    float dw = (float)vw * sc, dh = (float)vh * sc;
    vita2d_draw_texture_part_scale(tex, rx + (rw - dw) * 0.5f, ry + (rh - dh) * 0.5f,
                                   0.0f, 0.0f, (float)vw, (float)vh, sc, sc);
    return 1;
}

int player_draw_video(void) {
    return player_draw_video_rect(0.0f, 0.0f, (float)SCREEN_W, (float)SCREEN_H);
}
