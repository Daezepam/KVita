#ifndef LOGGER_H
#define LOGGER_H

#include "i18n.h"

void kvita_logger_init(int enabled);
void kvita_logger_set_enabled(int enabled);
int  kvita_logger_is_enabled(void);

// Escribe una linea en ux0:data/kickvita/log.txt (abre y cierra en cada escritura) si esta activado
void kvita_log(const char *fmt, ...);

// Guarda el ultimo error para mostrarlo en la pantalla de error
void kvita_set_last_error(const char *code, StrId summary_id, const char *tech_detail);
const char *kvita_get_last_error_code(void);
StrId       kvita_get_last_error_summary(void);
const char *kvita_get_last_error_detail(void);

#endif // LOGGER_H
