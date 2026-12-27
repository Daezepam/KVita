#include "emotes.h"
#include "account.h"
#include "logger.h"
#include "mini_json.h"

#include <psp2/kernel/threadmgr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static KEmote g_em[EMO_GROUPS][EMO_GROUP_MAX];
static volatile int g_n[EMO_GROUPS];
static volatile int g_busy = 0;
static char g_slug[64];       // canal cuyos emotes estan cargados
static char g_req[64];        // canal pedido

static void load_group(int gi, MJsonVal *arr) {
    int n = 0;
    size_t cnt = mjson_array_size(arr);
    for (size_t i = 0; i < cnt && n < EMO_GROUP_MAX; i++) {
        MJsonVal *e = mjson_array_get(arr, i);
        if (!mjson_is_object(e)) continue;
        long long id = mjson_object_get_int(e, "id", 0);
        const char *nm = mjson_object_get_str(e, "name");
        if (id <= 0 || !nm || !nm[0] || strlen(nm) >= sizeof(g_em[0][0].name)) continue;
        g_em[gi][n].id = (int)id;
        snprintf(g_em[gi][n].name, sizeof(g_em[gi][n].name), "%s", nm);
        g_em[gi][n].sub_only = (unsigned char)mjson_object_get_bool(e, "subscribers_only", 0);
        n++;
    }
    g_n[gi] = n;
}

static int fetch_thread(SceSize a, void *b) {
    (void)a; (void)b;
    char url[160];
    snprintf(url, sizeof(url), "https://kick.com/emotes/%s", g_req);
    char *body = NULL;
    long code = 0;
    int r = account_http_public("GET", url, NULL, &body, NULL, &code);
    for (int g = 0; g < EMO_GROUPS; g++) g_n[g] = 0;
    if (r == 0 && body) {
        MJsonVal *root = mjson_parse(body);
        if (mjson_is_array(root)) {
            size_t cnt = mjson_array_size(root);
            for (size_t i = 0; i < cnt; i++) {
                MJsonVal *grp = mjson_array_get(root, i);
                if (!mjson_is_object(grp)) continue;
                MJsonVal *arr = mjson_object_get(grp, "emotes");
                if (!mjson_is_array(arr)) continue;
                const char *sid = mjson_object_get_str(grp, "id");     // "Global" / "Emoji"
                const char *slug = mjson_object_get_str(grp, "slug");  // grupo del canal
                if (sid && !strcmp(sid, "Global")) load_group(1, arr);
                else if (sid && !strcmp(sid, "Emoji")) load_group(2, arr);
                else if (slug && !strcmp(slug, g_req)) load_group(0, arr);
            }
        }
        if (root) mjson_free(root);
        snprintf(g_slug, sizeof(g_slug), "%s", g_req);
    }
    free(body);
    kvita_log("emotes %s: canal %d, global %d, emoji %d (http %ld)", g_req, g_n[0], g_n[1], g_n[2], code);
    g_busy = 0;
    return sceKernelExitDeleteThread(0);
}

void emotes_fetch(const char *slug) {
    if (g_busy || !slug || !slug[0]) return;
    if (!strcmp(slug, g_slug) && (g_n[0] || g_n[1])) return;
    snprintf(g_req, sizeof(g_req), "%s", slug);
    g_busy = 1;
    SceUID th = sceKernelCreateThread("KVitaEmotes", fetch_thread, 0x64, 128 * 1024, 0, 0, NULL);
    if (th >= 0) sceKernelStartThread(th, 0, NULL);
    else g_busy = 0;
}

int emotes_busy(void) { return g_busy; }

const KEmote *emotes_group(int g, int *n) {
    if (g < 0 || g >= EMO_GROUPS || g_busy) { if (n) *n = 0; return NULL; }
    if (n) *n = g_n[g];
    return g_em[g];
}

static const KEmote *find_name(const char *w, int len) {
    if (g_busy) return NULL;
    for (int g = 0; g < EMO_GROUPS; g++)
        for (int i = 0; i < g_n[g]; i++)
            if ((int)strlen(g_em[g][i].name) == len && !strncmp(g_em[g][i].name, w, (size_t)len))
                return &g_em[g][i];
    return NULL;
}

void emotes_replace_names(const char *in, char *out, int cap) {
    int o = 0;
    const char *p = in;
    while (*p && o < cap - 1) {
        if (*p == ' ') { out[o++] = *p++; continue; }
        const char *w = p;
        while (*p && *p != ' ') p++;
        int len = (int)(p - w);
        const KEmote *e = (len > 1 && strncmp(w, "[emote:", 7) != 0) ? find_name(w, len) : NULL;
        if (e) {
            char tok[80];
            int tl = snprintf(tok, sizeof(tok), "[emote:%d:%s]", e->id, e->name);
            if (o + tl >= cap) break;
            memcpy(out + o, tok, (size_t)tl);
            o += tl;
        } else {
            int c = len < cap - 1 - o ? len : cap - 1 - o;
            memcpy(out + o, w, (size_t)c);
            o += c;
        }
    }
    out[o] = 0;
}
