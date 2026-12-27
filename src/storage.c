#include "storage.h"
#include "logger.h"
#include "mini_json.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

int storage_load_favorites(ChannelInfo *out_list, int max_count) {
    if (!out_list || max_count <= 0) return 0;

    MJsonVal *root = mjson_parse_file(FAVORITES_FILE);
    if (!root || !mjson_is_array(root)) {
        if (root) mjson_free(root);
        return 0;
    }

    int count = 0;
    size_t len = mjson_array_size(root);
    for (size_t idx = 0; idx < len && count < max_count; idx++) {
        MJsonVal *item = mjson_array_get(root, idx);
        if (!mjson_is_object(item)) continue;

        const char *slug = mjson_object_get_str(item, "slug");
        if (!slug || !slug[0]) continue;

        ChannelInfo *ch = &out_list[count];
        memset(ch, 0, sizeof(*ch));
        snprintf(ch->slug, sizeof(ch->slug), "%s", slug);

        const char *uname = mjson_object_get_str(item, "username");
        snprintf(ch->username, sizeof(ch->username), "%s", (uname && uname[0]) ? uname : slug);

        const char *av = mjson_object_get_str(item, "avatar_url");
        if (av && av[0]) {
            snprintf(ch->avatar_url, sizeof(ch->avatar_url), "%s", av);
        }

        ch->channel_id = mjson_object_get_int(item, "channel_id", 0);

        const char *last_s = mjson_object_get_str(item, "last_stream");
        if (last_s && last_s[0]) {
            snprintf(ch->last_stream, sizeof(ch->last_stream), "%s", last_s);
        }

        count++;
    }

    mjson_free(root);
    kvita_log("Cargados %d favoritos", count);
    return count;
}

int storage_save_favorites(const ChannelInfo *list, int count) {
    FILE *f = fopen(FAVORITES_FILE, "wb");
    if (!f) return -1;

    fprintf(f, "[\n");
    for (int i = 0; i < count; i++) {
        fprintf(f, "  {\n    \"slug\": ");
        mjson_fputs_escaped(f, list[i].slug);
        fprintf(f, ",\n    \"username\": ");
        mjson_fputs_escaped(f, list[i].username);
        fprintf(f, ",\n    \"avatar_url\": ");
        mjson_fputs_escaped(f, list[i].avatar_url);
        if (list[i].channel_id > 0) {
            fprintf(f, ",\n    \"channel_id\": %lld", list[i].channel_id);
        }
        if (list[i].last_stream[0]) {
            fprintf(f, ",\n    \"last_stream\": ");
            mjson_fputs_escaped(f, list[i].last_stream);
        }
        fprintf(f, "\n  }%s\n", (i + 1 < count) ? "," : "");
    }
    fprintf(f, "]\n");
    fclose(f);

    kvita_log("Guardados %d favoritos", count);
    return 0;
}

int storage_find_favorite(const ChannelInfo *list, int count, const char *slug) {
    if (!list || !slug || !slug[0]) return -1;
    for (int i = 0; i < count; i++) {
        if (strcasecmp(list[i].slug, slug) == 0) {
            return i;
        }
    }
    return -1;
}

int storage_toggle_favorite(ChannelInfo *list, int *count, int max_count, const ChannelInfo *ch) {
    if (!list || !count || !ch || !ch->slug[0]) return 0;
    int pos = storage_find_favorite(list, *count, ch->slug);
    if (pos >= 0) {
        storage_remove_favorite(list, count, pos);
        return 0;
    }
    if (*count < max_count) {
        list[*count] = *ch;
        (*count)++;
        storage_save_favorites(list, *count);
        return 1;
    }
    return 0;
}

int storage_remove_favorite(ChannelInfo *list, int *count, int idx) {
    if (!list || !count || idx < 0 || idx >= *count) return -1;
    for (int i = idx; i < *count - 1; i++) {
        list[i] = list[i + 1];
    }
    (*count)--;
    return storage_save_favorites(list, *count);
}

int storage_load_history(char items[][64], int max_count) {
    if (!items || max_count <= 0) return 0;

    MJsonVal *root = mjson_parse_file(HISTORY_FILE);
    if (!root || !mjson_is_array(root)) {
        if (root) mjson_free(root);
        return 0;
    }

    int count = 0;
    size_t len = mjson_array_size(root);
    for (size_t idx = 0; idx < len && count < max_count; idx++) {
        const char *s = mjson_as_string(mjson_array_get(root, idx));
        if (s && s[0]) {
            snprintf(items[count], 64, "%s", s);
            count++;
        }
    }

    mjson_free(root);
    kvita_log("Cargado historial (%d entradas)", count);
    return count;
}

int storage_save_history(const char items[][64], int count) {
    FILE *f = fopen(HISTORY_FILE, "wb");
    if (!f) return -1;

    fprintf(f, "[\n");
    int first = 1;
    for (int i = 0; i < count; i++) {
        if (items[i][0]) {
            if (!first) fprintf(f, ",\n");
            fprintf(f, "  ");
            mjson_fputs_escaped(f, items[i]);
            first = 0;
        }
    }
    fprintf(f, "\n]\n");
    fclose(f);
    return 0;
}

void storage_add_history(char items[][64], int *count, int max_count, const char *query) {
    if (!items || !count || !query || !query[0] || max_count <= 0) return;

    for (int i = 0; i < *count; i++) {
        if (strcasecmp(items[i], query) == 0) {
            for (int j = i; j < *count - 1; j++) {
                memcpy(items[j], items[j + 1], 64);
            }
            (*count)--;
            break;
        }
    }

    int limit = (*count < max_count) ? *count : (max_count - 1);
    for (int i = limit; i > 0; i--) {
        memcpy(items[i], items[i - 1], 64);
    }
    snprintf(items[0], 64, "%s", query);
    if (*count < max_count) (*count)++;

    storage_save_history(items, *count);
}

void storage_remove_history(char items[][64], int *count, int idx) {
    if (!items || !count || idx < 0 || idx >= *count) return;
    for (int i = idx; i < *count - 1; i++) {
        memcpy(items[i], items[i + 1], 64);
    }
    (*count)--;
    storage_save_history(items, *count);
}

void storage_clear_history(char items[][64], int *count) {
    if (!count) return;
    *count = 0;
    storage_save_history(items, 0);
}

// ---------------------------------------------------------------------------
// Ajustes
// ---------------------------------------------------------------------------
int storage_load_settings(AppSettings *st) {
    MJsonVal *root = mjson_parse_file(SETTINGS_FILE);
    if (!root || !mjson_is_object(root)) {
        if (root) mjson_free(root);
        return 0;
    }
    int q = (int)mjson_object_get_int(root, "quality", st->quality);
    int l = (int)mjson_object_get_int(root, "lang", st->lang);
    if (q >= 0 && q < QUALITY_COUNT) st->quality = (QualityPreset)q;
    if (l >= 0 && l < LANG_COUNT) st->lang = (AppLang)l;
    st->debug_log = mjson_object_get_int(root, "debug_log", st->debug_log) ? 1 : 0;
    st->theme     = mjson_object_get_int(root, "theme", st->theme) ? 1 : 0;
    int a = (int)mjson_object_get_int(root, "accent", st->accent);
    st->accent    = (a >= 0 && a < 5) ? a : 0;
    st->fav_view  = mjson_object_get_int(root, "fav_view", st->fav_view) ? 1 : 0;
    mjson_free(root);
    return 1;
}

int storage_save_settings(const AppSettings *st) {
    FILE *f = fopen(SETTINGS_FILE, "wb");
    if (!f) {
        kvita_log("No se pudo guardar %s", SETTINGS_FILE);
        return -1;
    }
    fprintf(f, "{\"quality\":%d,\"lang\":%d,\"debug_log\":%d,\"theme\":%d,\"accent\":%d,\"fav_view\":%d}\n",
            (int)st->quality, (int)st->lang, st->debug_log, st->theme, st->accent, st->fav_view);
    fclose(f);
    return 0;
}

// ---------------------------------------------------------------------------
// Migracion desde LEGACY_DATA_DIR (kickvita -> kvita, o kvita -> kvita-dev)
// ---------------------------------------------------------------------------
static int file_exists(const char *path) {
    SceIoStat stt;
    return sceIoGetstat(path, &stt) >= 0;
}

static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return -1; }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    return 0;
}

void storage_migrate_legacy(void) {
    if (file_exists(SETTINGS_FILE) || file_exists(FAVORITES_FILE)) return;   // ya migrado / instalacion nueva usada
    static const char *names[] = { "favorites.json", "history.json", "account.json" };
    int moved = 0;
    for (int i = 0; i < 3; i++) {
        char src[128], dst[128];
        snprintf(src, sizeof(src), "%s/%s", LEGACY_DATA_DIR, names[i]);
        snprintf(dst, sizeof(dst), "%s/%s", DATA_DIR, names[i]);
        if (!file_exists(src) || file_exists(dst)) continue;
        if (copy_file(src, dst) == 0) moved++;
#ifndef KVITA_DEV
        // La cuenta es solo de KVita: no dejar el token en la carpeta compartida.
        // (La version de pruebas copia desde la estable y NO debe borrarle la sesion.)
        if (i == 2) {
            MJsonVal *a = mjson_parse_file(dst);
            int ours = a && mjson_is_object(a) && mjson_object_get(a, "verified") != NULL;
            if (a) mjson_free(a);
            if (ours) sceIoRemove(src);
        }
#endif
    }
    if (moved) kvita_log("Migrados %d archivos desde %s", moved, LEGACY_DATA_DIR);
}
