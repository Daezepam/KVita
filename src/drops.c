#include "drops.h"
#include "account.h"
#include "kick_api.h"
#include "logger.h"
#include "mini_json.h"
#include "ws_client.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <curl/curl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHROME_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

static SceUInt64 now_us(void) { return sceKernelGetProcessTimeWide(); }

// ===========================================================================
// Websocket de espectador
// ===========================================================================
// Cada hilo tiene su propio contexto: parar no espera al hilo (puede estar en mitad de
// una conexion TLS); solo marca quit y el hilo libera su contexto al salir.
typedef struct {
    volatile int quit;
    int gen;
    char slug[64];
} WatchCtx;

static WatchCtx *g_wctx = NULL;
static volatile int g_wgen = 0;
static volatile DropsWatchState g_wstate = DW_OFF;
static volatile int g_wevents = 0;
static volatile int g_werr = 0;
static char g_wslug[64];

#define WSET(ctx, field, val) do { if ((ctx)->gen == g_wgen) field = (val); } while (0)

static void url_encode(const char *s, char *d, int cap) {
    static const char hx[] = "0123456789ABCDEF";
    int o = 0;
    for (; *s && o < cap - 4; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') d[o++] = (char)c;
        else { d[o++] = '%'; d[o++] = hx[c >> 4]; d[o++] = hx[c & 15]; }
    }
    d[o] = 0;
}

static void on_ws_text(const char *txt, size_t len, void *user) {
    int *logged = (int *)user;
    (void)len;
    if (*logged < 6) {
        kvita_log("drops ws <- %.160s", txt);
        (*logged)++;
    }
}

// Pide el token del websocket con la sesion
static int fetch_ws_token(char *out, int cap, long *code) {
    char *body = NULL;
    int r = account_http("GET", "https://websockets.kick.com/viewer/v1/token", NULL, &body, NULL, code);
    if (r != 0) { free(body); return r; }
    int ok = -2002;
    MJsonVal *root = body ? mjson_parse(body) : NULL;
    if (root && mjson_is_object(root)) {
        MJsonVal *d = mjson_object_get(root, "data");
        const char *t = mjson_is_object(d) ? mjson_object_get_str(d, "token") : NULL;
        if (!t) t = mjson_object_get_str(root, "token");
        if (t && t[0]) { snprintf(out, cap, "%s", t); ok = 0; }
    }
    if (root) mjson_free(root);
    if (ok != 0) kvita_log("drops: token ws sin campo token: %.160s", body ? body : "");
    free(body);
    return ok;
}

// Una conexion: devuelve cuando se cae o se pide salir. 1 = llego a estar activa.
static int ws_session(WatchCtx *ctx, long long channel_id, long long livestream_id) {
    char token[1024], enc[1600];
    long code = 0;
    int r = fetch_ws_token(token, sizeof(token), &code);
    if (r != 0) {
        WSET(ctx, g_werr, r);
        if (code == 401 || code == 403) {
            kvita_log("drops: token ws rechazado (HTTP %ld)", code);
            WSET(ctx, g_wstate, DW_AUTH_FAIL);
            return -401;
        }
        return 0;
    }
    url_encode(token, enc, sizeof(enc));

    char *path = (char *)malloc(1700);
    if (!path) return 0;
    snprintf(path, 1700, "/viewer/v1/connect?token=%s", enc);
    int err = 0;
    WsConn *ws = ws_connect("websockets.kick.com", path, &ctx->quit, &err);
    free(path);
    if (!ws) {
        WSET(ctx, g_werr, err);
        return 0;
    }

    kvita_log("drops: websocket abierto (canal %lld, directo %lld)", channel_id, livestream_id);
    WSET(ctx, g_wstate, DW_ACTIVE);
    WSET(ctx, g_werr, 0);

    char msg[256];
    snprintf(msg, sizeof(msg), "{\"type\":\"channel_handshake\",\"data\":{\"message\":{\"channelId\":%lld}}}", channel_id);
    ws_send_text(ws, msg);

    SceUInt64 next_keep  = now_us() + 12000000ULL;
    SceUInt64 next_watch = now_us() + 2000000ULL;
    int keep_toggle = 0;
    int logged = 0;

    while (!ctx->quit) {
        SceUInt64 t = now_us();
        if (t >= next_keep) {
            if (keep_toggle) {
                snprintf(msg, sizeof(msg), "{\"type\":\"channel_handshake\",\"data\":{\"message\":{\"channelId\":%lld}}}", channel_id);
                if (ws_send_text(ws, msg) != 0) break;
            } else {
                if (ws_send_text(ws, "{\"type\":\"ping\"}") != 0) break;
            }
            keep_toggle = !keep_toggle;
            next_keep = t + 12000000ULL;
        }
        if (t >= next_watch) {
            snprintf(msg, sizeof(msg),
                     "{\"type\":\"user_event\",\"data\":{\"message\":{\"name\":\"tracking.user.watch.livestream\","
                     "\"channel_id\":%lld,\"livestream_id\":%lld}}}", channel_id, livestream_id);
            if (ws_send_text(ws, msg) != 0) break;
            if (ctx->gen == g_wgen) g_wevents++;
            next_watch = t + 60000000ULL;
        }
        if (ws_poll(ws, on_ws_text, &logged) < 0) break;
        sceKernelDelayThread(50 * 1000);
    }
    ws_close(ws);
    return 1;
}

static int watch_thread(SceSize args, void *argp) {
    (void)args;
    WatchCtx *ctx = *(WatchCtx **)argp;
    srand((unsigned)now_us());

    int backoff = 5;
    while (!ctx->quit) {
        WSET(ctx, g_wstate, DW_CONNECTING);
        long long cid = 0, room = 0, live = 0;
        int r = kick_fetch_live_ids(ctx->slug, &cid, &room, &live);
        if (r == 0 && live <= 0) {
            kvita_log("drops: %s no tiene directo activo", ctx->slug);
            WSET(ctx, g_wstate, DW_CH_OFFLINE);
            break;
        }
        if (r == 0 && cid > 0) {
            int s = ws_session(ctx, cid, live);
            if (s == -401) break;
            if (s == 1) backoff = 5;
        }
        if (ctx->quit) break;
        WSET(ctx, g_wstate, DW_RETRY);
        for (int i = 0; i < backoff * 10 && !ctx->quit; i++) sceKernelDelayThread(100 * 1000);
        backoff = backoff * 2 > 60 ? 60 : backoff * 2;
    }
    if (ctx->gen == g_wgen && ctx->quit) g_wstate = DW_OFF;
    free(ctx);
    return sceKernelExitDeleteThread(0);
}

void drops_watch_start(const char *slug) {
    drops_watch_stop();
    if (!slug || !slug[0] || !account_is_linked()) return;

    WatchCtx *ctx = (WatchCtx *)calloc(1, sizeof(WatchCtx));
    if (!ctx) return;
    ctx->gen = ++g_wgen;
    snprintf(ctx->slug, sizeof(ctx->slug), "%s", slug);
    snprintf(g_wslug, sizeof(g_wslug), "%s", slug);
    g_wevents = 0;
    g_werr = 0;
    g_wstate = DW_CONNECTING;

    SceUID th = sceKernelCreateThread("KVitaDropsWs", watch_thread, 0x62, 128 * 1024, 0, 0, NULL);
    if (th < 0) { free(ctx); g_wstate = DW_OFF; return; }
    g_wctx = ctx;
    sceKernelStartThread(th, sizeof(ctx), &ctx);
}

void drops_watch_stop(void) {
    if (g_wctx) {
        g_wctx->quit = 1;     // el hilo libera el contexto al salir
        g_wctx = NULL;
    }
    g_wgen++;
    g_wstate = DW_OFF;
}

DropsWatchState drops_watch_state(void) { return g_wstate; }
int drops_watch_events(void) { return g_wevents; }
int drops_watch_last_err(void) { return g_werr; }
void drops_watch_channel(char *out, int cap) { snprintf(out, cap, "%s", g_wslug); }

// ===========================================================================
// Progreso y reclamar
// ===========================================================================
static SceKernelLwMutexWork g_dmx;
static int g_dmx_ok = 0;
static DropRow g_rows[DROPS_MAX_ROWS];
static int g_nrows = 0;
static volatile int g_dbusy = 0;
static volatile int g_derr = 0;
static volatile int g_dloaded = 0;
static volatile int g_claim_busy = 0;
static volatile int g_claim_res = 0;
static DropRow g_claim_row;

static void dmx_init(void) {
    if (!g_dmx_ok) { sceKernelCreateLwMutex(&g_dmx, "KVitaDrops", 0, 0, NULL); g_dmx_ok = 1; }
}

// id como texto; *is_num = 1 si en el JSON era numero
static void get_id(MJsonVal *o, const char *key, char *out, int cap, int *is_num) {
    out[0] = 0;
    *is_num = 0;
    MJsonVal *v = mjson_object_get(o, key);
    if (!v) return;
    const char *s = mjson_as_string(v);
    if (s) { snprintf(out, cap, "%s", s); return; }
    if (mjson_type(v) == MJSON_NUMBER) {
        snprintf(out, cap, "%lld", (long long)mjson_as_int(v));
        *is_num = 1;
    }
}

static int pct_of(MJsonVal *o) {
    MJsonVal *v = mjson_object_get(o, "progress");
    if (!v || mjson_type(v) != MJSON_NUMBER) return 0;
    double p = mjson_as_number(v);
    if (p <= 1.0) p *= 100.0;          // viene como fraccion 0..1
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    return (int)(p + 0.5);
}

static int refresh_thread(SceSize a, void *b) {
    (void)a; (void)b;
    char *body = NULL;
    long code = 0;
    int r = account_http("GET", "https://web.kick.com/api/v1/drops/progress", NULL, &body, NULL, &code);
    if (r != 0) {
        g_derr = r;
        free(body);
        g_dbusy = 0;
        return sceKernelExitDeleteThread(0);
    }

    static DropRow rows[DROPS_MAX_ROWS];
    int n = 0;
    MJsonVal *root = body ? mjson_parse(body) : NULL;
    MJsonVal *arr = root ? (mjson_is_array(root) ? root : mjson_object_get(root, "data")) : NULL;
    if (arr && mjson_is_object(arr)) {
        MJsonVal *inner = mjson_object_get(arr, "campaigns");
        if (!inner) inner = mjson_object_get(arr, "progress");
        arr = inner;
    }
    if (mjson_is_array(arr)) {
        size_t nc = mjson_array_size(arr);
        for (size_t i = 0; i < nc && n < DROPS_MAX_ROWS; i++) {
            MJsonVal *camp = mjson_array_get(arr, i);
            if (!mjson_is_object(camp)) continue;
            DropRow *h = &rows[n++];
            memset(h, 0, sizeof(*h));
            h->header = 1;
            const char *cn = mjson_object_get_str(camp, "name");
            snprintf(h->name, sizeof(h->name), "%s", cn ? cn : "?");
            MJsonVal *game = mjson_object_get(camp, "category");
            if (!game) game = mjson_object_get(camp, "game");
            const char *gn = mjson_is_object(game) ? mjson_object_get_str(game, "name") : NULL;
            const char *st = mjson_object_get_str(camp, "status");
            snprintf(h->sub, sizeof(h->sub), "%s%s%s", gn ? gn : "", (gn && st) ? " · " : "", st ? st : "");
            char cid[64]; int cnum = 0;
            get_id(camp, "id", cid, sizeof(cid), &cnum);
            snprintf(h->campaign_id, sizeof(h->campaign_id), "%s", cid);
            h->campaign_num = cnum;

            MJsonVal *rw = mjson_object_get(camp, "rewards");
            size_t nr = mjson_is_array(rw) ? mjson_array_size(rw) : 0;
            for (size_t k = 0; k < nr && n < DROPS_MAX_ROWS; k++) {
                MJsonVal *rv = mjson_array_get(rw, k);
                if (!mjson_is_object(rv)) continue;
                DropRow *d = &rows[n++];
                memset(d, 0, sizeof(*d));
                const char *rn = mjson_object_get_str(rv, "name");
                snprintf(d->name, sizeof(d->name), "%s", rn ? rn : "?");
                d->pct = pct_of(rv);
                d->claimed = mjson_object_get_bool(rv, "claimed", 0);
                d->claimable = (!d->claimed && d->pct >= 100);
                get_id(rv, "id", d->reward_id, sizeof(d->reward_id), &d->reward_num);
                snprintf(d->campaign_id, sizeof(d->campaign_id), "%s", cid);
                d->campaign_num = cnum;
            }
        }
        g_derr = 0;
    } else {
        kvita_log("drops: respuesta de progreso inesperada: %.200s", body ? body : "");
        g_derr = -2002;
    }
    if (root) mjson_free(root);
    free(body);

    dmx_init();
    sceKernelLockLwMutex(&g_dmx, 1, NULL);
    memcpy(g_rows, rows, sizeof(DropRow) * n);
    g_nrows = n;
    sceKernelUnlockLwMutex(&g_dmx, 1);
    g_dloaded = 1;
    g_dbusy = 0;
    kvita_log("drops: %d filas de progreso", n);
    return sceKernelExitDeleteThread(0);
}

void drops_refresh(void) {
    if (g_dbusy) return;
    dmx_init();
    g_dbusy = 1;
    g_derr = 0;
    SceUID th = sceKernelCreateThread("KVitaDropsGet", refresh_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_dbusy = 0; g_derr = -1000; }
}

int drops_busy(void) { return g_dbusy || g_claim_busy; }
int drops_error(void) { return g_derr; }
int drops_loaded(void) { return g_dloaded; }

int drops_rows(DropRow *out, int max) {
    dmx_init();
    sceKernelLockLwMutex(&g_dmx, 1, NULL);
    int n = g_nrows < max ? g_nrows : max;
    memcpy(out, g_rows, sizeof(DropRow) * n);
    sceKernelUnlockLwMutex(&g_dmx, 1);
    return n;
}

static int claim_thread(SceSize a, void *b) {
    (void)a; (void)b;
    char body[256];
    char rid[80], cid[80];
    if (g_claim_row.reward_num) snprintf(rid, sizeof(rid), "%s", g_claim_row.reward_id);
    else snprintf(rid, sizeof(rid), "\"%s\"", g_claim_row.reward_id);
    if (g_claim_row.campaign_num) snprintf(cid, sizeof(cid), "%s", g_claim_row.campaign_id);
    else snprintf(cid, sizeof(cid), "\"%s\"", g_claim_row.campaign_id);
    snprintf(body, sizeof(body), "{\"reward_id\":%s,\"campaign_id\":%s}", rid, cid);

    char *resp = NULL;
    long code = 0;
    int r = account_http("POST", "https://web.kick.com/api/v1/drops/claim", body, &resp, NULL, &code);
    kvita_log("drops claim %s -> %d: %.160s", body, r, resp ? resp : "");
    free(resp);
    g_claim_res = (r == 0) ? 1 : r;
    g_claim_busy = 0;
    if (r == 0) drops_refresh();
    return sceKernelExitDeleteThread(0);
}

void drops_claim(int row_index) {
    if (g_claim_busy) return;
    dmx_init();
    sceKernelLockLwMutex(&g_dmx, 1, NULL);
    int ok = (row_index >= 0 && row_index < g_nrows && g_rows[row_index].claimable);
    if (ok) g_claim_row = g_rows[row_index];
    sceKernelUnlockLwMutex(&g_dmx, 1);
    if (!ok) return;
    g_claim_busy = 1;
    g_claim_res = 0;
    SceUID th = sceKernelCreateThread("KVitaDropsClaim", claim_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_claim_busy = 0; g_claim_res = -1000; }
}

int drops_claim_poll(void) {
    if (g_claim_busy) return 0;
    int r = g_claim_res;
    g_claim_res = 0;
    return r;
}
