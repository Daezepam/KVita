#include "vods.h"
#include "account.h"
#include "kick_api.h"
#include "logger.h"
#include "mini_json.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static VodInfo g_list[VODS_MAX];
static volatile int g_n = 0;
static volatile int g_busy = 0;
static volatile int g_err = 0;
static char g_slug[64];
static long long g_cid = 0;

// Con sesion se usa el token (como la web); sin ella, la peticion va sin Authorization.
static int vod_http_body(const char *method, const char *url, const char *json, char **out) {
    long code = 0;
    if (account_is_linked()) return account_http(method, url, json, out, NULL, &code);
    return account_http_public(method, url, json, out, NULL, &code);
}
static int vod_http(const char *method, const char *url, char **out) {
    return vod_http_body(method, url, NULL, out);
}

static void rand_uuid(char *out) {   // UUID v4 para session_id / player_device_id
    static unsigned int seed = 0;
    if (!seed) seed = (unsigned int)sceKernelGetProcessTimeWide() ^ 0x9E3779B9u;
    unsigned char b[16];
    for (int i = 0; i < 16; i++) { seed = seed * 1103515245u + 12345u; b[i] = (unsigned char)(seed >> 16); }
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    sprintf(out, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

static int fetch_thread(SceSize a, void *b) {
    (void)a; (void)b;
    long long cid = g_cid;
    if (cid <= 0) kick_fetch_live_ids(g_slug, &cid, NULL, NULL);
    if (cid <= 0) { g_err = -2004; g_busy = 0; return sceKernelExitDeleteThread(0); }

    char url[160];
    snprintf(url, sizeof(url), "https://web.kick.com/api/v1/channels/%lld/videos", cid);
    char *body = NULL;
    int r = vod_http("GET", url, &body);
    int n = 0;
    if (r == 0 && body) {
        MJsonVal *root = mjson_parse(body);
        MJsonVal *arr = root ? mjson_object_get(root, "data") : NULL;
        if (!mjson_is_array(arr) && mjson_is_array(root)) arr = root;
        if (mjson_is_array(arr)) {
            size_t cnt = mjson_array_size(arr);
            for (size_t i = 0; i < cnt && n < VODS_MAX; i++) {
                MJsonVal *o = mjson_array_get(arr, i);
                if (!mjson_is_object(o)) continue;
                const char *id = mjson_object_get_str(o, "id");
                if (!id || !id[0]) continue;
                if (mjson_object_get_bool(o, "is_live", 0)) continue;
                VodInfo *v = &g_list[n];
                memset(v, 0, sizeof(*v));
                snprintf(v->id, sizeof(v->id), "%s", id);
                const char *t = mjson_object_get_str(o, "title");
                snprintf(v->title, sizeof(v->title), "%s", t ? t : "");
                MJsonVal *cat = mjson_object_get(o, "category");
                const char *cn = mjson_is_object(cat) ? mjson_object_get_str(cat, "name") : NULL;
                snprintf(v->category, sizeof(v->category), "%s", cn ? cn : "");
                const char *st = mjson_object_get_str(o, "start_time");
                if (st) snprintf(v->date, sizeof(v->date), "%.10s", st);
                v->duration = (int)mjson_object_get_int(o, "duration", 0);
                v->views = (int)mjson_object_get_int(o, "viewer_count", 0);
                MJsonVal *th = mjson_object_get(o, "thumbnail");
                const char *ts = mjson_is_object(th) ? mjson_object_get_str(th, "src") : NULL;
                if (ts && strlen(ts) < sizeof(v->thumb)) snprintf(v->thumb, sizeof(v->thumb), "%s", ts);
                n++;
            }
        } else {
            r = -2002;
            kvita_log("vods: respuesta inesperada %.200s", body);
        }
        if (root) mjson_free(root);
    }
    free(body);
    g_n = n;
    g_err = (r != 0) ? (r < 0 ? r : -1) : 0;
    kvita_log("vods: %s -> %d videos (err %d)", g_slug, n, g_err);
    g_busy = 0;
    return sceKernelExitDeleteThread(0);
}

void vods_fetch(const char *slug, long long channel_id) {
    if (g_busy) return;
    snprintf(g_slug, sizeof(g_slug), "%s", slug ? slug : "");
    g_cid = channel_id;
    g_n = 0;
    g_err = 0;
    g_busy = 1;
    SceUID th = sceKernelCreateThread("KVitaVods", fetch_thread, 0x64, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_busy = 0; g_err = -1000; }
}

int vods_busy(void) { return g_busy; }
int vods_error(void) { return g_err; }

int vods_get(VodInfo *out, int max) {
    if (g_busy) return 0;
    int n = g_n < max ? g_n : max;
    memcpy(out, g_list, sizeof(VodInfo) * (size_t)n);
    return n;
}

int vods_resolve_manifest(const char *slug, const char *video_id, char *out, int cap) {
    out[0] = 0;
    char url[200];
    snprintf(url, sizeof(url), "https://web.kick.com/api/v1/stream/%s/playback", video_id);
    // Kick responde 400 sin este cuerpo (el mismo que manda su reproductor web; los
    // "sdk" van como no disponibles para que no espere anuncios ni analitica)
    static char dev_id[40];
    if (!dev_id[0]) rand_uuid(dev_id);
    char sess[40], req[1400];
    rand_uuid(sess);
    snprintf(req, sizeof(req),
        "{\"video_player\":{\"player\":{\"player_name\":\"web\",\"player_version\":\"web_57447d22\","
        "\"player_software\":\"IVS Player\",\"player_software_version\":\"1.56.2\"},"
        "\"mux_sdk\":{\"sdk_available\":false},\"pal_sdk\":{\"sdk_available\":false,\"nonce\":\"\"},"
        "\"datazoom_sdk\":{\"sdk_available\":false},\"google_ads_sdk\":{\"sdk_available\":false},"
        "\"ima_sdk\":{\"sdk_available\":false}},"
        "\"video_session\":{\"page_type\":\"video\",\"player_remote_played\":false,\"enable_sampling\":false,"
        "\"url_path\":\"%s/videos/%s\",\"autoplay_behaviour\":\"auto\",\"play_muted\":false,"
        "\"viewer_connection_type\":\"\"},"
        "\"user_session\":{\"session_id\":\"%s\",\"player_device_id\":\"%s\",\"browser_lang\":\"es\","
        "\"non_personalised_ads\":true,\"gdpr\":0}}",
        slug ? slug : "", video_id, sess, dev_id);
    char *body = NULL;
    int r = vod_http_body("POST", url, req, &body);
    char session[4096] = "";
    if (r == 0 && body) {
        MJsonVal *root = mjson_parse(body);
        MJsonVal *pu = root ? mjson_object_get(root, "playback_url") : NULL;
        if (mjson_is_object(pu)) {
            const char *v = mjson_object_get_str(pu, "vod");
            if (v && v[0]) snprintf(out, cap, "%s", v);
            const char *s = mjson_object_get_str(pu, "vod_session");
            if (s && s[0]) snprintf(session, sizeof(session), "%s", s);
        } else {
            kvita_log("vod playback: %.200s", body);
        }
        if (root) mjson_free(root);
    }
    free(body);
    if (out[0]) return 0;

    // Respaldo: vod_session -> manifestUrl
    if (session[0]) {
        body = NULL;
        r = vod_http("GET", session, &body);
        if (r != 0) { free(body); body = NULL; r = vod_http("POST", session, &body); }
        if (r == 0 && body) {
            MJsonVal *root = mjson_parse(body);
            const char *m = root ? mjson_object_get_str(root, "manifestUrl") : NULL;
            if (m && m[0]) snprintf(out, cap, "%s", m);
            if (root) mjson_free(root);
        }
        free(body);
    }
    kvita_log("vod %s: manifest %s", video_id, out[0] ? "ok" : "NO");
    return out[0] ? 0 : (r < 0 ? r : -2002);
}
