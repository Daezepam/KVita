#ifndef LINK_SERVER_H
#define LINK_SERVER_H

// Mini servidor HTTP (puerto 8080) que solo existe mientras la pantalla "Vincular cuenta"
// esta abierta: sirve una pagina para pegar el session_token desde el PC/movil en la misma red.

#define LINK_PORT 8080

int  link_server_start(void);      // 0 ok, <0 error (sin Wi-Fi, puerto ocupado...)
void link_server_stop(void);
int  link_server_running(void);
// "http://192.168.0.x:8080/" (vacio si no hay IP)
void link_server_url(char *out, int cap);
int  link_server_hits(void);       // tokens recibidos (para mostrar en pantalla)

#endif // LINK_SERVER_H
