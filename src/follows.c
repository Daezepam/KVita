#include "follows.h"
#include "account.h"
#include "logger.h"
#include "mini_json.h"

#include <psp2/kernel/threadmgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ChannelInfo g_list[FOLLOWS_MAX];
static volatile int g_n = 0;
static volatile int g_busy = 0;
static volatile int g_done = 0;
static volatile int g_err = 0;

static const char *first_str(MJsonVal *o, const char *const *keys, int nk) {
    for (int i = 0; i < nk; i++) {
        const char *v = mjson_object_get_str(o, keys[i]);
        if (v && v[0]) return v;
    }
    return NULL;
}

// Lee una pagina. Devuelve el cursor siguiente (>0) o 0 si no hay mas, <0 si fallo.
static long long fetch_page(long long cursor) {
    char url[160];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/followed?cursor=%lld", cursor);
    char *body = NULL;
    long code = 0;
    int r = account_http("GET", url, NULL, &body, NULL, &code);
    if (r != 0) { free(body); return r < 0 ? r : -1; }
    if (cursor == 0) kvita_log("follows: %.240s", body ? body : "");

    long long next = 0;
    MJsonVal *root = body ? mjson_parse(body) : NULL;
    MJsonVal *arr = NULL;
    if (root && mjson_is_array(root)) arr = root;
    else if (root && mjson_is_object(root)) {
        arr = mjson_object_get(root, "channels");
        if (!arr) arr = mjson_object_get(root, "data");
        next = mjson_object_get_int(root, "nextCursor", 0);
        if (!next) next = mjson_object_get_int(root, "next_cursor", 0);
    }
    if (!mjson_is_array(arr)) {
        if (root) mjson_free(root);
        free(body);
        return -2002;
    }
    static const char *k_slug[] = { "channel_slug", "slug" };
    static const char *k_user[] = { "user_username", "username" };
    static const char *k_pic[]  = { "profile_picture", "profile_pic", "profilepic" };
    size_t n = mjson_array_size(arr);
    for (size_t i = 0; i < n && g_n < FOLLOWS_MAX; i++) {
        MJsonVal *o = mjson_array_get(arr, i);
        if (!mjson_is_object(o)) continue;
        MJsonVal *ch = mjson_object_get(o, "channel");          // por si viene anidado
        MJsonVal *src = mjson_is_object(ch) ? ch : o;
        const char *slug = first_str(src, k_slug, 2);
        if (!slug) continue;
        ChannelInfo *c = &g_list[g_n++];
        memset(c, 0, sizeof(*c));
        snprintf(c->slug, sizeof(c->slug), "%s", slug);
        const char *u = first_str(src, k_user, 2);
        MJsonVal *usr = mjson_object_get(src, "user");
        if (!u && mjson_is_object(usr)) u = mjson_object_get_str(usr, "username");
        snprintf(c->username, sizeof(c->username), "%s", u ? u : slug);
        const char *pic = first_str(src, k_pic, 3);
        if (!pic && mjson_is_object(usr)) pic = first_str(usr, k_pic, 3);
        if (pic) snprintf(c->avatar_url, sizeof(c->avatar_url), "%s", pic);
        c->is_live = mjson_object_get_bool(src, "is_live", 0);
    }
    if (root) mjson_free(root);
    free(body);
    return next;
}

static int follows_thread(SceSize a, void *b) {
    (void)a; (void)b;
    long long cur = 0;
    int pages = 0, err = 0;
    do {
        long long nx = fetch_page(cur);
        if (nx < 0) { err = (int)nx; break; }
        if (nx == cur) break;
        cur = nx;
    } while (cur > 0 && ++pages < 6 && g_n < FOLLOWS_MAX);
    g_err = (g_n == 0 && err) ? err : 0;
    kvita_log("follows: %d canales (err %d)", g_n, err);
    g_done = 1;
    g_busy = 0;
    return sceKernelExitDeleteThread(0);
}

void follows_fetch(void) {
    if (g_busy) return;
    g_busy = 1;
    g_done = 0;
    g_n = 0;
    g_err = 0;
    SceUID th = sceKernelCreateThread("KVitaFollows", follows_thread, 0x64, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else { g_busy = 0; g_done = 1; g_err = -1000; }
}

int follows_busy(void) { return g_busy; }

int follows_poll(ChannelInfo *out, int max, int *done) {
    *done = 0;
    if (g_busy || !g_done) return 0;
    g_done = 0;
    *done = 1;
    if (g_err) return g_err;
    int n = g_n < max ? g_n : max;
    memcpy(out, g_list, sizeof(ChannelInfo) * n);
    return n;
}
