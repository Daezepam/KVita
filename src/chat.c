// =============================================================================
// KVita - chat del directo
//  1. Al abrir: /api/v2/channels/{id}/messages da los ultimos mensajes (idea de KickVita, MIT).
//  2. En vivo: el WebSocket publico de Pusher que usa la web de Kick
//     (canal chatrooms.{chatroom_id}.v2, evento App\Events\ChatMessageEvent): cada mensaje
//     llega en cuanto se escribe, sin esperar a la siguiente consulta.
//  3. Si el WebSocket no conecta, se vuelve a consultar el historial cada pocos segundos.
// =============================================================================
#include "chat.h"
#include "kick_api.h"
#include "mini_json.h"
#include "logger.h"
#include "ws_client.h"
#include "account.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VISIBLE_MAX   80        // mensajes que se conservan para dibujar
#define PENDING_MAX   160       // en espera de soltarse
#define PENDING_LAG   60        // si hay mas pendientes, se saltan los viejos (no quedarse atras)
#define SEEN_MAX      512
#define FIRST_BATCH   14        // al abrir: los ultimos N de golpe, para no empezar vacio
// Chat en vivo: Kick cambio Pusher por Centrifugo (dic 2026). Flujo de la web:
//   POST web.kick.com/api/v1/realtime/auth/connection {"client_id":uuid} -> token (sin sesion)
//   POST web.kick.com/api/v1/realtime/channels/{channelId}/chat/connection -> url del websocket
//   WS:  {"id":1,"connect":{"name":"js","token":T}}  +  {"id":2,"subscribe":{"channel":"chatrooms.N.v2"}}
//   Llegan {"push":{"pub":{"data":{"event":"App\\Events\\ChatMessageEvent","data":"<json>"}}}}
//   y "{}" como ping, que se contesta con "{}".
#define RT_HOST_DEFAULT "realtime.us-east-1.platform.kick.com"
#define RT_PATH_DEFAULT "/connection/websocket"
#define LIVE_SPACING_US  90000ULL     // separacion minima entre mensajes en vivo (se ve fluir)
#define LIVE_MAX_LAG_US  2500000ULL   // como mucho este retraso; si no, se comprime

static SceKernelLwMutexWork g_mx;
static int g_mx_ok = 0;
static SceUID g_thid = -1;
static volatile int g_quit = 0;
static volatile int g_running = 0;

static char g_slug[64];
static long long g_channel_id = 0;

static ChatMsg g_vis[VISIBLE_MAX];
static int g_vis_head = 0, g_vis_count = 0;
static ChatMsg *g_pend = NULL;           // PENDING_MAX
static uint64_t g_pend_at[PENDING_MAX];  // momento (us) en que cada pendiente debe aparecer
static int g_pend_head = 0, g_pend_count = 0;
static uint64_t g_seen[SEEN_MAX];
static int g_seen_pos = 0;
static uint32_t g_seq = 0;
static volatile ChatState g_state = CHAT_LOADING;

// Ritmo de salida: cada bloque se reparte a lo largo del tiempo REAL que suele pasar entre
// bloques con mensajes (Kick cachea la respuesta unos segundos), asi el chat fluye continuo
// con unos segundos de retraso en vez de llegar a golpes.
static uint64_t g_last_batch_us = 0;
static float g_gap_ms = 2500.0f;        // media movil del tiempo entre bloques con mensajes
static uint64_t g_last_sched_us = 0;    // ultimo momento programado

static uint64_t now_us(void) { return sceKernelGetProcessTimeWide(); }

#define LOCK()   sceKernelLockLwMutex(&g_mx, 1, NULL)
#define UNLOCK() sceKernelUnlockLwMutex(&g_mx, 1)

static uint64_t hash_id(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211ULL; }
    return h ? h : 1;
}

static int seen_has(uint64_t h) {
    for (int i = 0; i < SEEN_MAX; i++) if (g_seen[i] == h) return 1;
    return 0;
}

static void seen_add(uint64_t h) {
    g_seen[g_seen_pos] = h;
    g_seen_pos = (g_seen_pos + 1) % SEEN_MAX;
}

static uint32_t parse_color(const char *s) {
    if (!s || s[0] != '#' || strlen(s) < 7) return 0;
    return (uint32_t)strtoul(s + 1, NULL, 16) & 0xFFFFFFu;
}

static uint32_t badge_bit(const char *type) {
    if (!type) return 0;
    if (!strcmp(type, "broadcaster")) return CHAT_BADGE_BROADCASTER;
    if (!strcmp(type, "moderator"))   return CHAT_BADGE_MODERATOR;
    if (!strcmp(type, "vip"))         return CHAT_BADGE_VIP;
    if (!strcmp(type, "og"))          return CHAT_BADGE_OG;
    if (!strcmp(type, "subscriber"))  return CHAT_BADGE_SUBSCRIBER;
    if (!strcmp(type, "founder"))     return CHAT_BADGE_FOUNDER;
    if (!strcmp(type, "verified"))    return CHAT_BADGE_VERIFIED;
    if (!strcmp(type, "sub_gifter"))  return CHAT_BADGE_GIFTER;
    if (!strcmp(type, "staff"))       return CHAT_BADGE_STAFF;
    return 0;
}

// Copia el texto dejando solo lo que la fuente puede dibujar (latin, cirilico, puntuacion);
// los emojis y otros alfabetos se quitan para no ver cajas vacias.
static void sanitize(const char *in, char *out, size_t cap) {
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)in;
    int last_space = 0;
    while (*p && n + 4 < cap) {
        uint32_t cp;
        int len;
        if (p[0] < 0x80) { cp = p[0]; len = 1; }
        else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
        else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3; }
        else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { cp = 0x10000; len = 4; }
        else { p++; continue; }

        int keep = (cp >= 0x20 && cp < 0x250) || (cp >= 0x400 && cp < 0x460) || (cp >= 0x2010 && cp < 0x2030) || cp == 0x20AC;
        if (cp == '\n' || cp == '\r' || cp == '\t') { cp = ' '; keep = 1; len = 1; }
        if (keep) {
            int is_space = (cp == ' ');
            if (!(is_space && last_space)) {
                if (cp == ' ') out[n++] = ' ';
                else { memcpy(out + n, p, (size_t)len); n += (size_t)len; }
            }
            last_space = is_space;
        }
        p += len;
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

static void push_pending(const ChatMsg *m, uint64_t at) {
    if (g_pend_count == PENDING_MAX) {
        g_pend_head = (g_pend_head + 1) % PENDING_MAX;
        g_pend_count--;
    }
    int idx = (g_pend_head + g_pend_count) % PENDING_MAX;
    g_pend[idx] = *m;
    g_pend_at[idx] = at;
    g_pend_count++;
}

static void push_visible(const ChatMsg *m) {
    if (g_vis_count == VISIBLE_MAX) {
        g_vis_head = (g_vis_head + 1) % VISIBLE_MAX;
        g_vis_count--;
    }
    g_vis[(g_vis_head + g_vis_count) % VISIBLE_MAX] = *m;
    g_vis_count++;
}

// Un mensaje (mismo formato en el historial y en el WebSocket). 1 si es nuevo y valido.
static int parse_msg(MJsonVal *m, uint64_t h, ChatMsg *cm) {
    MJsonVal *snd = mjson_object_get(m, "sender");
    const char *user = snd ? mjson_object_get_str(snd, "username") : NULL;
    const char *content = mjson_object_get_str(m, "content");
    if (!user || !user[0] || !content || !content[0]) return 0;

    LOCK();
    int dup = seen_has(h);
    if (!dup) seen_add(h);
    UNLOCK();
    if (dup) return 0;

    memset(cm, 0, sizeof(*cm));
    sanitize(user, cm->user, sizeof(cm->user));
    sanitize(content, cm->text, sizeof(cm->text));
    if (!cm->user[0] || !cm->text[0]) return 0;
    MJsonVal *ident = snd ? mjson_object_get(snd, "identity") : NULL;
    if (ident) {
        cm->color = parse_color(mjson_object_get_str(ident, "color"));
        MJsonVal *badges = mjson_object_get(ident, "badges");
        if (mjson_is_array(badges)) {
            for (size_t b = 0; b < mjson_array_size(badges); b++) {
                MJsonVal *bd = mjson_array_get(badges, b);
                if (mjson_is_object(bd)) cm->badges |= badge_bit(mjson_object_get_str(bd, "type"));
            }
        }
    }
    return 1;
}

static uint64_t msg_hash(MJsonVal *m) {
    char idbuf[48];
    const char *ids = mjson_object_get_str(m, "id");
    if (ids) snprintf(idbuf, sizeof(idbuf), "%s", ids);
    else snprintf(idbuf, sizeof(idbuf), "%lld", mjson_object_get_int(m, "id", 0));
    return hash_id(idbuf);
}

// Mensaje en vivo (WebSocket): a la cola casi al instante, con un minimo de separacion
static void push_live(ChatMsg *cm) {
    LOCK();
    uint64_t now = now_us();
    uint64_t t = g_last_sched_us + LIVE_SPACING_US;
    if (t < now) t = now;
    if (t > now + LIVE_MAX_LAG_US) t = now + LIVE_MAX_LAG_US;
    g_last_sched_us = t;
    cm->seq = ++g_seq;
    push_pending(cm, t);
    UNLOCK();
}

typedef struct { int got; int subscribed; WsConn *ws; } RtCtx;

static void rt_chat_event(RtCtx *rc, MJsonVal *d) {
    const char *ev = mjson_object_get_str(d, "event");
    if (!ev || !strstr(ev, "ChatMessageEvent")) return;
    const char *data = mjson_object_get_str(d, "data");
    MJsonVal *m = data ? mjson_parse(data) : NULL;
    if (m && mjson_is_object(m)) {
        ChatMsg cm;
        if (parse_msg(m, msg_hash(m), &cm)) {
            push_live(&cm);
            rc->got++;
        }
    }
    if (m) mjson_free(m);
}

static void rt_line(RtCtx *rc, const char *line) {
    if (!strcmp(line, "{}")) { ws_send_text(rc->ws, "{}"); return; }   // ping del servidor
    MJsonVal *root = mjson_parse(line);
    if (!root || !mjson_is_object(root)) { if (root) mjson_free(root); return; }
    MJsonVal *push = mjson_object_get(root, "push");
    if (mjson_is_object(push)) {
        MJsonVal *pub = mjson_object_get(push, "pub");
        MJsonVal *d = mjson_is_object(pub) ? mjson_object_get(pub, "data") : NULL;
        if (mjson_is_object(d)) rt_chat_event(rc, d);
        MJsonVal *disc = mjson_object_get(push, "disconnect");
        if (disc) kvita_log("realtime: desconectado %.160s", line);
    } else if (mjson_object_get(root, "error")) {
        kvita_log("realtime: error %.200s", line);
    } else if (mjson_object_get_int(root, "id", 0) == 2 && mjson_object_get(root, "subscribe")) {
        rc->subscribed = 1;
    }
    mjson_free(root);
}

// Un frame puede traer varios JSON separados por salto de linea
static void on_realtime(const char *txt, size_t len, void *user) {
    RtCtx *rc = (RtCtx *)user;
    char *buf = (char *)malloc(len + 1);
    if (!buf) return;
    memcpy(buf, txt, len);
    buf[len] = 0;
    char *save = NULL;
    for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
        if (l[0]) rt_line(rc, l);
    free(buf);
}

// Id del chatroom (lo pide el WebSocket) leyendo /api/v2/channels/{slug}
static long long fetch_chatroom_id(KickHttp *http) {
    if (!g_slug[0]) return 0;
    char url[160];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s", g_slug);
    void *buf = NULL;
    size_t n = 0;
    long long id = 0;
    if (kick_http_get(http, url, &buf, &n, NULL) == 0 && buf) {
        MJsonVal *root = mjson_parse((const char *)buf);
        MJsonVal *room = root ? mjson_object_get(root, "chatroom") : NULL;
        if (mjson_is_object(room)) id = mjson_object_get_int(room, "id", 0);
        if (root && g_channel_id <= 0) g_channel_id = mjson_object_get_int(root, "id", 0);
        if (root) mjson_free(root);
    }
    free(buf);
    return id;
}

static void rt_uuid(char *out) {
    static unsigned int seed = 0;
    if (!seed) seed = (unsigned int)now_us() ^ 0x5bd1e995u;
    unsigned char b[16];
    for (int i = 0; i < 16; i++) { seed = seed * 1103515245u + 12345u; b[i] = (unsigned char)(seed >> 16); }
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    sprintf(out, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

// URL del websocket que da Kick para este canal (si falla, la de siempre)
static void rt_endpoint(const char *client_id, char *host, size_t hn, char *path, size_t pn) {
    snprintf(host, hn, "%s", RT_HOST_DEFAULT);
    snprintf(path, pn, "%s", RT_PATH_DEFAULT);
    if (g_channel_id <= 0) return;
    char url[160], body[200];
    snprintf(url, sizeof(url), "https://web.kick.com/api/v1/realtime/channels/%lld/chat/connection", g_channel_id);
    snprintf(body, sizeof(body),
             "{\"client\":{\"id\":\"%s\",\"type\":\"web\"},\"capabilities\":{\"accepted_providers\":[{\"provider\":\"centrifugo\"}]}}",
             client_id);
    char *resp = NULL;
    long code = 0;
    if (account_http_public("POST", url, body, &resp, NULL, &code) == 0 && resp) {
        const char *w = strstr(resp, "wss://");
        if (w) {
            w += 6;
            const char *sl = strchr(w, '/');
            const char *q = strchr(w, '"');
            if (sl && q && sl < q && (size_t)(sl - w) < hn && (size_t)(q - sl) < pn) {
                snprintf(host, hn, "%.*s", (int)(sl - w), w);
                snprintf(path, pn, "%.*s", (int)(q - sl), sl);
            }
        }
    }
    free(resp);
}

// Sesion en vivo por Centrifugo. Devuelve 1 si llego a suscribirse o a recibir mensajes.
static int realtime_session(long long chatroom_id) {
    char cid[40], body[80], host[96], path[128];
    rt_uuid(cid);
    snprintf(body, sizeof(body), "{\"client_id\":\"%s\"}", cid);
    char *resp = NULL;
    long code = 0;
    char token[512] = "";
    if (account_http_public("POST", "https://web.kick.com/api/v1/realtime/auth/connection", body, &resp, NULL, &code) == 0 && resp) {
        MJsonVal *root = mjson_parse(resp);
        MJsonVal *d = root ? mjson_object_get(root, "data") : NULL;
        const char *t = mjson_is_object(d) ? mjson_object_get_str(d, "token") : NULL;
        if (t && strlen(t) < sizeof(token)) snprintf(token, sizeof(token), "%s", t);
        if (root) mjson_free(root);
    }
    free(resp);
    if (!token[0]) { kvita_log("realtime: sin token (http %ld)", code); return 0; }
    rt_endpoint(cid, host, sizeof(host), path, sizeof(path));

    int err = 0;
    WsConn *ws = ws_connect(host, path, &g_quit, &err);
    if (!ws) { kvita_log("realtime: no conecta a %s (%d)", host, err); return 0; }
    RtCtx rc;
    memset(&rc, 0, sizeof(rc));
    rc.ws = ws;
    char msg[720];
    snprintf(msg, sizeof(msg), "{\"id\":1,\"connect\":{\"name\":\"js\",\"token\":\"%s\"}}", token);
    ws_send_text(ws, msg);
    snprintf(msg, sizeof(msg), "{\"id\":2,\"subscribe\":{\"channel\":\"chatrooms.%lld.v2\"}}", chatroom_id);
    ws_send_text(ws, msg);
    kvita_log("Chat: en vivo por WebSocket (%s, chatroom %lld)", host, chatroom_id);

    while (!g_quit) {
        if (ws_poll(ws, on_realtime, &rc) < 0) break;
        if (rc.got > 0) g_state = CHAT_OK;
        sceKernelDelayThread(40 * 1000);
    }
    ws_close(ws);
    kvita_log("Chat: WebSocket cerrado (suscrito %d, mensajes %d)", rc.subscribed, rc.got);
    return (rc.subscribed || rc.got > 0) ? 1 : 0;
}

// Procesa una respuesta: devuelve cuantos mensajes nuevos hubo
static int ingest(const char *json, int first) {
    MJsonVal *root = mjson_parse(json);
    if (!root) return -1;
    MJsonVal *data = mjson_object_get(root, "data");
    MJsonVal *arr = data ? mjson_object_get(data, "messages") : NULL;
    if (!mjson_is_array(arr)) arr = mjson_object_get(root, "messages");
    if (!mjson_is_array(arr)) { mjson_free(root); return -1; }

    int n = (int)mjson_array_size(arr);
    int newest_first = 1;
    if (n >= 2) {
        const char *a = mjson_object_get_str(mjson_array_get(arr, 0), "created_at");
        const char *b = mjson_object_get_str(mjson_array_get(arr, (size_t)n - 1), "created_at");
        if (a && b) newest_first = strcmp(a, b) > 0;
    }

    ChatMsg *batch = (ChatMsg *)malloc(sizeof(ChatMsg) * (size_t)(n > 0 ? n : 1));
    int got = 0;
    for (int k = 0; k < n && batch; k++) {
        MJsonVal *m = mjson_array_get(arr, (size_t)(newest_first ? n - 1 - k : k));
        if (!mjson_is_object(m)) continue;

        uint64_t h = msg_hash(m);

        if (parse_msg(m, h, &batch[got])) got++;
    }
    mjson_free(root);

    LOCK();
    int start = 0;
    if (first && got > FIRST_BATCH) start = got - FIRST_BATCH;
    uint64_t now = now_us();
    if (!first && got > 0) {
        // Medir cada cuanto llegan de verdad los bloques
        if (g_last_batch_us) {
            float gap = (float)(now - g_last_batch_us) / 1000.0f;
            if (gap > 300.0f && gap < 15000.0f) g_gap_ms = g_gap_ms * 0.7f + gap * 0.3f;
        }
        g_last_batch_us = now;
    } else if (first) {
        g_last_batch_us = now;
    }
    float span = g_gap_ms;
    if (span < 800.0f) span = 800.0f;
    if (span > 6000.0f) span = 6000.0f;
    uint64_t t = (g_last_sched_us > now) ? g_last_sched_us : now;
    // Si nos atrasamos mas de 6 s respecto al directo, comprimir para alcanzarlo
    if (t > now + 6000000ULL) t = now + 6000000ULL;
    uint64_t step = (got - start > 0) ? (uint64_t)(span * 1000.0f) / (uint64_t)(got - start) : 0;
    for (int i = start; i < got; i++) {
        batch[i].seq = ++g_seq;
        if (first) {
            push_visible(&batch[i]);
        } else {
            t += step;
            push_pending(&batch[i], t);
        }
    }
    if (!first) g_last_sched_us = t;
    UNLOCK();
    free(batch);
    return got;
}

static int chat_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    KickHttp *http = kick_http_new(&g_quit);

    // Sin id de canal: buscarlo por el slug
    if (g_channel_id <= 0 && g_slug[0]) {
        ChannelInfo ci;
        if (kick_fetch_channel_info(g_slug, &ci) == 0) g_channel_id = ci.channel_id;
    }
    if (!http || g_channel_id <= 0) {
        kvita_log("Chat: sin id de canal para %s", g_slug);
        g_state = CHAT_ERROR;
        if (http) kick_http_free(http);
        g_running = 0;
        return 0;
    }

    char url[160];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%lld/messages", g_channel_id);
    kvita_log("Chat: leyendo canal %lld", g_channel_id);

    int first = 1, fails = 0, interval_ms = 2000;
    long long chatroom = 0;
    int ws_fails = 0;
    uint64_t next_ws_try = 0;
    while (!g_quit) {
        // Tras cargar el historial: pasar a tiempo real por WebSocket
        if ((!first || fails >= 2) && now_us() >= next_ws_try) {
            if (chatroom <= 0) chatroom = fetch_chatroom_id(http);
            if (chatroom > 0 && !g_quit) {
                int ok = realtime_session(chatroom);
                if (g_quit) break;
                ws_fails = ok ? 0 : ws_fails + 1;
                // Se cayo: una consulta normal para recuperar lo perdido y reintentar.
                // Si falla seguido, quedarse un rato consultando como antes.
                next_ws_try = now_us() + (ws_fails >= 3 ? 60000000ULL : (ok ? 1000000ULL : 5000000ULL));
                if (ws_fails == 3) kvita_log("Chat: WebSocket no disponible, se consulta cada pocos segundos");
            } else {
                next_ws_try = now_us() + 60000000ULL;
            }
        }

        void *buf = NULL;
        size_t n = 0;
        int r = kick_http_get(http, url, &buf, &n, NULL);
        if (g_quit) { if (buf) free(buf); break; }

        if (r == 0 && buf) {
            int got = ingest((const char *)buf, first);
            fails = 0;
            if (got >= 0) {
                if (first) g_state = (got > 0) ? CHAT_OK : CHAT_QUIET;
                else if (got > 0) g_state = CHAT_OK;
                first = 0;
                // Canal rapido: consultar mas seguido; tranquilo: menos
                if (got >= 20) interval_ms = 1200;
                else if (got >= 5) interval_ms = 2000;
                else interval_ms = 3000;
            }
        } else {
            fails++;
            if (fails <= 3) kvita_log("Chat: consulta fallo %d (intento %d)", r, fails);
            if (fails >= 3 && first) g_state = CHAT_ERROR;
            interval_ms = fails > 4 ? 8000 : 3000;
        }
        if (buf) free(buf);

        for (int t = 0; t < interval_ms && !g_quit; t += 50) sceKernelDelayThread(50 * 1000);
    }

    kick_http_free(http);
    g_running = 0;
    return 0;
}

void chat_stop(void) {
    if (g_thid >= 0) {
        g_quit = 1;
        sceKernelWaitThreadEnd(g_thid, NULL, NULL);
        sceKernelDeleteThread(g_thid);
        g_thid = -1;
    }
    g_running = 0;
}

void chat_start(const char *slug, long long channel_id) {
    chat_stop();
    if (!g_mx_ok) {
        sceKernelCreateLwMutex(&g_mx, "KVitaChat", 0, 0, NULL);
        g_pend = (ChatMsg *)malloc(sizeof(ChatMsg) * PENDING_MAX);
        g_mx_ok = 1;
    }
    if (!g_pend) { g_state = CHAT_ERROR; return; }

    LOCK();
    g_vis_head = g_vis_count = 0;
    g_pend_head = g_pend_count = 0;
    memset(g_seen, 0, sizeof(g_seen));
    g_seen_pos = 0;
    g_last_batch_us = 0;
    g_last_sched_us = 0;
    g_gap_ms = 2500.0f;
    UNLOCK();

    snprintf(g_slug, sizeof(g_slug), "%s", slug ? slug : "");
    g_channel_id = channel_id;
    g_state = CHAT_LOADING;
    g_quit = 0;
    g_running = 1;
    g_thid = sceKernelCreateThread("KVitaChat", chat_thread, 0x58, 128 * 1024, 0, 0, NULL);
    if (g_thid >= 0) sceKernelStartThread(g_thid, 0, NULL);
    else { g_running = 0; g_state = CHAT_ERROR; }
}

int chat_is_running(void) {
    return g_thid >= 0;
}

void chat_tick(void) {
    if (!g_mx_ok || g_thid < 0) return;
    LOCK();
    // No quedarse atras en canales enormes: saltar lo mas viejo
    while (g_pend_count > PENDING_LAG) {
        g_pend_head = (g_pend_head + 1) % PENDING_MAX;
        g_pend_count--;
    }
    // Soltar los que ya les toca (como mucho 3 por frame, para que el desplazamiento se vea)
    uint64_t now = now_us();
    int released = 0;
    while (g_pend_count > 0 && g_pend_at[g_pend_head] <= now && released < 3) {
        push_visible(&g_pend[g_pend_head]);
        g_pend_head = (g_pend_head + 1) % PENDING_MAX;
        g_pend_count--;
        released++;
    }
    UNLOCK();
}

int chat_snapshot(ChatMsg *out, int max) {
    if (!g_mx_ok || !out || max <= 0) return 0;
    LOCK();
    int n = g_vis_count < max ? g_vis_count : max;
    int start = g_vis_count - n;
    for (int i = 0; i < n; i++) out[i] = g_vis[(g_vis_head + start + i) % VISIBLE_MAX];
    UNLOCK();
    return n;
}

ChatState chat_state(void) {
    return g_state;
}
