#include "account.h"
#include "app_config.h"
#include "kick_api.h"
#include "logger.h"
#include "mini_json.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <curl/curl.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ACCOUNT_FILE   DATA_DIR "/account.json"
#define KICK_CLIENT_TOKEN "e1393935a959b4020a4491574f6490129f678acdaa92760471263db43487f823"
#define CHROME_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

static SceKernelLwMutexWork g_mx;
static int  g_mx_ok = 0;
static char g_token[512];
static char g_user[64];
static char g_pic[320];
static volatile AccountState g_state = ACC_NONE;
static volatile int g_last_http = 0;

static SceUID g_verify_thid = -1;

#define LOCK()   sceKernelLockLwMutex(&g_mx, 1, NULL)
#define UNLOCK() sceKernelUnlockLwMutex(&g_mx, 1)

// ---------------------------------------------------------------------------
// Guardado
// ---------------------------------------------------------------------------
static void save_account(void) {
    FILE *f = fopen(ACCOUNT_FILE, "wb");
    if (!f) { kvita_log("account: no se pudo escribir %s", ACCOUNT_FILE); return; }
    LOCK();
    fputs("{\"token\":", f);
    mjson_fputs_escaped(f, g_token);
    fputs(",\"user\":", f);
    mjson_fputs_escaped(f, g_user);
    fputs(",\"pic\":", f);
    mjson_fputs_escaped(f, g_pic);
    fprintf(f, ",\"verified\":%d}\n", g_state == ACC_LINKED ? 1 : 0);
    UNLOCK();
    fclose(f);
}

void account_init(void) {
    if (!g_mx_ok) {
        sceKernelCreateLwMutex(&g_mx, "KVitaAccount", 0, 0, NULL);
        g_mx_ok = 1;
    }
    g_token[0] = g_user[0] = g_pic[0] = 0;
    g_state = ACC_NONE;

    MJsonVal *root = mjson_parse_file(ACCOUNT_FILE);
    if (!root) return;
    if (mjson_is_object(root)) {
        const char *t = mjson_object_get_str(root, "token");
        const char *u = mjson_object_get_str(root, "user");
        if (t && t[0]) {
            snprintf(g_token, sizeof(g_token), "%s", t);
            snprintf(g_user, sizeof(g_user), "%s", u ? u : "");
            const char *pc = mjson_object_get_str(root, "pic");
            snprintf(g_pic, sizeof(g_pic), "%s", pc ? pc : "");
            g_state = mjson_object_get_int(root, "verified", 0) ? ACC_LINKED : ACC_UNVERIFIED;
            kvita_log("account: cuenta cargada (%s)", g_user[0] ? g_user : "sin verificar");
        }
    }
    mjson_free(root);
}

AccountState account_state(void) { return g_state; }
int account_is_linked(void) { return g_state == ACC_LINKED || g_state == ACC_UNVERIFIED; }
int account_last_http(void) { return g_last_http; }

void account_get_username(char *out, int cap) {
    if (!out || cap <= 0) return;
    if (!g_mx_ok) { out[0] = 0; return; }
    LOCK();
    snprintf(out, cap, "%s", g_user);
    UNLOCK();
}

void account_get_pic(char *out, int cap) {
    if (!out || cap <= 0) return;
    if (!g_mx_ok) { out[0] = 0; return; }
    LOCK();
    snprintf(out, cap, "%s", g_pic);
    UNLOCK();
}

void account_unlink(void) {
    if (!g_mx_ok) return;
    LOCK();
    memset(g_token, 0, sizeof(g_token));
    g_user[0] = 0;
    g_pic[0] = 0;
    UNLOCK();
    g_state = ACC_NONE;
    sceIoRemove(ACCOUNT_FILE);
    kvita_log("account: cuenta desvinculada");
}

// ---------------------------------------------------------------------------
// HTTP autenticado
// ---------------------------------------------------------------------------
struct Buf { char *d; size_t n, cap; };

static size_t write_cb(void *p, size_t sz, size_t nm, void *u) {
    struct Buf *b = (struct Buf *)u;
    size_t t = sz * nm;
    if (b->n + t + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 16384;
        while (nc < b->n + t + 1) nc *= 2;
        if (nc > 4 * 1024 * 1024) return 0;
        char *nd = (char *)realloc(b->d, nc);
        if (!nd) return 0;
        b->d = nd; b->cap = nc;
    }
    memcpy(b->d + b->n, p, t);
    b->n += t;
    b->d[b->n] = 0;
    return t;
}

static int http_with_token(const char *token, const char *method, const char *url, const char *json_body,
                           char **out, size_t *out_sz, long *out_code) {
    if (out) *out = NULL;
    if (out_sz) *out_sz = 0;
    if (out_code) *out_code = 0;
    if (kick_net_init() < 0) return -1000;

    CURL *c = curl_easy_init();
    if (!c) return -1000;

    char auth[600];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", token ? token : "");

    struct curl_slist *h = NULL;
    h = curl_slist_append(h, "User-Agent: " CHROME_UA);
    h = curl_slist_append(h, "Accept: application/json");
    h = curl_slist_append(h, "Accept-Language: es-ES,es;q=0.9,en;q=0.8");
    h = curl_slist_append(h, "Origin: https://kick.com");
    h = curl_slist_append(h, "Referer: https://kick.com/");
    h = curl_slist_append(h, "X-Client-Token: " KICK_CLIENT_TOKEN);
    h = curl_slist_append(h, "X-App-Platform: web");
    if (token && token[0]) h = curl_slist_append(h, auth);
    if (json_body) h = curl_slist_append(h, "Content-Type: application/json");

    struct Buf b = { NULL, 0, 0 };
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, (void *)&b);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    if (json_body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, json_body);
    }
    if (method && strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    } else if (method && strcmp(method, "POST") == 0 && !json_body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
    }

    CURLcode r = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    if (out_code) *out_code = code;

    if (r != CURLE_OK) {
        free(b.d);
        kvita_log("account_http %s %s -> curl %d", method, url, (int)r);
        return -(int)r;
    }
    if (!b.d) { b.d = (char *)calloc(1, 1); }
    if (code < 200 || code >= 300) {
        kvita_log("account_http %s %s -> HTTP %ld: %.200s", method, url, code, b.d ? b.d : "");
    }
    if (out) *out = b.d; else free(b.d);
    if (out_sz) *out_sz = b.n;
    return (code >= 200 && code < 300) ? 0 : -(int)code;
}

int account_http(const char *method, const char *url, const char *json_body,
                 char **out, size_t *out_sz, long *out_code) {
    char tok[512];
    if (!g_mx_ok) return -1000;
    LOCK();
    snprintf(tok, sizeof(tok), "%s", g_token);
    UNLOCK();
    if (!tok[0]) return -401;
    return http_with_token(tok, method, url, json_body, out, out_sz, out_code);
}

// Igual que account_http pero sin sesion (endpoints publicos, p. ej. VODs sin cuenta)
int account_http_public(const char *method, const char *url, const char *json_body,
                        char **out, size_t *out_sz, long *out_code) {
    return http_with_token(NULL, method, url, json_body, out, out_sz, out_code);
}

// ---------------------------------------------------------------------------
// Vincular: normalizar + verificar con /api/v1/user
// ---------------------------------------------------------------------------
static int hexv(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int normalize_token(const char *raw, char *out, int cap) {
    if (!raw) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", raw);

    // Si pegaron la linea de cookies entera, quedarse con session_token
    char *p = strstr(tmp, "session_token=");
    if (p) p += strlen("session_token=");
    else p = tmp;

    // recortar espacios / comillas al principio
    while (*p && (isspace((unsigned char)*p) || *p == '"' || *p == '\'')) p++;

    int o = 0;
    for (; *p && o < cap - 1; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == ';' || ch == '"' || ch == '\'' || isspace(ch)) break;
        if (ch == '%' && hexv(p[1]) >= 0 && hexv(p[2]) >= 0) {
            out[o++] = (char)(hexv(p[1]) * 16 + hexv(p[2]));
            p += 2;
            continue;
        }
        if (ch < 0x21 || ch > 0x7E) return -1;
        out[o++] = (char)ch;
    }
    out[o] = 0;
    if (o < 16) return -1;
    if (!strchr(out, '|')) {
        kvita_log("account: el token no tiene '|' (se intenta igual)");
    }
    return 0;
}

// Foto de perfil: Kick la manda con distintos nombres segun la version de la API
static void take_pic(MJsonVal *root) {
    static const char *keys[] = { "profile_pic", "profilepic", "profile_picture", "avatar" };
    const char *pc = NULL;
    for (int i = 0; i < 4 && !pc; i++) pc = mjson_object_get_str(root, keys[i]);
    LOCK();
    snprintf(g_pic, sizeof(g_pic), "%s", pc ? pc : "");
    UNLOCK();
}

static volatile int g_refresh_only = 0;

static int verify_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int refresh_only = g_refresh_only;
    g_refresh_only = 0;
    char tok[512];
    LOCK();
    snprintf(tok, sizeof(tok), "%s", g_token);
    UNLOCK();

    char *body = NULL;
    long code = 0;
    int r = http_with_token(tok, "GET", "https://kick.com/api/v1/user", NULL, &body, NULL, &code);
    g_last_http = (int)code;

    if (r == 0 && body) {
        MJsonVal *root = mjson_parse(body);
        const char *u = (root && mjson_is_object(root)) ? mjson_object_get_str(root, "username") : NULL;
        if (u && u[0]) {
            LOCK();
            snprintf(g_user, sizeof(g_user), "%s", u);
            UNLOCK();
            take_pic(root);
            g_state = ACC_LINKED;
            kvita_log("account: vinculada como %s", u);
        } else if (refresh_only) {
            // conservar lo que habia
        } else {
            g_state = ACC_UNVERIFIED;
            kvita_log("account: respuesta sin username (se guarda sin verificar)");
        }
        if (root) mjson_free(root);
        save_account();
    } else if (refresh_only) {
        // Al arrancar: si Kick no responde (o Cloudflare), dejar la cuenta como estaba
        if (code == 401) {
            // /api/v1/user es fiable: 401 = el token ya no vale (cerraste sesion en kick.com)
            kvita_log("account: Kick dice que la sesion ya no vale (401); vuelve a vincular");
            g_state = ACC_INVALID;
        }
    } else if (code == 401) {
        g_state = ACC_INVALID;
        LOCK();
        memset(g_token, 0, sizeof(g_token));
        UNLOCK();
        kvita_log("account: token rechazado (401)");
    } else {
        // 403 de Cloudflare, red, etc.: guardarlo y probar igual con drops/chat
        g_state = ACC_UNVERIFIED;
        save_account();
        kvita_log("account: no se pudo verificar (r=%d http=%ld); guardado sin verificar", r, code);
    }
    free(body);
    return sceKernelExitDeleteThread(0);
}

void account_refresh_profile(void) {
    if (!account_is_linked() || g_state == ACC_VERIFYING) return;
    g_refresh_only = 1;
    SceUID th = sceKernelCreateThread("KVitaAccRefresh", verify_thread, 0x68, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else g_refresh_only = 0;
}

int account_submit_token(const char *raw) {
    if (!g_mx_ok) account_init();
    char tok[512];
    if (normalize_token(raw, tok, sizeof(tok)) != 0) {
        if (!account_is_linked()) g_state = ACC_BAD_FORMAT;
        kvita_log("account: formato de token invalido");
        return -1;
    }
    if (g_state == ACC_VERIFYING) return 0;
    LOCK();
    snprintf(g_token, sizeof(g_token), "%s", tok);
    g_user[0] = 0;
    g_pic[0] = 0;
    UNLOCK();
    g_state = ACC_VERIFYING;
    g_last_http = 0;

    g_verify_thid = sceKernelCreateThread("KVitaAccVerify", verify_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (g_verify_thid >= 0) sceKernelStartThread(g_verify_thid, 0, NULL);
    else { g_state = ACC_UNVERIFIED; save_account(); }
    return 0;
}

// ---------------------------------------------------------------------------
// Chat: enviar mensaje
// ---------------------------------------------------------------------------
void account_json_escape(const char *src, char *dst, int cap) {
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && o < cap - 7; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = (char)c; }
        else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c == '\r') { }
        else if (c == '\t') { dst[o++] = ' '; }
        else if (c < 0x20) { o += snprintf(dst + o, cap - o, "\\u%04x", c); }
        else dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static char g_cs_slug[64];
static char g_cs_text[600];
static volatile int g_cs_busy = 0;
static volatile int g_cs_result = 0;
static char g_cs_cached_slug[64];
static long long g_cs_chatroom = 0;

static int chat_send_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int res;
    if (strcmp(g_cs_cached_slug, g_cs_slug) != 0 || g_cs_chatroom <= 0) {
        long long cid = 0, room = 0, live = 0;
        if (kick_fetch_live_ids(g_cs_slug, &cid, &room, &live) == 0 && room > 0) {
            g_cs_chatroom = room;
            snprintf(g_cs_cached_slug, sizeof(g_cs_cached_slug), "%s", g_cs_slug);
        } else {
            g_cs_chatroom = 0;
        }
    }
    if (g_cs_chatroom <= 0) {
        res = -2002;
    } else {
        char url[160];
        snprintf(url, sizeof(url), "https://kick.com/api/v2/messages/send/%lld", g_cs_chatroom);
        char esc[1400];
        account_json_escape(g_cs_text, esc, sizeof(esc));
        char body[1500];
        snprintf(body, sizeof(body), "{\"content\":\"%s\",\"type\":\"message\"}", esc);
        long code = 0;
        char *resp = NULL;
        int r = account_http("POST", url, body, &resp, NULL, &code);
        res = (r == 0) ? 1 : r;
        // Motivo que da Kick ("FOLLOWERS_ONLY_ERROR"...) -> codigo propio para un aviso claro
        if (r != 0 && resp) {
            if (strstr(resp, "FOLLOWERS_ONLY"))        res = CHAT_SEND_FOLLOWERS_ONLY;
            else if (strstr(resp, "SUBSCRIBERS_ONLY")) res = CHAT_SEND_SUBS_ONLY;
            else if (strstr(resp, "SLOW_MODE"))        res = CHAT_SEND_SLOW_MODE;
            else if (strstr(resp, "BANNED") || strstr(resp, "TIMEOUT") || strstr(resp, "TIMED_OUT")) res = CHAT_SEND_BANNED;
            else if (strstr(resp, "EMOTES_ONLY"))      res = CHAT_SEND_EMOTES_ONLY;
        }
        free(resp);
        kvita_log("chat send -> %d (http %ld)", res, code);
    }
    g_cs_result = res;
    g_cs_busy = 0;
    return sceKernelExitDeleteThread(0);
}

void account_chat_send(const char *slug, const char *text) {
    if (g_cs_busy || !slug || !text || !text[0]) return;
    snprintf(g_cs_slug, sizeof(g_cs_slug), "%s", slug);
    snprintf(g_cs_text, sizeof(g_cs_text), "%s", text);
    g_cs_result = 0;
    g_cs_busy = 1;
    SceUID th = sceKernelCreateThread("KVitaChatSend", chat_send_thread, 0x60, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_cs_busy = 0; g_cs_result = -1000; }
}

int account_chat_poll(void) {
    if (g_cs_busy) return 0;
    int r = g_cs_result;
    g_cs_result = 0;
    return r;
}

int account_chat_busy(void) { return g_cs_busy; }
