#include "predictions.h"
#include "account.h"
#include "logger.h"
#include "mini_json.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POLL_US        (10ULL * 1000 * 1000)   // cada 10 s mientras se ve el directo
#define POLL_FAST_US   ( 4ULL * 1000 * 1000)   // con el panel abierto / tras apostar

typedef struct {
    volatile int quit;
    volatile int poke;
    int gen;
    char slug[64];
} PredCtx;

static SceKernelLwMutexWork g_mx;
static int g_mx_ok = 0;
static Prediction g_pred;
static PredCtx *g_ctx = NULL;
static volatile int g_gen = 0;
static char g_slug[64];

static volatile int g_vbusy = 0;
static volatile int g_vres = 0;
static char g_vmsg[96];
static char g_v_outcome[48];
static long long g_v_amount = 0;

static void mx_init(void) {
    if (!g_mx_ok) { sceKernelCreateLwMutex(&g_mx, "KVitaPred", 0, 0, NULL); g_mx_ok = 1; }
}

// ---------------------------------------------------------------------------
// Tiempo
// ---------------------------------------------------------------------------
long long pred_now_epoch(void) {
    SceRtcTick t;
    if (sceRtcGetCurrentTick(&t) < 0) return 0;
    return (long long)(t.tick / 1000000ULL) - 62135596800LL;
}

static long long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

// "2026-12-08T14:02:53Z" (admite fracción y desfase +hh:mm)
static long long parse_iso(const char *s) {
    if (!s) return 0;
    int Y, M, D, h, mi, se;
    if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &mi, &se) != 6) return 0;
    long long t = days_from_civil(Y, M, D) * 86400LL + h * 3600 + mi * 60 + se;
    const char *z = s + 19;
    while (*z == '.' || (*z >= '0' && *z <= '9')) z++;
    if (*z == '+' || *z == '-') {
        int oh = 0, om = 0;
        sscanf(z + 1, "%d:%d", &oh, &om);
        long long off = oh * 3600 + om * 60;
        t += (*z == '+') ? -off : off;
    }
    return t;
}

// ---------------------------------------------------------------------------
// JSON -> Prediction
// ---------------------------------------------------------------------------
static PredState state_of(const char *s) {
    if (!s) return PRED_OTHER;
    if (!strcmp(s, "ACTIVE")) return PRED_ACTIVE;
    if (!strcmp(s, "LOCKED")) return PRED_LOCKED;
    if (!strcmp(s, "RESOLVED") || !strcmp(s, "COMPLETED") || !strcmp(s, "ENDED")) return PRED_RESOLVED;
    if (!strcmp(s, "CANCELLED") || !strcmp(s, "CANCELED")) return PRED_CANCELLED;
    return PRED_OTHER;
}

// data = objeto "data" de latest / vote. Devuelve 1 si se leyó algo.
static int parse_data(MJsonVal *data, Prediction *p) {
    long long keep_balance = p->balance;
    memset(p, 0, sizeof(*p));
    p->balance = keep_balance;
    if (!mjson_is_object(data)) return 0;

    MJsonVal *pr = mjson_object_get(data, "prediction");
    if (!mjson_is_object(pr)) return 1;   // respuesta valida, sin predicción

    const char *s;
    if ((s = mjson_object_get_str(pr, "id"))) snprintf(p->id, sizeof(p->id), "%s", s);
    if ((s = mjson_object_get_str(pr, "title"))) snprintf(p->title, sizeof(p->title), "%s", s);
    s = mjson_object_get_str(pr, "state");
    snprintf(p->state_raw, sizeof(p->state_raw), "%s", s ? s : "");
    p->state = state_of(s);
    p->duration = (int)mjson_object_get_int(pr, "duration", 0);
    p->created_epoch = parse_iso(mjson_object_get_str(pr, "created_at"));
    p->locked_epoch = parse_iso(mjson_object_get_str(pr, "locked_at"));
    const char *win = mjson_object_get_str(pr, "winning_outcome_id");

    MJsonVal *oc = mjson_object_get(pr, "outcomes");
    size_t n = mjson_is_array(oc) ? mjson_array_size(oc) : 0;
    for (size_t i = 0; i < n && p->n_out < PRED_MAX_OUTCOMES; i++) {
        MJsonVal *o = mjson_array_get(oc, i);
        if (!mjson_is_object(o)) continue;
        PredOutcome *d = &p->out[p->n_out++];
        if ((s = mjson_object_get_str(o, "id"))) snprintf(d->id, sizeof(d->id), "%s", s);
        if ((s = mjson_object_get_str(o, "title"))) snprintf(d->title, sizeof(d->title), "%s", s);
        d->total = mjson_object_get_int(o, "total_vote_amount", 0);
        d->votes = (int)mjson_object_get_int(o, "vote_count", 0);
        MJsonVal *rr = mjson_object_get(o, "return_rate");
        d->rate = (rr && mjson_type(rr) == MJSON_NUMBER) ? mjson_as_number(rr) : 0.0;
        d->winner = (win && d->id[0] && !strcmp(win, d->id)) || mjson_object_get_bool(o, "is_winner", 0);
    }

    MJsonVal *uv = mjson_object_get(data, "user_vote");
    if (mjson_is_object(uv)) {
        const char *oid = mjson_object_get_str(uv, "outcome_id");
        if (oid && oid[0]) {
            p->voted = 1;
            snprintf(p->vote_outcome, sizeof(p->vote_outcome), "%s", oid);
            p->vote_amount = mjson_object_get_int(uv, "total_vote_amount", 0);
        }
    }
    p->valid = 1;
    return 1;
}

static void store(const Prediction *p, int gen) {
    if (gen != g_gen) return;
    sceKernelLockLwMutex(&g_mx, 1, NULL);
    g_pred = *p;
    sceKernelUnlockLwMutex(&g_mx, 1);
}

static int fetch_latest(const char *slug, int gen) {
    char url[192];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s/predictions/latest", slug);
    char *body = NULL;
    long code = 0;
    int r = account_http("GET", url, NULL, &body, NULL, &code);
    if (r == 0 && body) {
        MJsonVal *root = mjson_parse(body);
        Prediction p;
        sceKernelLockLwMutex(&g_mx, 1, NULL);
        p = g_pred;
        sceKernelUnlockLwMutex(&g_mx, 1);
        if (root && mjson_is_object(root) && parse_data(mjson_object_get(root, "data"), &p)) store(&p, gen);
        if (root) mjson_free(root);
    } else if (code == 404) {
        Prediction p;
        memset(&p, 0, sizeof(p));
        p.balance = -1;
        store(&p, gen);    // el canal no tiene predicciones
    }
    free(body);
    return r;
}

// Saldo de puntos del canal. La ruta exacta no está confirmada: si falla se queda en -1
// y el log guarda la respuesta para ajustarla.
static void fetch_balance(const char *slug, int gen) {
    static int logged = 0;
    char url[192];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s/points", slug);
    char *body = NULL;
    long code = 0;
    int r = account_http("GET", url, NULL, &body, NULL, &code);
    long long bal = -1;
    if (r == 0 && body) {
        if (!logged) { kvita_log("pred: points -> %.200s", body); logged = 1; }   // {"data":{"points":N}}
        MJsonVal *root = mjson_parse(body);
        MJsonVal *d = root ? mjson_object_get(root, "data") : NULL;
        MJsonVal *src = mjson_is_object(d) ? d : root;
        if (mjson_is_object(src)) {
            const char *keys[] = { "points", "balance", "amount", "total" };
            for (int i = 0; i < 4 && bal < 0; i++) {
                MJsonVal *v = mjson_object_get(src, keys[i]);
                if (v && mjson_type(v) == MJSON_NUMBER) bal = (long long)mjson_as_number(v);
            }
        }
        if (root) mjson_free(root);
    }
    free(body);
    if (gen != g_gen) return;
    sceKernelLockLwMutex(&g_mx, 1, NULL);
    g_pred.balance = bal;
    sceKernelUnlockLwMutex(&g_mx, 1);
}

static int poll_thread(SceSize a, void *argp) {
    (void)a;
    PredCtx *ctx = *(PredCtx **)argp;
    int first = 1;
    while (!ctx->quit) {
        int poked = ctx->poke;
        ctx->poke = 0;
        fetch_latest(ctx->slug, ctx->gen);
        Prediction p;
        pred_get(&p);
        // Saldo: al empezar, al abrir el panel y mientras haya una predicción abierta
        if (first || poked || (p.valid && p.state == PRED_ACTIVE)) fetch_balance(ctx->slug, ctx->gen);
        first = 0;
        pred_get(&p);
        SceUInt64 wait = (p.valid && (p.state == PRED_ACTIVE || p.state == PRED_LOCKED)) ? POLL_FAST_US * 2 : POLL_US;
        for (SceUInt64 w = 0; w < wait && !ctx->quit && !ctx->poke; w += 100000) sceKernelDelayThread(100 * 1000);
    }
    free(ctx);
    return sceKernelExitDeleteThread(0);
}

void pred_start(const char *slug) {
    pred_stop();
    mx_init();
    if (!slug || !slug[0] || !account_is_linked()) return;
    PredCtx *ctx = (PredCtx *)calloc(1, sizeof(PredCtx));
    if (!ctx) return;
    ctx->gen = ++g_gen;
    snprintf(ctx->slug, sizeof(ctx->slug), "%s", slug);
    snprintf(g_slug, sizeof(g_slug), "%s", slug);
    SceUID th = sceKernelCreateThread("KVitaPred", poll_thread, 0x64, 128 * 1024, 0, 0, NULL);
    if (th < 0) { free(ctx); return; }
    g_ctx = ctx;
    sceKernelStartThread(th, sizeof(ctx), &ctx);
}

void pred_stop(void) {
    mx_init();
    if (g_ctx) { g_ctx->quit = 1; g_ctx = NULL; }
    g_gen++;
    sceKernelLockLwMutex(&g_mx, 1, NULL);
    memset(&g_pred, 0, sizeof(g_pred));
    g_pred.balance = -1;
    sceKernelUnlockLwMutex(&g_mx, 1);
}

void pred_poke(void) { if (g_ctx) g_ctx->poke = 1; }

int pred_get(Prediction *out) {
    mx_init();
    sceKernelLockLwMutex(&g_mx, 1, NULL);
    *out = g_pred;
    sceKernelUnlockLwMutex(&g_mx, 1);
    return out->valid;
}

// ---------------------------------------------------------------------------
// Apostar
// ---------------------------------------------------------------------------
static int vote_thread(SceSize a, void *b) {
    (void)a; (void)b;
    int gen = g_gen;
    char url[192], body[160];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s/predictions/vote", g_slug);
    snprintf(body, sizeof(body), "{\"amount\":%lld,\"outcome_id\":\"%s\"}", g_v_amount, g_v_outcome);
    char *resp = NULL;
    long code = 0;
    int r = account_http("POST", url, body, &resp, NULL, &code);
    kvita_log("pred vote %s -> %d (http %ld): %.160s", body, r, code, resp ? resp : "");

    g_vmsg[0] = 0;
    MJsonVal *root = resp ? mjson_parse(resp) : NULL;
    if (root && mjson_is_object(root)) {
        const char *m = mjson_object_get_str(root, "message");
        if (m && r != 0) snprintf(g_vmsg, sizeof(g_vmsg), "%s", m);
        if (r == 0) {
            Prediction p;
            pred_get(&p);
            if (parse_data(mjson_object_get(root, "data"), &p)) {
                if (p.balance >= 0) p.balance -= g_v_amount;
                if (p.balance < 0 && p.balance != -1) p.balance = 0;
                store(&p, gen);
            }
        }
    }
    if (root) mjson_free(root);
    free(resp);
    g_vres = (r == 0) ? 1 : r;
    g_vbusy = 0;
    pred_poke();
    return sceKernelExitDeleteThread(0);
}

void pred_vote(int idx, long long amount) {
    if (g_vbusy || amount <= 0) return;
    Prediction p;
    pred_get(&p);
    if (!p.valid || p.state != PRED_ACTIVE || idx < 0 || idx >= p.n_out) return;
    snprintf(g_v_outcome, sizeof(g_v_outcome), "%s", p.out[idx].id);
    g_v_amount = amount;
    g_vres = 0;
    g_vbusy = 1;
    SceUID th = sceKernelCreateThread("KVitaPredVote", vote_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_vbusy = 0; g_vres = -1000; }
}

int pred_vote_busy(void) { return g_vbusy; }

int pred_vote_poll(char *msg, int cap) {
    if (g_vbusy) return 0;
    int r = g_vres;
    g_vres = 0;
    if (msg && cap > 0) snprintf(msg, cap, "%s", r < 0 ? g_vmsg : "");
    return r;
}
