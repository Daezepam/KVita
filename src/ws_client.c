#include "ws_client.h"
#include "logger.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <curl/curl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHROME_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"
#define WS_BUF   (32 * 1024)

struct WsConn {
    CURL *c;
    volatile int *quit;
    unsigned char *in;
    size_t inlen;
    size_t skip;         // bytes restantes de una trama demasiado grande (se descarta)
    int open;            // upgrade hecho
};

static SceUInt64 now_us(void) { return sceKernelGetProcessTimeWide(); }

static int xfer_cb(void *p, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)a; (void)b; (void)c; (void)d;
    volatile int *quit = (volatile int *)p;
    return (quit && *quit) ? 1 : 0;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64_encode(const unsigned char *in, int n, char *out) {
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        unsigned v = in[i] << 16;
        if (i + 1 < n) v |= in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? B64[v & 63] : '=';
    }
    out[o] = 0;
}

static int send_raw(WsConn *w, const unsigned char *p, size_t n) {
    SceUInt64 t0 = now_us();
    while (n > 0) {
        size_t sent = 0;
        CURLcode r = curl_easy_send(w->c, p, n, &sent);
        if (r == CURLE_AGAIN) {
            if ((w->quit && *w->quit) || now_us() - t0 > 5000000ULL) return -1;
            sceKernelDelayThread(10 * 1000);
            continue;
        }
        if (r != CURLE_OK) return -(int)r;
        p += sent;
        n -= sent;
    }
    return 0;
}

// Trama de cliente (siempre enmascarada)
static int send_frame(WsConn *w, int opcode, const char *data, size_t len) {
    unsigned char hdr[14];
    int h = 0;
    hdr[h++] = (unsigned char)(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[h++] = (unsigned char)(0x80 | len);
    } else if (len < 65536) {
        hdr[h++] = 0x80 | 126;
        hdr[h++] = (unsigned char)(len >> 8);
        hdr[h++] = (unsigned char)(len & 0xFF);
    } else {
        return -1;
    }
    unsigned char mask[4];
    for (int i = 0; i < 4; i++) mask[i] = (unsigned char)(rand() & 0xFF);
    memcpy(hdr + h, mask, 4);
    h += 4;

    unsigned char *buf = (unsigned char *)malloc(h + len);
    if (!buf) return -1;
    memcpy(buf, hdr, h);
    for (size_t i = 0; i < len; i++) buf[h + i] = (unsigned char)data[i] ^ mask[i & 3];
    int r = send_raw(w, buf, h + len);
    free(buf);
    return r;
}

WsConn *ws_connect(const char *host, const char *path, volatile int *quit, int *err) {
    if (err) *err = 0;
    WsConn *w = (WsConn *)calloc(1, sizeof(WsConn));
    if (!w) return NULL;
    w->quit = quit;
    w->in = (unsigned char *)malloc(WS_BUF + 1);
    w->c = curl_easy_init();
    if (!w->in || !w->c) { if (err) *err = -1000; ws_close(w); return NULL; }

    char url[160];
    snprintf(url, sizeof(url), "https://%s/", host);
    curl_easy_setopt(w->c, CURLOPT_URL, url);
    curl_easy_setopt(w->c, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(w->c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(w->c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(w->c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(w->c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(w->c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(w->c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(w->c, CURLOPT_XFERINFOFUNCTION, xfer_cb);
    curl_easy_setopt(w->c, CURLOPT_XFERINFODATA, (void *)quit);

    CURLcode cr = curl_easy_perform(w->c);
    if (cr != CURLE_OK) {
        kvita_log("ws %s: conexion fallo (curl %d)", host, (int)cr);
        if (err) *err = -(int)cr;
        ws_close(w);
        return NULL;
    }

    unsigned char key_raw[16];
    char key[32];
    srand((unsigned)now_us());
    for (int i = 0; i < 16; i++) key_raw[i] = (unsigned char)(rand() & 0xFF);
    b64_encode(key_raw, 16, key);

    size_t cap = strlen(path) + 600;
    char *req = (char *)malloc(cap);
    if (!req) { if (err) *err = -1000; ws_close(w); return NULL; }
    int rl = snprintf(req, cap,
        "GET %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Origin: https://kick.com\r\n"
        "User-Agent: " CHROME_UA "\r\n"
        "Pragma: no-cache\r\n"
        "Cache-Control: no-cache\r\n"
        "\r\n", path, host, key);
    int r = send_raw(w, (const unsigned char *)req, (size_t)rl);
    free(req);
    if (r != 0) {
        kvita_log("ws %s: no se pudo mandar el upgrade (%d)", host, r);
        if (err) *err = r;
        ws_close(w);
        return NULL;
    }

    // Respuesta HTTP 101
    SceUInt64 t0 = now_us();
    char *hdr_end = NULL;
    while (!(quit && *quit) && now_us() - t0 < 8000000ULL) {
        size_t n = 0;
        cr = curl_easy_recv(w->c, w->in + w->inlen, WS_BUF - w->inlen, &n);
        if (cr == CURLE_AGAIN) { sceKernelDelayThread(20 * 1000); continue; }
        if (cr != CURLE_OK || n == 0) break;
        w->inlen += n;
        w->in[w->inlen] = 0;
        hdr_end = strstr((char *)w->in, "\r\n\r\n");
        if (hdr_end || w->inlen >= WS_BUF) break;
    }
    if (!hdr_end || strncmp((char *)w->in, "HTTP/1.1 101", 12) != 0) {
        kvita_log("ws %s: upgrade rechazado: %.160s", host, w->inlen ? (char *)w->in : "(sin respuesta)");
        if (err) *err = -101;
        ws_close(w);
        return NULL;
    }
    size_t used = (size_t)(hdr_end + 4 - (char *)w->in);
    memmove(w->in, w->in + used, w->inlen - used);
    w->inlen -= used;
    w->open = 1;
    return w;
}

int ws_send_text(WsConn *w, const char *txt) {
    if (!w) return -1;
    return send_frame(w, 0x1, txt, strlen(txt));
}

int ws_poll(WsConn *w, void (*cb)(const char *, size_t, void *), void *user) {
    if (!w) return -1;
    for (int rounds = 0; rounds < 8; rounds++) {
        size_t n = 0;
        CURLcode cr = curl_easy_recv(w->c, w->in + w->inlen, WS_BUF - w->inlen, &n);
        if (cr == CURLE_AGAIN) return 0;
        if (cr != CURLE_OK || n == 0) {
            kvita_log("ws: cerrado (curl %d, n=%u)", (int)cr, (unsigned)n);
            return -1;
        }
        if (w->skip) {
            size_t k = n < w->skip ? n : w->skip;
            memmove(w->in + w->inlen, w->in + w->inlen + k, n - k);
            n -= k;
            w->skip -= k;
        }
        w->inlen += n;

        while (w->inlen >= 2) {
            unsigned char *in = w->in;
            int op = in[0] & 0x0F;
            int masked = (in[1] & 0x80) != 0;
            size_t plen = in[1] & 0x7F;
            size_t h = 2;
            if (plen == 126) {
                if (w->inlen < 4) break;
                plen = ((size_t)in[2] << 8) | in[3];
                h = 4;
            } else if (plen == 127) {
                if (w->inlen < 10) break;
                plen = 0;
                for (int i = 6; i < 10; i++) plen = (plen << 8) | in[i];
                h = 10;
            }
            if (masked) h += 4;
            if (h + plen > WS_BUF) {              // no cabe: descartar
                w->skip = h + plen - w->inlen;
                w->inlen = 0;
                break;
            }
            if (w->inlen < h + plen) break;
            unsigned char *pl = in + h;
            if (masked) {
                unsigned char *mk = in + h - 4;
                for (size_t i = 0; i < plen; i++) pl[i] ^= mk[i & 3];
            }
            int closed = 0;
            if (op == 0x9) {
                send_frame(w, 0xA, (const char *)pl, plen);
            } else if (op == 0x8) {
                int cc = plen >= 2 ? ((pl[0] << 8) | pl[1]) : 0;
                kvita_log("ws: el servidor cerro la conexion (codigo %d: %.*s)", cc,
                          plen > 2 ? (int)(plen - 2 > 120 ? 120 : plen - 2) : 0, plen > 2 ? (const char *)pl + 2 : "");
                closed = 1;
            } else if (op == 0x1 && cb) {
                unsigned char save = pl[plen];
                pl[plen] = 0;                     // terminar en 0 para el JSON
                cb((const char *)pl, plen, user);
                pl[plen] = save;
            }
            memmove(w->in, w->in + h + plen, w->inlen - h - plen);
            w->inlen -= h + plen;
            if (closed) return -1;
        }
    }
    return 0;
}

void ws_close(WsConn *w) {
    if (!w) return;
    if (w->c) {
        if (w->open) send_frame(w, 0x8, "\x03\xE8", 2);
        curl_easy_cleanup(w->c);
    }
    free(w->in);
    free(w);
}
