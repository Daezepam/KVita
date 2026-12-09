#include "link_server.h"
#include "account.h"
#include "app_config.h"
#include "i18n.h"
#include "kick_api.h"
#include "logger.h"

#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile int g_quit = 0;
static volatile int g_running = 0;
static volatile int g_hits = 0;
static int    g_sock = -1;
static SceUID g_thid = -1;
static char   g_ip[20] = "";

// ---------------------------------------------------------------------------
// Pagina
// ---------------------------------------------------------------------------
static const char *PAGE_HEAD =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>KVita</title><style>"
    "body{background:#000;color:#fff;font-family:system-ui,Segoe UI,Arial,sans-serif;margin:0;padding:24px;max-width:640px}"
    "h1{color:#00ff2a;font-size:28px;letter-spacing:2px;margin:0 0 4px}"
    "p,li{color:#a8a8a8;line-height:1.5}b{color:#fff}code{color:#00ff2a}"
    "textarea{width:100%;box-sizing:border-box;height:90px;background:#141414;color:#fff;border:2px solid #404040;"
    "padding:10px;font-family:monospace;font-size:14px}textarea:focus{border-color:#00ff2a;outline:none}"
    "button{margin-top:12px;background:#00c800;color:#000;border:0;padding:12px 22px;font-weight:700;font-size:16px;cursor:pointer}"
    ".warn{border-left:3px solid #d6102f;padding-left:10px;font-size:13px}"
    "</style></head><body><h1>KVITA</h1>";

static void page_form(char *out, int cap) {
    int es = (i18n_get_lang() == LANG_ESP || i18n_get_lang() == LANG_POR);
    if (es) {
        snprintf(out, cap, "%s"
            "<p>Vincula tu cuenta de Kick con tu PS Vita para drops y escribir en el chat.</p>"
            "<ol><li>En este PC abre <b>kick.com</b> e inicia sesion.</li>"
            "<li>Pulsa <b>F12</b> &rarr; pestana <b>Aplicacion</b> (Application) &rarr; <b>Cookies</b> &rarr; <b>https://kick.com</b>.</li>"
            "<li>Copia el <b>valor</b> de <code>session_token</code> y pegalo aqui.</li></ol>"
            "<form method=\"POST\" action=\"/link\"><textarea name=\"t\" placeholder=\"123456%%7Cxxxxxxxx...\" autofocus></textarea>"
            "<br><button type=\"submit\">VINCULAR</button></form>"
            "<p class=\"warn\">Ese valor es tu sesion de Kick: no lo compartas. Se guarda solo en tu Vita "
            "(ux0:data/kickvita/account.json). Si cierras sesion en kick.com deja de valer.</p></body></html>", PAGE_HEAD);
    } else {
        snprintf(out, cap, "%s"
            "<p>Link your Kick account to your PS Vita for drops and chatting.</p>"
            "<ol><li>On this PC open <b>kick.com</b> and log in.</li>"
            "<li>Press <b>F12</b> &rarr; <b>Application</b> tab &rarr; <b>Cookies</b> &rarr; <b>https://kick.com</b>.</li>"
            "<li>Copy the <b>value</b> of <code>session_token</code> and paste it here.</li></ol>"
            "<form method=\"POST\" action=\"/link\"><textarea name=\"t\" placeholder=\"123456%%7Cxxxxxxxx...\" autofocus></textarea>"
            "<br><button type=\"submit\">LINK</button></form>"
            "<p class=\"warn\">That value is your Kick session: don't share it. It is only stored on your Vita "
            "(ux0:data/kickvita/account.json). Logging out on kick.com invalidates it.</p></body></html>", PAGE_HEAD);
    }
}

static void page_result(char *out, int cap, int ok) {
    int es = (i18n_get_lang() == LANG_ESP || i18n_get_lang() == LANG_POR);
    const char *msg = ok
        ? (es ? "<p><b>Recibido.</b> Mira la pantalla de tu PS Vita para ver si quedo vinculada.</p>"
              : "<p><b>Received.</b> Check your PS Vita screen to see if it linked.</p>")
        : (es ? "<p><b>Eso no parece un session_token.</b> Copia solo el valor de la cookie.</p><p><a style=\"color:#00ff2a\" href=\"/\">Volver</a></p>"
              : "<p><b>That doesn't look like a session_token.</b> Copy only the cookie value.</p><p><a style=\"color:#00ff2a\" href=\"/\">Back</a></p>");
    snprintf(out, cap, "%s%s</body></html>", PAGE_HEAD, msg);
}

// ---------------------------------------------------------------------------
// HTTP minimo
// ---------------------------------------------------------------------------
static void send_all(int s, const char *p, int n) {
    while (n > 0) {
        int r = sceNetSend(s, p, n, 0);
        if (r <= 0) return;
        p += r;
        n -= r;
    }
}

static void respond(int s, int code, const char *ctype, const char *body) {
    char hdr[256];
    int bl = (int)strlen(body);
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, code == 200 ? "OK" : (code == 404 ? "Not Found" : "Bad Request"), ctype, bl);
    send_all(s, hdr, hl);
    send_all(s, body, bl);
}

static int hexv(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// application/x-www-form-urlencoded: busca "t=" y decodifica (+ -> espacio, %XX)
static void form_value(const char *body, const char *key, char *out, int cap) {
    out[0] = 0;
    size_t kl = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            p += kl + 1;
            int o = 0;
            while (*p && *p != '&' && o < cap - 1) {
                if (*p == '+') { out[o++] = ' '; p++; }
                else if (*p == '%' && hexv(p[1]) >= 0 && hexv(p[2]) >= 0) {
                    out[o++] = (char)(hexv(p[1]) * 16 + hexv(p[2]));
                    p += 3;
                } else out[o++] = *p++;
            }
            out[o] = 0;
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

static void handle_client(int c) {
    static char req[8192];
    int len = 0;
    char *hdr_end = NULL;
    int content_len = 0;

    while (len < (int)sizeof(req) - 1) {
        int r = sceNetRecv(c, req + len, sizeof(req) - 1 - len, 0);
        if (r <= 0) break;
        len += r;
        req[len] = 0;
        if (!hdr_end) {
            hdr_end = strstr(req, "\r\n\r\n");
            if (hdr_end) {
                char *cl = strstr(req, "Content-Length:");
                if (!cl) cl = strstr(req, "content-length:");
                if (cl && cl < hdr_end) content_len = atoi(cl + 15);
            }
        }
        if (hdr_end && (int)(req + len - (hdr_end + 4)) >= content_len) break;
    }
    if (!hdr_end) return;

    static char page[4096];
    if (strncmp(req, "GET / ", 6) == 0 || strncmp(req, "GET /?", 6) == 0) {
        page_form(page, sizeof(page));
        respond(c, 200, "text/html; charset=utf-8", page);
    } else if (strncmp(req, "POST /link", 10) == 0) {
        char tok[700];
        form_value(hdr_end + 4, "t", tok, sizeof(tok));
        int ok = (account_submit_token(tok) == 0);
        if (ok) g_hits++;
        kvita_log("link: token recibido (%s)", ok ? "formato ok" : "formato invalido");
        page_result(page, sizeof(page), ok);
        respond(c, ok ? 200 : 400, "text/html; charset=utf-8", page);
    } else if (strncmp(req, "GET /favicon", 12) == 0) {
        respond(c, 404, "text/plain", "");
    } else {
        respond(c, 404, "text/plain", "404");
    }
}

static int server_thread(SceSize a, void *b) {
    (void)a; (void)b;
    while (!g_quit) {
        SceNetSockaddrIn ca;
        unsigned int cl = sizeof(ca);
        int c = sceNetAccept(g_sock, (SceNetSockaddr *)&ca, &cl);
        if (c < 0) {
            if (g_quit) break;
            sceKernelDelayThread(100 * 1000);
            continue;
        }
#ifdef SCE_NET_SO_RCVTIMEO
        int tmo = 4 * 1000 * 1000;
        sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &tmo, sizeof(tmo));
#endif
        handle_client(c);
        sceNetSocketClose(c);
    }
    g_running = 0;
    return 0;
}

int link_server_start(void) {
    if (g_running) return 0;
    if (kick_net_init() < 0) return -1;

    SceNetCtlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0 || !info.ip_address[0]) {
        g_ip[0] = 0;
        kvita_log("link: sin IP (Wi-Fi apagado?)");
        return -2;
    }
    snprintf(g_ip, sizeof(g_ip), "%s", info.ip_address);

    g_sock = sceNetSocket("kvita_link", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
    if (g_sock < 0) { kvita_log("link: socket 0x%08X", g_sock); return -3; }

    int one = 1;
    sceNetSetsockopt(g_sock, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &one, sizeof(one));

    SceNetSockaddrIn addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = SCE_NET_AF_INET;
    addr.sin_port = sceNetHtons(LINK_PORT);
    addr.sin_addr.s_addr = sceNetHtonl(SCE_NET_INADDR_ANY);
    int r = sceNetBind(g_sock, (SceNetSockaddr *)&addr, sizeof(addr));
    if (r < 0) {
        kvita_log("link: bind 0x%08X", r);
        sceNetSocketClose(g_sock);
        g_sock = -1;
        return -4;
    }
    sceNetListen(g_sock, 4);

    g_quit = 0;
    g_running = 1;
    g_hits = 0;
    g_thid = sceKernelCreateThread("KVitaLinkSrv", server_thread, 0x60, 64 * 1024, 0, 0, NULL);
    if (g_thid < 0) {
        g_running = 0;
        sceNetSocketClose(g_sock);
        g_sock = -1;
        return -5;
    }
    sceKernelStartThread(g_thid, 0, NULL);
    kvita_log("link: servidor en http://%s:%d/", g_ip, LINK_PORT);
    return 0;
}

void link_server_stop(void) {
    if (g_thid < 0) return;
    g_quit = 1;
    if (g_sock >= 0) {
        sceNetSocketAbort(g_sock, 0);   // desbloquea accept()
        sceNetSocketClose(g_sock);
        g_sock = -1;
    }
    SceUInt tmo = 2 * 1000 * 1000;
    sceKernelWaitThreadEnd(g_thid, NULL, &tmo);
    sceKernelDeleteThread(g_thid);
    g_thid = -1;
    g_running = 0;
    kvita_log("link: servidor detenido");
}

int link_server_running(void) { return g_running; }
int link_server_hits(void) { return g_hits; }

void link_server_url(char *out, int cap) {
    if (g_ip[0]) snprintf(out, cap, "http://%s:%d/", g_ip, LINK_PORT);
    else if (cap > 0) out[0] = 0;
}
