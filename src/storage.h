#ifndef STORAGE_H
#define STORAGE_H

#include "app_config.h"

// Favoritos persistentes (ux0:data/kickvita/favorites.json)
int  storage_load_favorites(ChannelInfo *out_list, int max_count);
int  storage_save_favorites(const ChannelInfo *list, int count);
int  storage_find_favorite(const ChannelInfo *list, int count, const char *slug);
int  storage_toggle_favorite(ChannelInfo *list, int *count, int max_count, const ChannelInfo *ch);
int  storage_remove_favorite(ChannelInfo *list, int *count, int idx);

// Historial persistente (ux0:data/kickvita/history.json)
int  storage_load_history(char items[][64], int max_count);
int  storage_save_history(const char items[][64], int count);
void storage_add_history(char items[][64], int *count, int max_count, const char *query);
void storage_remove_history(char items[][64], int *count, int idx);
void storage_clear_history(char items[][64], int *count);

// Ajustes persistentes (settings.json). load devuelve 1 si habia archivo.
int  storage_load_settings(AppSettings *s);
int  storage_save_settings(const AppSettings *s);

// Copia favoritos/historial/cuenta de ux0:data/kickvita a ux0:data/kvita la primera vez
void storage_migrate_legacy(void);

#endif // STORAGE_H
