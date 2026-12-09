#include "kick_api.h"
#include "logger.h"
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/sysmodule.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>

#include <curl/curl.h>
#include "mini_json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_net_initialized = 0;
static SceUID g_net_memid = -1;

struct DynamicBuffer {
    uint8_t *data;
    size_t size;
    size_t capacity;
};

static size_t dynamic_write_cb(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t total = size * nmemb;
    struct DynamicBuffer *mem = (struct DynamicBuffer *)userp;

    if (mem->size + total + 1 > mem->capacity) {
        size_t new_cap = (mem->capacity == 0) ? (64 * 1024) : (mem->capacity * 2);
        while (new_cap < mem->size + total + 1) {
            new_cap *= 2;
        }
        uint8_t *new_data = (uint8_t *)realloc(mem->data, new_cap);
        if (!new_data) return 0; // Out of memory
        mem->data = new_data;
        mem->capacity = new_cap;
    }

    memcpy(&(mem->data[mem->size]), contents, total);
    mem->size += total;
    mem->data[mem->size] = 0; // Null-terminate para seguridad
    return total;
}

int kick_net_init(void) {
    if (g_net_initialized) return 0;

    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);

    SceNetInitParam net_param;
    net_param.size = 2 * 1024 * 1024;
    net_param.flags = 0;

    g_net_memid = sceKernelAllocMemBlock("KickNetMem", 0x0C20D060, net_param.size, NULL);
    if (g_net_memid < 0) {
        return g_net_memid;
    }
    sceKernelGetMemBlockBase(g_net_memid, &net_param.memory);

    int res = sceNetInit(&net_param);
    if (res < 0) return res;

    res = sceNetCtlInit();
    if (res < 0) return res;

    curl_global_init(CURL_GLOBAL_ALL);

    g_net_initialized = 1;
    return 0;
}

void kick_net_term(void) {
    if (!g_net_initialized) return;

    curl_global_cleanup();

    sceNetCtlTerm();
    sceNetTerm();

    if (g_net_memid >= 0) {
        sceKernelFreeMemBlock(g_net_memid);
        g_net_memid = -1;
    }

    sceSysmoduleUnloadModule(SCE_SYSMODULE_NET);

    g_net_initialized = 0;
}

int kick_curl_fetch_url(const char *url, void **out_buf, size_t *out_size) {
    if (!g_net_initialized) {
        int r = kick_net_init();
        if (r < 0) return r;
    }

    if (!url || !out_buf) return -1;
    *out_buf = NULL;
    if (out_size) *out_size = 0;

    CURL *curl = curl_easy_init();
    if (!curl) return -100;

    struct DynamicBuffer buf;
    buf.data = (uint8_t *)malloc(64 * 1024);
    if (!buf.data) {
        curl_easy_cleanup(curl);
        return -101;
    }
    buf.data[0] = 0;
    buf.size = 0;
    buf.capacity = 64 * 1024;

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
    headers = curl_slist_append(headers, "Accept: */*");

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, dynamic_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&buf);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        if (buf.data) free(buf.data);
        return -(int)res;
    }

    if (http_code != 200) {
        if (buf.data) free(buf.data);
        return -(int)http_code;
    }

    *out_buf = buf.data;
    if (out_size) *out_size = buf.size;
    return 0;
}

// Extrae playback_url de respuesta JSON sin truncar tokens largos
static int extract_playback_url(const char *json, char *out_url, int max_len) {
    const char *key = "\"playback_url\":\"";
    char *pos = strstr(json, key);
    if (!pos) {
        key = "\"playback_url\": \"";
        pos = strstr(json, key);
    }
    if (!pos) return -1; // No hay stream activo o livestream es null

    pos += strlen(key);
    char *end = strchr(pos, '\"');
    if (!end) return -2;

    int len = end - pos;
    if (len >= max_len) len = max_len - 1;

    int dest_idx = 0;
    for (int i = 0; i < len; i++) {
        if (pos[i] == '\\' && pos[i + 1] == '/') {
            out_url[dest_idx++] = '/';
            i++;
        } else {
            out_url[dest_idx++] = pos[i];
        }
    }
    out_url[dest_idx] = '\0';
    return 0;
}

int kick_get_stream_url(const char *channel_slug, char *out_url, int max_len) {
    char url[256];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s/livestream", channel_slug);

    void *data = NULL;
    size_t size = 0;
    int ret = kick_curl_fetch_url(url, &data, &size);
    if (ret != 0) return ret;

    int parse_res = extract_playback_url((const char *)data, out_url, max_len);
    free(data);
    return parse_res;
}

// ---------------------------------------------------------------------------
// Sesion HTTP reutilizable (keep-alive) con cancelacion
// ---------------------------------------------------------------------------
struct KickHttp {
    CURL *curl;
    struct curl_slist *headers;
    volatile int *abort_flag;
};

static int kick_http_xferinfo_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                                 curl_off_t ultotal, curl_off_t ulnow) {
    (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    KickHttp *h = (KickHttp *)clientp;
    return (h && h->abort_flag && *h->abort_flag) ? 1 : 0;
}

KickHttp *kick_http_new(volatile int *abort_flag) {
    if (!g_net_initialized) {
        if (kick_net_init() < 0) return NULL;
    }
    KickHttp *h = (KickHttp *)calloc(1, sizeof(KickHttp));
    if (!h) return NULL;

    h->curl = curl_easy_init();
    if (!h->curl) {
        free(h);
        return NULL;
    }
    h->abort_flag = abort_flag;
    h->headers = curl_slist_append(NULL, "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
    h->headers = curl_slist_append(h->headers, "Accept: */*");

    curl_easy_setopt(h->curl, CURLOPT_HTTPHEADER, h->headers);
    curl_easy_setopt(h->curl, CURLOPT_WRITEFUNCTION, dynamic_write_cb);
    curl_easy_setopt(h->curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(h->curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(h->curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h->curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(h->curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(h->curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(h->curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h->curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h->curl, CURLOPT_XFERINFOFUNCTION, kick_http_xferinfo_cb);
    curl_easy_setopt(h->curl, CURLOPT_XFERINFODATA, (void *)h);
    return h;
}

void kick_http_free(KickHttp *h) {
    if (!h) return;
    if (h->curl) curl_easy_cleanup(h->curl);
    if (h->headers) curl_slist_free_all(h->headers);
    free(h);
}

int kick_http_get(KickHttp *h, const char *url, void **out_buf, size_t *out_size, long *out_http_code) {
    if (out_http_code) *out_http_code = 0;
    if (!h || !h->curl || !url || !out_buf) return KICK_ERR_INIT;
    *out_buf = NULL;
    if (out_size) *out_size = 0;

    struct DynamicBuffer buf;
    buf.data = (uint8_t *)malloc(64 * 1024);
    if (!buf.data) return KICK_ERR_INIT;
    buf.data[0] = 0;
    buf.size = 0;
    buf.capacity = 64 * 1024;

    curl_easy_setopt(h->curl, CURLOPT_URL, url);
    curl_easy_setopt(h->curl, CURLOPT_WRITEDATA, (void *)&buf);

    CURLcode res = curl_easy_perform(h->curl);
    long http_code = 0;
    curl_easy_getinfo(h->curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (out_http_code) *out_http_code = http_code;

    if (res != CURLE_OK) {
        free(buf.data);
        return -(int)res;
    }
    if (http_code != 200) {
        free(buf.data);
        return -(int)http_code;
    }

    *out_buf = buf.data;
    if (out_size) *out_size = buf.size;
    return 0;
}

int kick_get_stream_url_ex(KickHttp *h, const char *channel_slug, char *out_url, int max_len) {
    if (!channel_slug || !channel_slug[0] || !out_url || max_len <= 0) return KICK_ERR_PARSE;

    char url[256];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s/livestream", channel_slug);

    void *data = NULL;
    size_t size = 0;
    int ret = kick_http_get(h, url, &data, &size, NULL);
    if (ret != 0) return ret;

    int parse_res = extract_playback_url((const char *)data, out_url, max_len);
    free(data);
    if (parse_res == -1) return KICK_ERR_NO_PLAYBACK;
    if (parse_res < 0)   return KICK_ERR_PARSE;
    return 0;
}

static void url_encode_str(const char *src, char *dst, size_t max_len) {
    static const char hex[] = "0123456789ABCDEF";
    size_t di = 0;
    for (size_t i = 0; src[i] != '\0' && di + 4 < max_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[di++] = (char)c;
        } else if (c == ' ') {
            dst[di++] = '%';
            dst[di++] = '2';
            dst[di++] = '0';
        } else {
            dst[di++] = '%';
            dst[di++] = hex[(c >> 4) & 0xF];
            dst[di++] = hex[c & 0xF];
        }
    }
    dst[di] = '\0';
}

static void parse_channel_v2_json(MJsonVal *root, const char *fallback_slug, ChannelInfo *out_info) {
    memset(out_info, 0, sizeof(*out_info));

    const char *slug = mjson_object_get_str(root, "slug");
    snprintf(out_info->slug, sizeof(out_info->slug), "%s",
             (slug && slug[0]) ? slug : fallback_slug);

    MJsonVal *user = mjson_object_get(root, "user");
    const char *uname = user ? mjson_object_get_str(user, "username") : NULL;
    snprintf(out_info->username, sizeof(out_info->username), "%s",
             (uname && uname[0]) ? uname : out_info->slug);

    if (user) {
        const char *pp = mjson_object_get_str(user, "profile_pic");
        if (!pp) pp = mjson_object_get_str(user, "profilePic");
        if (pp && pp[0]) {
            snprintf(out_info->avatar_url, sizeof(out_info->avatar_url), "%s", pp);
        }
    }

    out_info->channel_id = mjson_object_get_int(root, "id", 0);

    MJsonVal *ls = mjson_object_get(root, "livestream");
    if (mjson_is_object(ls)) {
        out_info->is_live = mjson_object_get_bool(ls, "is_live", 0);

        MJsonVal *th = mjson_object_get(ls, "thumbnail");
        const char *tu = mjson_is_object(th) ? mjson_object_get_str(th, "url") : NULL;
        if (!tu) tu = mjson_object_get_str(ls, "thumbnail_url");
        if (tu && tu[0]) snprintf(out_info->thumb_url, sizeof(out_info->thumb_url), "%s", tu);

        const char *title = mjson_object_get_str(ls, "session_title");
        if (title && title[0]) {
            snprintf(out_info->stream_title, sizeof(out_info->stream_title), "%s", title);
        }

        out_info->viewer_count = (int)mjson_object_get_int(ls, "viewer_count", 0);
    } else {
        out_info->is_live = mjson_object_get_bool(root, "isLive", 0);
    }

    // Ultimo directo si esta offline y la API lo incluye
    if (!out_info->is_live) {
        MJsonVal *prev = mjson_object_get(root, "previous_livestreams");
        if (mjson_is_array(prev) && mjson_array_size(prev) > 0) {
            MJsonVal *first = mjson_array_get(prev, 0);
            const char *dt = mjson_is_object(first)
                ? mjson_object_get_str(first, "created_at")
                : NULL;
            if (dt && strlen(dt) >= 10) {
                snprintf(out_info->last_stream, sizeof(out_info->last_stream), "%.10s", dt);
            }
        }
    }

    out_info->info_loaded = 1;
}

int kick_fetch_channel_info(const char *slug, ChannelInfo *out_info) {
    if (!slug || !slug[0] || !out_info) return -1;

    char enc_slug[192];
    url_encode_str(slug, enc_slug, sizeof(enc_slug));

    char url[320];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s", enc_slug);

    void *data = NULL;
    size_t size = 0;
    int ret = kick_curl_fetch_url(url, &data, &size);
    if (ret != 0 || !data) {
        kvita_log("kick_fetch_channel_info(%s) error HTTP/cURL: %d", slug, ret);
        return ret < 0 ? ret : -1;
    }

    MJsonVal *root = mjson_parse((const char *)data);
    free(data);

    if (!root || !mjson_is_object(root)) {
        if (root) mjson_free(root);
        return -2;
    }

    parse_channel_v2_json(root, slug, out_info);
    mjson_free(root);
    return 0;
}

int kick_fetch_live_ids(const char *slug, long long *channel_id, long long *chatroom_id, long long *livestream_id) {
    if (channel_id) *channel_id = 0;
    if (chatroom_id) *chatroom_id = 0;
    if (livestream_id) *livestream_id = 0;
    if (!slug || !slug[0]) return -1;

    char enc_slug[192];
    url_encode_str(slug, enc_slug, sizeof(enc_slug));
    char url[320];
    snprintf(url, sizeof(url), "https://kick.com/api/v2/channels/%s", enc_slug);

    void *data = NULL;
    size_t size = 0;
    int ret = kick_curl_fetch_url(url, &data, &size);
    if (ret != 0 || !data) {
        kvita_log("kick_fetch_live_ids(%s) error: %d", slug, ret);
        return ret < 0 ? ret : -1;
    }
    MJsonVal *root = mjson_parse((const char *)data);
    free(data);
    if (!root || !mjson_is_object(root)) {
        if (root) mjson_free(root);
        return -2;
    }
    if (channel_id) *channel_id = mjson_object_get_int(root, "id", 0);
    MJsonVal *room = mjson_object_get(root, "chatroom");
    if (chatroom_id && mjson_is_object(room)) *chatroom_id = mjson_object_get_int(room, "id", 0);
    MJsonVal *ls = mjson_object_get(root, "livestream");
    if (livestream_id && mjson_is_object(ls)) *livestream_id = mjson_object_get_int(ls, "id", 0);
    mjson_free(root);
    kvita_log("live ids %s: canal=%lld chatroom=%lld directo=%lld", slug,
              channel_id ? *channel_id : 0, chatroom_id ? *chatroom_id : 0, livestream_id ? *livestream_id : 0);
    return 0;
}

int kick_search_channels(const char *query, ChannelInfo *out_results, int max_results) {
    if (!query || !query[0] || !out_results || max_results <= 0) return -1;

    char enc_q[256];
    url_encode_str(query, enc_q, sizeof(enc_q));

    char url[384];
    snprintf(url, sizeof(url), "https://kick.com/api/search?searched_word=%s", enc_q);

    void *data = NULL;
    size_t size = 0;
    int ret = kick_curl_fetch_url(url, &data, &size);

    int count = 0;
    if (ret == 0 && data) {
        MJsonVal *root = mjson_parse((const char *)data);
        free(data);

        if (root && mjson_is_object(root)) {
            MJsonVal *channels = mjson_object_get(root, "channels");
            if (mjson_is_array(channels)) {
                size_t n = mjson_array_size(channels);
                for (size_t i = 0; i < n && count < max_results; i++) {
                    MJsonVal *item = mjson_array_get(channels, i);
                    if (!mjson_is_object(item)) continue;

                    const char *slug = mjson_object_get_str(item, "slug");
                    if (!slug || !slug[0]) continue;

                    parse_channel_v2_json(item, slug, &out_results[count]);
                    count++;
                }
            }
            mjson_free(root);
        } else if (root) {
            mjson_free(root);
        }
    } else {
        if (data) free(data);
        kvita_log("kick_search_channels(%s) error: %d", query, ret);
    }

    // Enriquecer canales en vivo (max 5 primeros) con titulo y espectadores desde /api/v2/channels/
    int enriched = 0;
    for (int i = 0; i < count && enriched < 5; i++) {
        if (out_results[i].is_live && out_results[i].stream_title[0] == '\0') {
            ChannelInfo detailed;
            if (kick_fetch_channel_info(out_results[i].slug, &detailed) == 0) {
                out_results[i] = detailed;
            }
            enriched++;
        }
    }

    // Si la busqueda general no devolvio nada, intentar slug directo
    if (count == 0) {
        ChannelInfo exact;
        if (kick_fetch_channel_info(query, &exact) == 0) {
            out_results[0] = exact;
            count = 1;
        } else if (ret != 0) {
            return ret;
        }
    }

    kvita_log("Busqueda '%s' -> %d canales", query, count);
    return count;
}
