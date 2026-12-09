#ifndef FOLLOWS_H
#define FOLLOWS_H

// Canales que sigues en Kick (con la sesion vinculada), para importarlos a Favoritos.

#include "app_config.h"

#define FOLLOWS_MAX 64

void follows_fetch(void);                        // hilo
int  follows_busy(void);
// Una vez cuando termina: devuelve cuantos canales trajo (>=0) o <0 si fallo; copia a out
int  follows_poll(ChannelInfo *out, int max, int *done);

#endif // FOLLOWS_H
