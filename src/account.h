#ifndef ACCOUNT_H
#define ACCOUNT_H

// Cuenta de Kick vinculada con la sesion del navegador (cookie session_token).
// Kick no ofrece un login oficial que sirva para drops/predicciones, asi que se usa la
// misma sesion que la web: el usuario la pega desde su PC en una pagina que sirve la Vita.
// Se guarda en ux0:data/kvita/account.json (texto plano: solo para uso personal).

#include <stddef.h>

typedef enum {
    ACC_NONE = 0,     // sin cuenta
    ACC_VERIFYING,    // comprobando el token con Kick
    ACC_LINKED,       // verificado (hay nombre de usuario)
    ACC_UNVERIFIED,   // guardado, pero Kick/Cloudflare no dejo comprobarlo (se intenta igual)
    ACC_INVALID,      // Kick dijo que el token no vale (401)
    ACC_BAD_FORMAT    // lo pegado no parece un session_token
} AccountState;

void         account_init(void);
AccountState account_state(void);
int          account_is_linked(void);                 // LINKED o UNVERIFIED
void         account_get_username(char *out, int cap);
int          account_last_http(void);
void         account_get_pic(char *out, int cap);      // URL de tu foto de perfil ("" si no hay)
void         account_refresh_profile(void);           // hilo: vuelve a leer usuario/foto (al arrancar)                 // ultimo codigo HTTP de la verificacion

// Normaliza lo pegado (quita "session_token=", comillas, %7C -> |) y lo verifica en un hilo.
// Devuelve 0 si se acepto para verificar, -1 si el formato no vale.
int          account_submit_token(const char *raw);
void         account_unlink(void);

// Peticion autenticada como la web (Bearer + X-Client-Token + Origin/Referer de kick.com).
// method: "GET" / "POST". json_body puede ser NULL. *out (terminado en 0) se libera con free().
// Devuelve 0 si HTTP 2xx, -codigo_http, -codigo_curl o -1000.
int          account_http(const char *method, const char *url, const char *json_body,
                          char **out, size_t *out_sz, long *out_code);
int          account_http_public(const char *method, const char *url, const char *json_body,
                                 char **out, size_t *out_sz, long *out_code);

// Escribir en el chat (hilo aparte). account_chat_poll devuelve una vez el resultado:
// 0 nada nuevo, 1 enviado, <0 error (-codigo http / curl)
void         account_chat_send(const char *slug, const char *text);
int          account_chat_poll(void);
// Motivos de rechazo conocidos (account_chat_poll)
#define CHAT_SEND_FOLLOWERS_ONLY  (-3001)
#define CHAT_SEND_SUBS_ONLY       (-3002)
#define CHAT_SEND_SLOW_MODE       (-3003)
#define CHAT_SEND_BANNED          (-3004)
#define CHAT_SEND_EMOTES_ONLY     (-3005)
int          account_chat_busy(void);

// Escapa texto para meterlo dentro de "..." en JSON
void         account_json_escape(const char *src, char *dst, int cap);

#endif // ACCOUNT_H
