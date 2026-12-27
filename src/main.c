#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#include <psp2/ctrl.h>
#include <psp2/power.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/ime_dialog.h>
#include <psp2/touch.h>

#include <vita2d.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "app_config.h"
#include "i18n.h"
#include "logger.h"
#include "ui_font.h"
#include "ui_theme.h"
#include "storage.h"
#include "avatar_cache.h"
#include "kick_api.h"
#include "video_player.h"
#include "ui_player.h"
#include "img_cache.h"
#include "chat.h"
#include "ui_chat.h"
#include "account.h"
#include "drops.h"
#include "link_server.h"
#include "ui_account.h"
#include "predictions.h"
#include "theme.h"
#include "sleep_timer.h"
#include "follows.h"
#include "vods.h"
#include "emotes.h"
#include "ui_keyboard.h"
#include "ui_vods.h"

// Configuracion de memoria y thread para PS Vita
// 96 MB: el reproductor necesita colas de video/audio + segmentos HLS + FFmpeg con hilos
unsigned int _newlib_heap_size_user = 96 * 1024 * 1024;
const char sceUserMainThreadName[]       = "KVitaMain";
const int sceUserMainThreadPriority      = 0x40;
const SceSize sceUserMainThreadStackSize = 256 * 1024;
const int sceKernelPreloadModuleInhibit  = SCE_KERNEL_PRELOAD_INHIBIT_LIBDBG;

// Datos de la aplicacion protegidos por mutex para acceso con hilos en segundo plano
static SceKernelLwMutexWork g_data_mutex;
static ChannelInfo g_favorites[MAX_FAVORITES];
static int         g_fav_count = 0;

static char        g_history[MAX_HISTORY][64];
static int         g_hist_count = 0;

static ChannelInfo g_results[MAX_SEARCH_RESULTS];
static int         g_res_count = 0;

static SceUID      g_search_thid = -1;
static volatile int g_search_running = 0;
static volatile int g_search_err = 0;
static char        g_pending_query[64] = "";

static SceUID      g_fav_refresh_thid = -1;
static volatile int g_fav_refresh_running = 0;

// Estado del teclado del sistema (SceImeDialog)
static uint16_t    g_ime_input[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1];
static uint16_t    g_ime_title[128];

// Reproduccion (Parte 3)
static ChannelInfo  g_play_channel;       // canal abierto en carga / reproductor / error
static ScreenId     g_play_return = SCR_FAVORITES;
static TabId        g_play_return_tab = TAB_FAVORITES;
static unsigned int g_hud_ticks = 0;
// VODs del canal (lista y video en reproduccion)
static VodInfo g_vods[VODS_MAX];
static int     g_vod_n = 0, g_vod_sel = 0, g_vods_pending = 0;
static int     g_play_is_vod = 0;
static int     g_open_search_next = 0;
static VodInfo g_play_vod;
// Panel para escribir con emotes
static int  g_comp_open = 0;           // teclado del chat abierto
static char g_comp_draft[512];

static void comp_append(const char *t) {
    size_t l = strlen(g_comp_draft), tl = strlen(t);
    if (l + tl + 2 >= 500) return;                     // limite de Kick: 500 caracteres
    if (l && g_comp_draft[l - 1] != ' ') g_comp_draft[l++] = ' ';
    memcpy(g_comp_draft + l, t, tl + 1);
}

static unsigned int g_frame_counter = 0;
static int          g_chat_on = 0;        // reproductor en modo chat (□)

// Teclado: para que se abrio (buscar canal o escribir en el chat)
enum { IME_PURPOSE_SEARCH = 0, IME_PURPOSE_CHAT = 1 };
static int          g_ime_purpose = IME_PURPOSE_SEARCH;

// Cuenta / drops
// Filas de Ajustes (con desplazamiento: caben 8 a la vista)
enum {
    ROW_QUALITY = 0, ROW_LANG, ROW_THEME, ROW_ACCENT, ROW_ACCOUNT, ROW_DROPS, ROW_IMPORT, ROW_LOGOUT,
    ROW_DEBUG, ROW_CLEAR_HIST, ROW_CLEAR_CACHE, ROW_VERSION, MORE_ROWS
};
#define MORE_VISIBLE 8
static int          g_more_top = 0;           // primera fila visible
static int          g_logout_armed = 0;       // frames para confirmar "cerrar sesion"
static int          g_link_err = 0;           // resultado de link_server_start
static DropRow      g_drop_rows[DROPS_MAX_ROWS];
static int          g_drop_n = 0;
static int          g_drop_sel = 0;

// Predicciones (panel sobre el reproductor, L1)
// Calidad del directo actual: empieza en la preferente de Ajustes; SELECT la cambia solo aqui
static QualityPreset g_play_quality = QUALITY_480;
static int           g_q_pending = -1;        // calidad elegida con SELECT, a aplicar
static SceUInt64     g_q_apply_at = 0;        // se aplica tras una pausa (por si pulsas varias veces)

static int          g_pred_open = 0;
static int          g_pred_sel = 0;
static int          g_pred_amt_idx = 2;
static char         g_pred_seen_id[48] = "";

// Cantidades del selector; con saldo conocido la ultima opcion es "todo"
static int pred_amount_count(long long bal) {
    static const long long steps[] = { 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000, 25000, 50000, 100000 };
    int n = (int)(sizeof(steps) / sizeof(steps[0]));
    if (bal < 0) return n;
    int k = 0;
    while (k < n && steps[k] < bal) k++;
    return k + 1;   // + "todo"
}
static long long pred_amount_at(int idx, long long bal) {
    static const long long steps[] = { 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000, 25000, 50000, 100000 };
    int n = pred_amount_count(bal);
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    if (bal >= 0 && idx == n - 1) return bal;
    return steps[idx];
}

static void ensure_data_dirs(void) {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(DATA_DIR, 0777);
    sceIoMkdir(CACHE_DIR, 0777);
}

static void show_toast(AppState *app, const char *msg) {
    if (!msg) return;
    snprintf(app->status_toast, sizeof(app->status_toast), "%s", msg);
    app->toast_ticks = 150; // ~2.5 segundos a 60fps
}

// Conversion UTF-8 -> UTF-16LE basica para SceImeDialog
static void utf8_to_utf16(const char *src, uint16_t *dst, int max_u16) {
    int di = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p && di < max_u16 - 1) {
        uint32_t cp = 0;
        if (*p < 0x80) {
            cp = *p++;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else {
            p++;
            continue;
        }
        if (cp <= 0xFFFF) {
            dst[di++] = (uint16_t)cp;
        }
    }
    dst[di] = 0;
}

static void utf16_to_utf8(const uint16_t *src, char *dst, int max_bytes) {
    int di = 0;
    for (int i = 0; src[i] != 0 && di < max_bytes - 4; i++) {
        uint16_t cp = src[i];
        if (cp < 0x80) {
            dst[di++] = (char)cp;
        } else if (cp < 0x800) {
            dst[di++] = (char)(0xC0 | (cp >> 6));
            dst[di++] = (char)(0x80 | (cp & 0x3F));
        } else {
            dst[di++] = (char)(0xE0 | (cp >> 12));
            dst[di++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[di++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    dst[di] = '\0';
}

static void trim_spaces(char *s) {
    if (!s) return;
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

// Hilo de busqueda en segundo plano
static int search_worker_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    char q[64];
    snprintf(q, sizeof(q), "%s", g_pending_query);

    ChannelInfo local_res[MAX_SEARCH_RESULTS];
    memset(local_res, 0, sizeof(local_res));

    int count = kick_search_channels(q, local_res, MAX_SEARCH_RESULTS);

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    if (count >= 0) {
        g_res_count = count;
        if (count > 0) {
            memcpy(g_results, local_res, (size_t)count * sizeof(ChannelInfo));
        }
        g_search_err = 0;
    } else {
        g_res_count = 0;
        g_search_err = count;
    }
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    g_search_running = 0;
    return 0;
}

static void start_search_query(AppState *app, const char *query) {
    if (!query || !query[0]) return;

    char clean[64];
    snprintf(clean, sizeof(clean), "%s", query);
    trim_spaces(clean);
    if (!clean[0]) return;

    // Esperar si hay busqueda anterior activa
    if (g_search_thid >= 0) {
        sceKernelWaitThreadEnd(g_search_thid, NULL, NULL);
        sceKernelDeleteThread(g_search_thid);
        g_search_thid = -1;
    }

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    storage_add_history(g_history, &g_hist_count, MAX_HISTORY, clean);
    g_res_count = 0;
    g_search_err = 0;
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    snprintf(app->current_query, sizeof(app->current_query), "%s", clean);
    snprintf(g_pending_query, sizeof(g_pending_query), "%s", clean);

    app->active_tab     = TAB_SEARCH;
    app->current_screen = SCR_RESULTS;
    app->selected_index = 0;
    app->scroll_offset  = 0;
    app->search_busy    = 1;
    app->search_err     = 0;

    g_search_running = 1;
    g_search_thid = sceKernelCreateThread("SearchWorker", search_worker_thread, 0x58, 128 * 1024, 0, 0, NULL);
    if (g_search_thid >= 0) {
        sceKernelStartThread(g_search_thid, 0, NULL);
    } else {
        g_search_running = 0;
        app->search_busy = 0;
        app->search_err = -1;
    }
}

// Hilo de actualizacion de estado EN VIVO / OFFLINE para Favoritos
// Avisos "X esta en directo" (los genera el hilo de actualizacion, los muestra el bucle principal)
#define LIVE_NOTE_MAX 4
static char         g_live_notes[LIVE_NOTE_MAX][64];
static int          g_live_note_n = 0;
static int          g_fav_refresh_rounds = 0;      // la primera ronda no avisa (es el estado inicial)
static SceUInt64    g_next_auto_refresh = 0;

// Orden de Favoritos: primero los que estan en vivo y luego los offline, cada grupo por
// nombre (A-Z, sin distinguir mayusculas). Llamar con g_data_mutex tomado.
static volatile unsigned int g_fav_sort_gen = 0;
static const char *fav_name(const ChannelInfo *c) { return c->username[0] ? c->username : c->slug; }
static void fav_sort_locked(void) {
    for (int i = 1; i < g_fav_count; i++) {           // insercion: lista corta y estable
        ChannelInfo k = g_favorites[i];
        int j = i - 1;
        while (j >= 0) {
            const ChannelInfo *a = &g_favorites[j];
            int before = (k.is_live != a->is_live) ? (k.is_live > a->is_live)
                                                    : (strcasecmp(fav_name(&k), fav_name(a)) < 0);
            if (!before) break;
            g_favorites[j + 1] = g_favorites[j];
            j--;
        }
        g_favorites[j + 1] = k;
    }
    g_fav_sort_gen++;
}

static int fav_refresh_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;

    char slugs[MAX_FAVORITES][64];
    int count = 0;

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    count = g_fav_count;
    for (int i = 0; i < count; i++) {
        snprintf(slugs[i], 64, "%s", g_favorites[i].slug);
    }
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    int meta_changed = 0;
    for (int i = 0; i < count; i++) {
        ChannelInfo fresh;
        if (kick_fetch_channel_info(slugs[i], &fresh) == 0) {
            sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
            int idx = storage_find_favorite(g_favorites, g_fav_count, slugs[i]);
            if (idx >= 0) {
                if (fresh.avatar_url[0] && strcmp(g_favorites[idx].avatar_url, fresh.avatar_url) != 0) {
                    meta_changed = 1;
                }
                if (fresh.last_stream[0] && strcmp(g_favorites[idx].last_stream, fresh.last_stream) != 0) {
                    meta_changed = 1;
                }
                if (fresh.channel_id > 0 && g_favorites[idx].channel_id != fresh.channel_id) {
                    meta_changed = 1;
                }
                if (g_fav_refresh_rounds > 0 && fresh.is_live && !g_favorites[idx].is_live &&
                    g_live_note_n < LIVE_NOTE_MAX && strcmp(slugs[i], g_play_channel.slug) != 0) {
                    snprintf(g_live_notes[g_live_note_n++], 64, "%s", fresh.username[0] ? fresh.username : slugs[i]);
                }
                // Conservar ultimo stream conocido si el actual sigue en vivo
                if (!fresh.last_stream[0] && g_favorites[idx].last_stream[0]) {
                    snprintf(fresh.last_stream, sizeof(fresh.last_stream), "%s", g_favorites[idx].last_stream);
                }
                g_favorites[idx] = fresh;
            }
            sceKernelUnlockLwMutex(&g_data_mutex, 1);
        }
    }

    if (meta_changed) {
        sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
        storage_save_favorites(g_favorites, g_fav_count);
        sceKernelUnlockLwMutex(&g_data_mutex, 1);
    }

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    fav_sort_locked();
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    g_fav_refresh_rounds++;
    g_fav_refresh_running = 0;
    return 0;
}

static void trigger_favorites_refresh(void) {
    if (g_fav_refresh_running) return;
    if (g_fav_count <= 0) return;

    if (g_fav_refresh_thid >= 0) {
        sceKernelWaitThreadEnd(g_fav_refresh_thid, NULL, NULL);
        sceKernelDeleteThread(g_fav_refresh_thid);
        g_fav_refresh_thid = -1;
    }

    g_fav_refresh_running = 1;
    g_fav_refresh_thid = sceKernelCreateThread("FavRefreshWorker", fav_refresh_thread, 0x62, 128 * 1024, 0, 0, NULL);
    if (g_fav_refresh_thid >= 0) {
        sceKernelStartThread(g_fav_refresh_thid, 0, NULL);
    } else {
        g_fav_refresh_running = 0;
    }
}

static void open_system_keyboard(AppState *app) {
    if (app->ime_active || kb_is_open()) return;
    g_ime_purpose = IME_PURPOSE_SEARCH;
    kb_open(KB_SEARCH, "");                    // teclado propio (antes el SceImeDialog)
    kvita_log("Teclado: busqueda");
}

// Teclado para escribir en el chat (necesita la cuenta vinculada)
static void open_chat_keyboard(AppState *app) {
    if (app->ime_active) return;
    memset(g_ime_input, 0, sizeof(g_ime_input));
    utf8_to_utf16(i18n_get(STR_IME_CHAT_TITLE), g_ime_title, 128);

    SceImeDialogParam param;
    sceImeDialogParamInit(&param);
    param.supportedLanguages = SCE_IME_LANGUAGE_ENGLISH | SCE_IME_LANGUAGE_SPANISH;
    param.languagesForced    = SCE_FALSE;
    param.type               = SCE_IME_TYPE_DEFAULT;
    param.option             = 0;
    param.dialogMode         = SCE_IME_DIALOG_DIALOG_MODE_DEFAULT;
    param.textBoxMode        = SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    param.enterLabel         = SCE_IME_ENTER_LABEL_SEND;
    param.title              = g_ime_title;
    param.maxTextLength      = 200;
    param.initialText        = NULL;
    param.inputTextBuffer    = g_ime_input;

    int res = sceImeDialogInit(&param);
    if (res >= 0) {
        app->ime_active = 1;
        g_ime_purpose = IME_PURPOSE_CHAT;
    } else {
        kvita_log("Error abriendo SceImeDialog (chat): 0x%08X", res);
        show_toast(app, "IME Error");
    }
}

// Abre el canal: pantalla de carga con los 3 pasos reales
static void start_vod(AppState *app, const VodInfo *v, int start_sec);

static void start_playback(AppState *app, const ChannelInfo *ch) {
    if (!ch || !ch->slug[0]) return;
    if (g_play_is_vod && ch == &g_play_channel) { start_vod(app, &g_play_vod, 0); return; }
    if (ch != &g_play_channel) {
        g_play_channel = *ch;
        g_play_return     = app->current_screen;
        g_play_return_tab = app->active_tab;
        g_play_quality    = app->settings.quality;   // canal nuevo: calidad preferente
    }
    g_q_pending = -1;
    kvita_log("Abrir canal: %s (%s)", g_play_channel.slug, g_play_quality == QUALITY_720 ? "720p" : g_play_quality == QUALITY_480 ? "480p" : "360p");
    player_start(g_play_channel.slug, g_play_quality);
    if (account_is_linked()) {
        drops_watch_start(g_play_channel.slug);   // progreso de drops mientras se ve
        pred_start(g_play_channel.slug);          // predicciones del canal
    }
    g_pred_open = 0;
    g_pred_seen_id[0] = 0;
    app->current_screen = SCR_LOADING;
}

// Cambiar la calidad sin salir del canal: solo se reinicia el video (chat, drops y
// predicciones siguen igual). No toca la calidad preferente de Ajustes.
static void apply_stream_quality(AppState *app) {
    if (g_q_pending < 0) return;
    QualityPreset q = (QualityPreset)g_q_pending;
    g_q_pending = -1;
    if (q == g_play_quality && app->current_screen == SCR_PLAYER) return;
    g_play_quality = q;
    int ao = player_is_audio_only();
    kvita_log("Calidad del directo -> %d", (int)q);
    if (player_is_vod()) {
        int pos = 0;
        player_vod_position(&pos, NULL);
        player_stop();
        player_start_vod(g_play_channel.slug, g_play_vod.id, pos, g_play_quality);
    } else {
        player_stop();
        player_start(g_play_channel.slug, g_play_quality);
    }
    player_set_audio_only(ao);
    app->current_screen = SCR_LOADING;
}

// VOD: reproduce un video guardado del canal (sin chat, drops ni predicciones)
static void start_vod(AppState *app, const VodInfo *v, int start_sec) {
    if (!v || !v->id[0]) return;
    if (v != &g_play_vod) g_play_vod = *v;
    g_play_is_vod = 1;
    g_q_pending = -1;
    kvita_log("Abrir VOD %s de %s", g_play_vod.id, g_play_channel.slug);
    player_start_vod(g_play_channel.slug, g_play_vod.id, start_sec, g_play_quality);
    app->current_screen = SCR_LOADING;
}

// Lista de videos del canal actual
static void open_vods(AppState *app) {
    player_stop();
    g_play_is_vod = 0;
    g_vod_n = 0;
    g_vod_sel = 0;
    g_vods_pending = 1;
    vods_fetch(g_play_channel.slug, g_play_channel.channel_id);
    app->current_screen = SCR_VODS;
}

// Vuelve a la lista desde la que se abrio el canal
static void leave_playback(AppState *app) {
    g_comp_open = 0;
    if (kb_is_open() && kb_mode() == KB_CHAT) kb_close();
    if (g_play_is_vod) {                 // de un video se vuelve a la lista de videos
        player_stop();
        player_set_audio_only(0);
        g_play_is_vod = 0;
        app->current_screen = SCR_VODS;
        return;
    }
    player_stop();
    player_set_audio_only(0);
    drops_watch_stop();
    pred_stop();
    g_pred_open = 0;
    chat_stop();
    g_chat_on = 0;
    app->active_tab     = g_play_return_tab;
    app->current_screen = g_play_return;
    // (sin actualizar automaticamente: solo con R1 en Favoritos)
}

// Favoritos es la pantalla principal; Busqueda (□) y Ajustes (SELECT) vuelven aqui con ○
static void go_home(AppState *app) {
    app->active_tab     = TAB_FAVORITES;
    app->current_screen = SCR_FAVORITES;
    app->selected_index = 0;
    app->scroll_offset  = 0;
}

static void open_link_screen(AppState *app) {
    app->current_screen = SCR_LINK;
    g_link_err = link_server_start();
}

static int first_reward_row(void) {
    for (int i = 0; i < g_drop_n; i++) if (!g_drop_rows[i].header) return i;
    return 0;
}

static void open_drops_screen(AppState *app) {
    app->current_screen = SCR_DROPS;
    g_drop_n = 0;
    g_drop_sel = 0;
    if (account_is_linked()) drops_refresh();
}

// Volver a Ajustes desde Vincular / Drops con la fila correspondiente marcada
static void back_to_settings(AppState *app, int row) {
    if (app->current_screen == SCR_LINK) link_server_stop();
    app->active_tab     = TAB_MORE;
    app->current_screen = SCR_MORE;
    app->selected_index = row;
}

static void open_settings(AppState *app) {
    app->active_tab     = TAB_MORE;
    app->current_screen = SCR_MORE;
    app->selected_index = 0;
    app->scroll_offset  = 0;
}

// Actualizar Favoritos a peticion (R1): estado en vivo + miniaturas nuevas
static void manual_refresh(AppState *app) {
    if (g_fav_count <= 0) return;
    img_cache_drop_pool(IMG_POOL_THUMB);
    trigger_favorites_refresh();
    show_toast(app, i18n_get(STR_REFRESHING));
}

static void adjust_scroll(int selected, int total, int visible_rows, int *scroll) {
    if (total <= visible_rows) {
        *scroll = 0;
        return;
    }
    if (selected < *scroll) {
        *scroll = selected;
    } else if (selected >= *scroll + visible_rows) {
        *scroll = selected - visible_rows + 1;
    }
}

// Vista: Favoritos (vacio o lista persistente)
#define GRID_COLS      3        // tarjetas por fila (288 px cada una)
#define GRID_ROWS_VIS  2

// URL de la miniatura del directo: la que da la API, o la de web.kick.com por id de canal
static void thumb_url_for(const ChannelInfo *ch, char *out, size_t n) {
    if (ch->thumb_url[0]) snprintf(out, n, "%s", ch->thumb_url);
    else if (ch->channel_id > 0) snprintf(out, n, "https://web.kick.com/api/v1/channels/%lld/thumbnail.jpeg?height=360", ch->channel_id);
    else out[0] = '\0';
}

static void render_favorites_screen(AppState *app) {
    ui_draw_header(HDR_HOME, NULL);

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    int fav_n = g_fav_count;

    if (fav_n == 0) {
        sceKernelUnlockLwMutex(&g_data_mutex, 1);
        const char *title = i18n_get(STR_FAV_EMPTY_TITLE);
        const char *sub   = i18n_get(STR_FAV_EMPTY_SUB);
        const char *hint  = i18n_get(STR_FAV_EMPTY_HINT);

        float cx = (float)SCREEN_W * 0.5f;
        float tw = ui_font_width(31.0f, title);
        ui_font_draw_cy(cx - tw * 0.5f, 256.0f, COL_WHITE, 31.0f, title);
        ui_font_draw_rich_centered(cx, 298.0f, COL_GREEN, 17.0f, sub);
        ui_font_draw_rich_centered(cx, 330.0f, COL_GRAY, 14.0f, hint);

        const FooterHint hints[] = {
            { UI_ICON_SQUARE, 0, STR_BTN_SEARCH, NULL },
            { UI_ICON_NONE,   0, STR_BTN_MORE,   "SELECT" }
        };
        ui_draw_footer(hints, 2);
        return;
    }

    // Si la lista se reordeno, seguir con el mismo canal seleccionado
    static unsigned int seen_gen = 0;
    static char sel_slug[64] = "";
    if (seen_gen != g_fav_sort_gen) {
        seen_gen = g_fav_sort_gen;
        int at = sel_slug[0] ? storage_find_favorite(g_favorites, fav_n, sel_slug) : -1;
        if (at >= 0) app->selected_index = at;
    }
    if (app->selected_index >= fav_n) app->selected_index = fav_n - 1;
    if (app->selected_index < 0) app->selected_index = 0;
    snprintf(sel_slug, sizeof(sel_slug), "%s", g_favorites[app->selected_index].slug);

    // Linea de resumen: FAVORITOS · N              ● N EN VIVO / ACTUALIZANDO...
    int live_n = 0;
    for (int i = 0; i < fav_n; i++) if (g_favorites[i].is_live) live_n++;
    ui_font_drawf_cy(21.0f, 76.0f, COL_GRAY, 13.0f, i18n_get(STR_FAVORITES_COUNT), fav_n);
    {
        char rbuf[64];
        unsigned int rcol = COL_GRAY;
        if (g_fav_refresh_running) {
            snprintf(rbuf, sizeof(rbuf), "%s", i18n_get(STR_REFRESHING));
            rcol = COL_GREEN;
        } else {
            snprintf(rbuf, sizeof(rbuf), i18n_get(STR_LIVE_COUNT), live_n);
        }
        float rw = ui_font_width(13.0f, rbuf);
        ui_font_draw_cy(939.0f - rw, 76.0f, rcol, 13.0f, rbuf);
        if (!g_fav_refresh_running && live_n > 0) {
            vita2d_draw_fill_circle(939.0f - rw - 10.0f, 76.0f, 4.0f, COL_LIVE_RED);
        }
    }

    if (app->fav_view == FAV_VIEW_GRID) {
        int sel_row = app->selected_index / GRID_COLS;
        int total_rows = (fav_n + GRID_COLS - 1) / GRID_COLS;
        adjust_scroll(sel_row, total_rows, GRID_ROWS_VIS, &app->scroll_offset);

        const float gap_x = 16.0f, step_y = 211.0f, top = 92.0f;
        const float left = ((float)SCREEN_W - (UI_CARD_W * GRID_COLS + gap_x * (GRID_COLS - 1))) * 0.5f;
        for (int r = 0; r < GRID_ROWS_VIS; r++) {
            for (int c = 0; c < GRID_COLS; c++) {
                int idx = (app->scroll_offset + r) * GRID_COLS + c;
                if (idx >= fav_n) break;
                ChannelInfo ch = g_favorites[idx];
                vita2d_texture *av = avatar_cache_get(ch.slug, ch.avatar_url);
                ImgRef tref;
                int have_thumb = 0;
                if (ch.is_live) {
                    char key[48], url[320];
                    snprintf(key, sizeof(key), "t:%s", ch.slug);
                    thumb_url_for(&ch, url, sizeof(url));
                    have_thumb = (img_cache_get(IMG_POOL_THUMB, key, url, &tref) == 1);
                }
                ui_draw_channel_card(left + (float)c * (UI_CARD_W + gap_x), top + (float)r * step_y,
                                     &ch, idx == app->selected_index, av, have_thumb ? &tref : NULL);
                ui_hit_item(left + (float)c * (UI_CARD_W + gap_x), top + (float)r * step_y, UI_CARD_W, UI_CARD_H, idx);
            }
        }
        // Indicador de desplazamiento si hay mas filas
        if (total_rows > GRID_ROWS_VIS) {
            float track_h = 2.0f * step_y - 12.0f;
            float th = track_h * (float)GRID_ROWS_VIS / (float)total_rows;
            float ty = top + (track_h - th) * (float)app->scroll_offset / (float)(total_rows - GRID_ROWS_VIS);
            vita2d_draw_rectangle(951.0f, top, 3.0f, track_h, g_theme.track);
            vita2d_draw_rectangle(951.0f, ty, 3.0f, th, COL_GRAY);
        }
    } else {
        const int visible = 5;
        adjust_scroll(app->selected_index, fav_n, visible, &app->scroll_offset);
        float start_y = 92.0f;
        float row_h   = 75.0f;
        float step_y  = 76.0f;
        for (int i = 0; i < visible && (app->scroll_offset + i) < fav_n; i++) {
            int idx = app->scroll_offset + i;
            ChannelInfo ch = g_favorites[idx];
            vita2d_texture *av = avatar_cache_get(ch.slug, ch.avatar_url);
            ui_draw_channel_row(start_y + (float)i * step_y, row_h, &ch, (idx == app->selected_index), 2, av);
            ui_hit_item(0.0f, start_y + (float)i * step_y, (float)SCREEN_W, row_h, idx);
        }
    }
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_WATCH,   NULL },
        { UI_ICON_TRIANGLE, 0, STR_BTN_REMOVE,  NULL },
        { UI_ICON_NONE,     0, (app->fav_view == FAV_VIEW_GRID) ? STR_VIEW_LIST : STR_VIEW_GRID, "L" },
        { UI_ICON_NONE,     0, STR_BTN_REFRESH, "R" },
        { UI_ICON_NONE,     0, STR_BTN_MORE,    "SELECT" }
    };
    ui_draw_footer(hints, 5);
}

// Vista: Busquedas recientes (+ NUEVA BUSQUEDA + historial)
static void render_history_screen(AppState *app) {
    ui_draw_header(HDR_SEARCH, NULL);

    ui_font_draw_cy(21.0f, 84.0f, COL_WHITE, 26.0f, i18n_get(STR_RECENT_SEARCHES));

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    int total_items = 1 + g_hist_count;
    if (app->selected_index >= total_items) app->selected_index = total_items - 1;
    if (app->selected_index < 0) app->selected_index = 0;

    const int visible = 7;
    adjust_scroll(app->selected_index, total_items, visible, &app->scroll_offset);

    float start_y = 110.0f;
    float row_h   = 55.0f;
    float step_y  = 56.0f;
    float row_w   = (float)(SCREEN_W - UI_MARGIN_X * 2);

    for (int i = 0; i < visible && (app->scroll_offset + i) < total_items; i++) {
        int idx = app->scroll_offset + i;
        float y = start_y + (float)i * step_y;
        int sel = (idx == app->selected_index);

        if (sel) {
            vita2d_draw_rectangle((float)UI_MARGIN_X, y, row_w, row_h, COL_SELECT_GREEN);
        }

        unsigned int col = sel ? COL_BLACK : COL_WHITE;
        if (idx == 0) {
            ui_font_draw_cy(35.0f, y + row_h * 0.5f, col, 21.0f, i18n_get(STR_NEW_SEARCH));
        } else {
            char upper[64];
            snprintf(upper, sizeof(upper), "%s", g_history[idx - 1]);
            for (size_t k = 0; upper[k]; k++) {
                if ((unsigned char)upper[k] < 128) upper[k] = (char)toupper((unsigned char)upper[k]);
            }
            ui_font_draw_cy(35.0f, y + row_h * 0.5f, col, 21.0f, upper);
        }
    }
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    if (app->selected_index == 0) {
        const FooterHint hints[] = {
            { UI_ICON_CROSS,  0, STR_BTN_OPEN },
            { UI_ICON_CIRCLE, 0, STR_BTN_BACK }
        };
        ui_draw_footer(hints, 2);
    } else {
        const FooterHint hints[] = {
            { UI_ICON_CROSS,    0, STR_BTN_OPEN   },
            { UI_ICON_TRIANGLE, 0, STR_BTN_REMOVE },
            { UI_ICON_CIRCLE,   0, STR_BTN_BACK   }
        };
        ui_draw_footer(hints, 3);
    }
}

// Vista: Resultados de busqueda
static void render_results_screen(AppState *app) {
    ui_draw_header(HDR_SEARCH, app->current_query);

    char upper_q[64];
    snprintf(upper_q, sizeof(upper_q), "%s", app->current_query);
    for (size_t k = 0; upper_q[k]; k++) {
        if ((unsigned char)upper_q[k] < 128) upper_q[k] = (char)toupper((unsigned char)upper_q[k]);
    }
    ui_font_drawf_cy(21.0f, 84.0f, COL_WHITE, 26.0f, i18n_get(STR_RESULTS_FOR), upper_q);

    if (app->search_busy) {
        const char *msg = i18n_get(STR_SEARCHING);
        float mw = ui_font_width(21.0f, msg);
        ui_font_draw_cy(((float)SCREEN_W - mw) * 0.5f, 300.0f, COL_GREEN, 21.0f, msg);
        const FooterHint hints[] = {
            { UI_ICON_CIRCLE, 0, STR_BTN_BACK }
        };
        ui_draw_footer(hints, 1);
        return;
    }

    sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
    int res_n = g_res_count;
    int err   = g_search_err;

    if (res_n == 0) {
        sceKernelUnlockLwMutex(&g_data_mutex, 1);
        const char *msg = (err < 0) ? i18n_get(STR_SEARCH_NET_ERR) : i18n_get(STR_NO_RESULTS);
        float mw = ui_font_width(17.0f, msg);
        ui_font_draw_cy(((float)SCREEN_W - mw) * 0.5f, 300.0f, COL_GRAY, 17.0f, msg);

        const FooterHint hints[] = {
            { UI_ICON_SQUARE, 0, STR_BTN_SEARCH },
            { UI_ICON_CIRCLE, 0, STR_BTN_BACK   }
        };
        ui_draw_footer(hints, 2);
        return;
    }

    if (app->selected_index >= res_n) app->selected_index = res_n - 1;
    if (app->selected_index < 0) app->selected_index = 0;

    const int visible = 5;
    adjust_scroll(app->selected_index, res_n, visible, &app->scroll_offset);

    float start_y = 110.0f;
    float row_h   = 75.0f;
    float step_y  = 76.0f;

    for (int i = 0; i < visible && (app->scroll_offset + i) < res_n; i++) {
        int idx = app->scroll_offset + i;
        ChannelInfo ch = g_results[idx];
        int is_fav = (storage_find_favorite(g_favorites, g_fav_count, ch.slug) >= 0);
        vita2d_texture *av = avatar_cache_get(ch.slug, ch.avatar_url);
        ui_draw_channel_row(start_y + (float)i * step_y, row_h, &ch, (idx == app->selected_index), is_fav, av);
        ui_hit_item(0.0f, start_y + (float)i * step_y, (float)SCREEN_W, row_h, idx);
    }
    sceKernelUnlockLwMutex(&g_data_mutex, 1);

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_WATCH    },
        { UI_ICON_TRIANGLE, 0, STR_BTN_FAVORITE },
        { UI_ICON_CIRCLE,   0, STR_BTN_BACK     }
    };
    ui_draw_footer(hints, 3);
}

// Fondo mientras SceImeDialog esta activo (acorde al mockup Busqueda)
static void render_ime_backdrop(void) {
    ui_font_draw_cy(22.0f, 61.0f, COL_GREEN, 31.0f, i18n_get(STR_IME_TITLE));

    float box_y = 97.0f;
    float box_h = 46.0f;
    float box_w = (float)(SCREEN_W - UI_MARGIN_X * 2);
    vita2d_draw_rectangle((float)UI_MARGIN_X, box_y, box_w, box_h, COL_SURFACE_DARK);
    vita2d_draw_rectangle((float)UI_MARGIN_X, box_y + box_h + 2.0f, box_w, 3.0f, COL_GREEN);

    char typed[128];
    utf16_to_utf8(g_ime_input, typed, sizeof(typed));
    ui_font_drawf_cy(33.0f, box_y + box_h * 0.5f, COL_WHITE, 26.0f, "%s|", typed);

    const FooterHint hints[] = {
        { UI_ICON_CROSS,  0, STR_BTN_ACCEPT },
        { UI_ICON_CIRCLE, 0, STR_BTN_CANCEL }
    };
    ui_draw_footer(hints, 2);
}

// Vista: Mas / Ajustes (medidas de la maqueta: filas de 55 px desde y=97, valores en 2 casillas de 77 px)
static void draw_setting_pair(float cy, int row_selected, int right_is_active,
                              const char *left_txt, const char *right_txt, int boxed) {
    const float fs = 21.0f;
    // Casillas de 77 px (como en la maqueta) o mas anchas si el texto no cabe (OSCURO / CLARO...)
    float slot_w = 77.0f;
    float need = ui_font_width(fs, left_txt) + 18.0f;
    if (ui_font_width(fs, right_txt) + 18.0f > need) need = ui_font_width(fs, right_txt) + 18.0f;
    if (need > slot_w) slot_w = need;
    const float slot_h = 34.0f;
    const float right_x = 927.0f - slot_w - 10.0f;   // termina antes de la barra de desplazamiento
    const float left_x  = right_x - 3.0f - slot_w;

    for (int k = 0; k < 2; k++) {
        float sx = (k == 0) ? left_x : right_x;
        const char *t = (k == 0) ? left_txt : right_txt;
        int active = (k == 1) ? right_is_active : !right_is_active;
        unsigned int col;

        if (boxed && active && !row_selected) {
            vita2d_draw_rectangle(sx, cy - slot_h * 0.5f, slot_w, slot_h, COL_SELECT_GREEN);
            col = COL_BLACK;
        } else if (active) {
            col = row_selected ? COL_BLACK : COL_GREEN;
            if (boxed && row_selected) col = COL_BLACK;
        } else {
            col = COL_GRAY;
        }
        float tw = ui_font_width(fs, t);
        ui_font_draw_cy(sx + (slot_w - tw) * 0.5f, cy, col, fs, t);
    }
}

static void save_settings(AppState *app) {
    app->settings.fav_view = (app->fav_view == FAV_VIEW_GRID) ? 1 : 0;
    storage_save_settings(&app->settings);
}

static const StrId k_accent_names[ACCENT_COUNT] = { STR_ACC_GREEN, STR_ACC_BLUE, STR_ACC_PINK, STR_ACC_YELLOW, STR_ACC_GRAY };

static void render_more_screen(const AppState *app) {
    ui_draw_header(HDR_SETTINGS, NULL);
    ui_font_draw_cy(21.0f, 84.0f, COL_WHITE, 26.0f, i18n_get(STR_SETTINGS_TITLE));

    static const StrId rows[MORE_ROWS] = {
        STR_SET_QUALITY, STR_SET_LANG, STR_SET_THEME, STR_SET_ACCENT, STR_SET_ACCOUNT, STR_SET_DROPS,
        STR_SET_IMPORT_FOLLOWS, STR_SET_LOGOUT, STR_SET_DEBUG_LOG, STR_SET_CLEAR_HISTORY, STR_SET_CLEAR_CACHE, STR_SET_VERSION
    };

    const float start_y = 108.0f;
    const float row_h   = 49.0f;
    const float step_y  = 50.0f;
    const float row_w   = (float)(SCREEN_W - UI_MARGIN_X * 2) - 10.0f;
    int linked = account_is_linked();

    for (int v = 0; v < MORE_VISIBLE; v++) {
        int i = g_more_top + v;
        if (i >= MORE_ROWS) break;
        float y  = start_y + (float)v * step_y;
        float cy = y + row_h * 0.5f;
        int sel  = (app->selected_index == i);
        int disabled = ((i == ROW_LOGOUT || i == ROW_IMPORT) && !linked);

        ui_hit_item((float)UI_MARGIN_X, y, row_w, row_h, i);
        if (sel) vita2d_draw_rectangle((float)UI_MARGIN_X, y, row_w, row_h, COL_SELECT_GREEN);
        ui_font_draw_cy(35.0f, cy, sel ? COL_BLACK : (disabled ? COL_DARK_GRAY : COL_WHITE), 21.0f, i18n_get(rows[i]));

        if (i == ROW_QUALITY) {
            const char *q[3] = { "360", "480", "720" };
            const float slot_w = 77.0f;
            for (int k = 0; k < 3; k++) {
                float sx = 840.0f - (float)(2 - k) * (slot_w + 3.0f);
                int active = ((int)app->settings.quality == k);
                unsigned int col = active ? (sel ? COL_BLACK : COL_GREEN) : COL_GRAY;
                float tw = ui_font_width(21.0f, q[k]);
                ui_font_draw_cy(sx + (slot_w - tw) * 0.5f, cy, col, 21.0f, q[k]);
            }
        } else if (i == ROW_LANG || i == ROW_ACCENT) {
            // Valor actual con flechas ◄ ►
            const char *ln = (i == ROW_LANG) ? i18n_get(STR_LANG_NAME) : i18n_get(k_accent_names[app->settings.accent]);
            unsigned int lc = sel ? COL_BLACK : COL_GREEN;
            float lw = ui_font_width(21.0f, ln);
            float right = 915.0f;
            ui_draw_icon(UI_ICON_ARROW_RIGHT, right - 6.0f, cy, 12.0f, sel ? COL_BLACK : COL_GRAY);
            ui_font_draw_cy(right - 22.0f - lw, cy, lc, 21.0f, ln);
            float lx = right - 38.0f - lw;
            if (i == ROW_ACCENT) {
                // muestra del color
                vita2d_draw_fill_circle(lx - 6.0f, cy, 9.0f, sel ? COL_BLACK : COL_DARK_GRAY);
                vita2d_draw_fill_circle(lx - 6.0f, cy, 7.0f, theme_accent_swatch(app->settings.accent));
                lx -= 26.0f;
            }
            ui_draw_icon(UI_ICON_ARROW_LEFT, lx, cy, 12.0f, sel ? COL_BLACK : COL_GRAY);
        } else if (i == ROW_THEME) {
            draw_setting_pair(cy - 0.0f, sel, app->settings.theme != 0, i18n_get(STR_THEME_DARK), i18n_get(STR_THEME_LIGHT), 1);
        } else if (i == ROW_ACCOUNT) {
            char st[96];
            ui_account_status_text(st, sizeof(st));
            AccountState as = account_state();
            unsigned int c = sel ? COL_BLACK : (as == ACC_LINKED ? COL_GREEN : COL_GRAY);
            float w = ui_font_width(16.0f, st);
            ui_font_draw_cy(915.0f - w, cy, c, 16.0f, st);
        } else if (i == ROW_DROPS) {
            ui_draw_icon(UI_ICON_ARROW_RIGHT, 909.0f, cy, 12.0f, sel ? COL_BLACK : COL_GRAY);
        } else if (i == ROW_IMPORT) {
            if (follows_busy()) {
                const char *c = i18n_get(STR_IMPORTING);
                float w = ui_font_width(13.0f, c);
                ui_font_draw_cy(915.0f - w, cy, sel ? COL_BLACK : COL_GRAY, 13.0f, c);
            } else if (linked) {
                ui_draw_icon(UI_ICON_ARROW_RIGHT, 909.0f, cy, 12.0f, sel ? COL_BLACK : COL_GRAY);
            }
        } else if (i == ROW_LOGOUT) {
            if (sel && g_logout_armed > 0) {
                const char *c = i18n_get(STR_LOGOUT_CONFIRM);
                float w = ui_font_width(13.0f, c);
                ui_font_draw_cy(915.0f - w, cy, COL_BLACK, 13.0f, c);
            }
        } else if (i == ROW_DEBUG) {
            draw_setting_pair(cy, sel, app->settings.debug_log != 0, i18n_get(STR_OFF), i18n_get(STR_ON), 1);
        } else if (i == ROW_VERSION) {
            float vw = ui_font_width(16.0f, APP_VERSION);
            ui_font_draw_cy(915.0f - vw, cy, sel ? COL_BLACK : COL_GRAY, 16.0f, APP_VERSION);
        }
    }

    // Barra de desplazamiento
    {
        float track_top = start_y, track_h = step_y * MORE_VISIBLE - 1.0f;
        vita2d_draw_rectangle(951.0f, track_top, 3.0f, track_h, g_theme.track);
        float th = track_h * (float)MORE_VISIBLE / (float)MORE_ROWS;
        float ty = track_top + (track_h - th) * (float)g_more_top / (float)(MORE_ROWS - MORE_VISIBLE);
        vita2d_draw_rectangle(951.0f, ty, 3.0f, th, COL_GREEN);
    }

    const FooterHint hints[] = {
        { UI_ICON_NONE,   1, STR_BTN_CHANGE, NULL },
        { UI_ICON_CIRCLE, 0, STR_BTN_BACK,   NULL }
    };
    ui_draw_footer(hints, 2);
}

static void render_toast(AppState *app) {
    if (app->toast_ticks == 0 || !app->status_toast[0]) return;
    app->toast_ticks--;

    float tw = ui_font_width(14.0f, app->status_toast);
    float bw = tw + 36.0f;
    float bh = 36.0f;
    float bx = ((float)SCREEN_W - bw) * 0.5f;
    float by = (float)UI_FOOTER_Y - bh - 14.0f;

    vita2d_draw_rectangle(bx, by, bw, bh, COL_SURFACE_DARK);
    vita2d_draw_rectangle(bx, by, bw, 2.0f, COL_GREEN);
    ui_font_draw_cy(bx + 18.0f, by + bh * 0.5f, COL_WHITE, 14.0f, app->status_toast);
}

// Lectura unificada de Cruceta + Stick Analógico Izquierdo con auto-repeticion
static unsigned int read_nav_input(unsigned int *old_buttons, unsigned int *hold_dir, int *hold_frames) {
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    sceCtrlPeekBufferPositive(0, &pad, 1);

    unsigned int eff = pad.buttons;
    if (pad.lx < 64)  eff |= SCE_CTRL_LEFT;
    if (pad.lx > 192) eff |= SCE_CTRL_RIGHT;
    if (pad.ly < 64)  eff |= SCE_CTRL_UP;
    if (pad.ly > 192) eff |= SCE_CTRL_DOWN;

    unsigned int pressed = eff & ~(*old_buttons);
    *old_buttons = eff;

    const unsigned int dir_mask = SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT;
    unsigned int cur_dir = eff & dir_mask;

    if (cur_dir != 0 && cur_dir == *hold_dir) {
        (*hold_frames)++;
        if (*hold_frames > 22 && ((*hold_frames - 22) % 7 == 0)) {
            pressed |= cur_dir;
        }
    } else {
        *hold_dir = cur_dir;
        *hold_frames = 0;
    }

    return pressed;
}

static void handle_more_action(AppState *app, unsigned int pressed) {
    if (!(pressed & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_CROSS))) return;
    int left = (pressed & SCE_CTRL_LEFT) != 0;
    int changed = 0;
    switch (app->selected_index) {
        case ROW_QUALITY:
            if (left) app->settings.quality = (QualityPreset)(((int)app->settings.quality + QUALITY_COUNT - 1) % QUALITY_COUNT);
            else      app->settings.quality = (QualityPreset)(((int)app->settings.quality + 1) % QUALITY_COUNT);
            changed = 1;
            break;
        case ROW_LANG:
            if (left) app->settings.lang = (AppLang)(((int)app->settings.lang + LANG_COUNT - 1) % LANG_COUNT);
            else      app->settings.lang = (AppLang)(((int)app->settings.lang + 1) % LANG_COUNT);
            i18n_set_lang(app->settings.lang);
            changed = 1;
            break;
        case ROW_THEME:
            app->settings.theme = !app->settings.theme;
            theme_apply(app->settings.theme, app->settings.accent);
            changed = 1;
            break;
        case ROW_ACCENT:
            if (left) app->settings.accent = (app->settings.accent + ACCENT_COUNT - 1) % ACCENT_COUNT;
            else      app->settings.accent = (app->settings.accent + 1) % ACCENT_COUNT;
            theme_apply(app->settings.theme, app->settings.accent);
            changed = 1;
            break;
        case ROW_ACCOUNT:
            if (pressed & SCE_CTRL_CROSS) open_link_screen(app);
            break;
        case ROW_DROPS:
            if (pressed & SCE_CTRL_CROSS) open_drops_screen(app);
            break;
        case ROW_IMPORT:
            if ((pressed & SCE_CTRL_CROSS) && account_is_linked() && !follows_busy()) follows_fetch();
            break;
        case ROW_LOGOUT:
            if ((pressed & SCE_CTRL_CROSS) && account_is_linked()) {
                if (g_logout_armed > 0) {
                    g_logout_armed = 0;
                    account_unlink();
                    show_toast(app, i18n_get(STR_UNLINKED));
                } else {
                    g_logout_armed = 180;   // 3 s para confirmar
                }
            }
            break;
        case ROW_DEBUG:
            app->settings.debug_log = !app->settings.debug_log;
            kvita_logger_set_enabled(app->settings.debug_log);
            changed = 1;
            break;
        case ROW_CLEAR_HIST:
            if (!(pressed & SCE_CTRL_CROSS)) break;
            sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
            storage_clear_history(g_history, &g_hist_count);
            sceKernelUnlockLwMutex(&g_data_mutex, 1);
            show_toast(app, i18n_get(STR_CLEARED_OK));
            break;
        case ROW_CLEAR_CACHE:
            if (!(pressed & SCE_CTRL_CROSS)) break;
            avatar_cache_clear();
            img_cache_drop_pool(IMG_POOL_THUMB);
            img_cache_drop_pool(IMG_POOL_EMOTE);
            show_toast(app, i18n_get(STR_CLEARED_OK));
            break;
        default:
            break;
    }
    if (changed) save_settings(app);
}

// Toque corto en la pantalla frontal (menos de 0.4 s y sin arrastrar)
static int g_tap_x = 0, g_tap_y = 0;   // donde fue el ultimo toque (pixeles de pantalla)
static int g_swipe_steps = 0;
static int g_tap_long = 0;             // el ultimo toque fue largo (>= 0,4 s): acentos
static unsigned int g_touch_buttons = 0;   // botones pulsados tocando la pantalla (pie, etc.)
static int read_touch_tap(void) {
    static int down = 0;
    static SceUInt64 t0 = 0;
    static int x0 = 0, y0 = 0, moved = 0, anchor_y = 0;
    SceTouchData td;
    memset(&td, 0, sizeof(td));
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) < 0) return 0;

    if (td.reportNum > 0) {
        int x = td.report[0].x, y = td.report[0].y;
        if (!down) {
            down = 1;
            t0 = td.timeStamp;
            x0 = x;
            y0 = y;
            anchor_y = y;
            moved = 0;
        } else {
            if ((x - x0) * (x - x0) + (y - y0) * (y - y0) > 80 * 80) moved = 1;
            // Deslizar el dedo mueve la seleccion: un paso cada ~70 px de pantalla
            while (y - anchor_y > 140) { g_swipe_steps--; anchor_y += 140; }   // dedo hacia abajo = subir
            while (anchor_y - y > 140) { g_swipe_steps++; anchor_y -= 140; }
        }
        return 0;
    }
    if (down) {
        down = 0;
        if (!moved) {
            g_tap_x = x0 / 2;              // panel frontal 1920x1088 -> 960x544
            g_tap_y = y0 / 2;
            g_tap_long = (td.timeStamp - t0) >= 400000ULL;
            return 1;
        }
    }
    return 0;
}

// Panel trasero: esquinas superiores como L2 (izquierda) y R2 (derecha), donde descansan
// los indices. Solo cuenta al empezar el toque, y el resto del panel se ignora para que
// sujetar la consola no dispare nada.
#define KV_BTN_L2 0x04000000u
#define KV_BTN_R2 0x08000000u
static unsigned int read_rear_buttons(void) {
    static unsigned int held = 0;
    SceTouchData td;
    memset(&td, 0, sizeof(td));
    if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &td, 1) < 0) return 0;
    unsigned int now = 0;
    for (int i = 0; i < td.reportNum; i++) {
        int x = td.report[i].x, y = td.report[i].y;      // trasero: ~1920 x 890
        if (y < 380) {
            if (x < 640) now |= KV_BTN_L2;
            else if (x > 1280) now |= KV_BTN_R2;
        }
    }
    unsigned int pressed = now & ~held;
    held = now;
    return pressed;
}

static void handle_input(AppState *app, unsigned int pressed) {
    if (pressed == 0) return;

    // Pantallas de reproduccion: sin atajos globales (L1/R1/□)
    if (app->current_screen == SCR_LOADING) {
        if (pressed & SCE_CTRL_CIRCLE) leave_playback(app);
        return;
    }
    if (app->current_screen == SCR_VODS) {
        if (pressed & SCE_CTRL_SQUARE) {         // □ buscar, igual que en el resto de la app
            leave_playback(app);
            app->active_tab = TAB_SEARCH;
            g_open_search_next = 1;              // el teclado se abre en el siguiente frame
        } else if (pressed & SCE_CTRL_CIRCLE) {
            leave_playback(app);
        } else if (pressed & SCE_CTRL_TRIANGLE) {
            if (!vods_busy()) open_vods(app);
        } else if ((pressed & SCE_CTRL_UP) && g_vod_n > 0) {
            g_vod_sel = (g_vod_sel + g_vod_n - 1) % g_vod_n;
        } else if ((pressed & SCE_CTRL_DOWN) && g_vod_n > 0) {
            g_vod_sel = (g_vod_sel + 1) % g_vod_n;
        } else if ((pressed & SCE_CTRL_CROSS) && g_vod_sel < g_vod_n) {
            start_vod(app, &g_vods[g_vod_sel], 0);
        }
        return;
    }
    if (app->current_screen == SCR_PLAYER && g_pred_open) {
        // Panel de predicción: elegir opción, cantidad y apostar
        Prediction p;
        pred_get(&p);
        int nopt = p.valid ? p.n_out : 0;
        long long bal = p.balance;
        if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_LTRIGGER)) {
            g_pred_open = 0;
        } else if ((pressed & SCE_CTRL_UP) && g_pred_sel > 0) {
            g_pred_sel--;
        } else if ((pressed & SCE_CTRL_DOWN) && g_pred_sel < nopt - 1) {
            g_pred_sel++;
        } else if (pressed & SCE_CTRL_LEFT) {
            if (g_pred_amt_idx > 0) g_pred_amt_idx--;
        } else if (pressed & SCE_CTRL_RIGHT) {
            if (g_pred_amt_idx < pred_amount_count(bal) - 1) g_pred_amt_idx++;
        } else if (pressed & SCE_CTRL_CROSS) {
            if (p.valid && p.state == PRED_ACTIVE && !pred_vote_busy() && g_pred_sel < nopt) {
                long long amt = pred_amount_at(g_pred_amt_idx, bal);
                if (amt > 0) pred_vote(g_pred_sel, amt);
            }
        }
        return;
    }
    if (app->current_screen == SCR_PLAYER && g_play_is_vod) {
        // Video guardado: saltos con la cruceta (±1 min) y L/R (±5 min)
        int d = 0;
        if (pressed & SCE_CTRL_LEFT) d = -60;
        else if (pressed & SCE_CTRL_RIGHT) d = 60;
        else if (pressed & SCE_CTRL_LTRIGGER) d = -300;
        else if (pressed & SCE_CTRL_RTRIGGER) d = 300;
        if (d) { player_vod_seek(d); g_hud_ticks = 180; return; }
        if (pressed & SCE_CTRL_SQUARE) { g_hud_ticks = 180; return; }   // sin chat en los videos
    }
    if (app->current_screen == SCR_PLAYER) {
        if (pressed & SCE_CTRL_CIRCLE) {
            leave_playback(app);
        } else if (pressed & SCE_CTRL_CROSS) {
            player_set_paused(!player_is_paused());
            g_hud_ticks = 180;
        } else if (pressed & SCE_CTRL_TRIANGLE) {
            // Modo podcast: solo audio con salvapantallas (cuida las pantallas OLED)
            int ao = !player_is_audio_only();
            if (g_play_is_vod) {
                // En un VOD se reinicia desde el punto actual (reiniciar dentro de la sesion se colgaba)
                int pos = 0;
                player_vod_position(&pos, NULL);
                player_stop();
                player_start_vod(g_play_channel.slug, g_play_vod.id, pos, g_play_quality);
                player_set_audio_only(ao);
                app->current_screen = SCR_LOADING;
            } else {
                player_set_audio_only(ao);  // el chat sigue abierto si lo estaba (chat en modo podcast)
            }
            g_hud_ticks = 180;
        } else if (pressed & SCE_CTRL_SELECT) {
            // Calidad solo para este canal: 360 -> 480 -> 720 (se aplica al dejar de pulsar)
            int cur = (g_q_pending >= 0) ? g_q_pending : (int)g_play_quality;
            g_q_pending = (cur + 1) % QUALITY_COUNT;
            g_q_apply_at = sceKernelGetProcessTimeWide() + 1200000ULL;
            static const char *qn[3] = { "360p", "480p", "720p" };
            char t[96];
            snprintf(t, sizeof(t), i18n_get(STR_QUALITY_STREAM_FMT), qn[g_q_pending]);
            show_toast(app, t);
            g_hud_ticks = 180;
        } else if (pressed & SCE_CTRL_START) {
            // Temporizador de apagado
            int m = sleep_timer_cycle();
            if (m) {
                char t[96];
                snprintf(t, sizeof(t), i18n_get(STR_SLEEP_SET_FMT), m);
                show_toast(app, t);
            } else {
                show_toast(app, i18n_get(STR_SLEEP_OFF));
            }
            g_hud_ticks = 180;
        } else if ((pressed & SCE_CTRL_RTRIGGER) && g_chat_on) {
            // Escribir en el chat con la cuenta vinculada
            if (!account_is_linked()) show_toast(app, i18n_get(STR_CHAT_NEED_ACCOUNT));
            else {
                emotes_fetch(g_play_channel.slug);
                g_comp_open = 1;
                kb_open(KB_CHAT, g_comp_draft);       // teclado primero; la tecla :) abre los emotes
            }
            g_hud_ticks = 180;
        } else if (pressed & SCE_CTRL_LTRIGGER) {
            // Predicción del canal
            Prediction p;
            if (!account_is_linked()) show_toast(app, i18n_get(STR_CHAT_NEED_ACCOUNT));
            else if (pred_get(&p) && p.state != PRED_NONE) {
                g_pred_open = 1;
                if (g_pred_sel >= p.n_out) g_pred_sel = 0;
                if (p.voted) {
                    for (int i = 0; i < p.n_out; i++) if (!strcmp(p.out[i].id, p.vote_outcome)) g_pred_sel = i;
                }
                pred_poke();
            } else {
                show_toast(app, i18n_get(STR_PRED_NONE));
                pred_poke();
            }
            g_hud_ticks = 180;
        } else if (pressed & SCE_CTRL_SQUARE) {
            // Chat: video a la izquierda, mensajes a la derecha
            g_chat_on = !g_chat_on;
            if (g_chat_on) chat_start(g_play_channel.slug, g_play_channel.channel_id);
            else chat_stop();
            g_hud_ticks = 180;
        } else {
            g_hud_ticks = 180; // cualquier otro boton muestra el HUD
        }
        return;
    }
    if (app->current_screen == SCR_ERROR) {
        if ((pressed & SCE_CTRL_TRIANGLE) && !g_play_is_vod) {
            open_vods(app);                      // canal offline: ver sus videos guardados
        } else if (pressed & SCE_CTRL_CROSS) {
            start_playback(app, &g_play_channel);
        } else if (pressed & SCE_CTRL_SELECT) {
            // Reintentar con otra calidad (p. ej. si 720p no carga)
            g_play_quality = (QualityPreset)(((int)g_play_quality + QUALITY_COUNT - 1) % QUALITY_COUNT);
            start_playback(app, &g_play_channel);
        } else if (pressed & SCE_CTRL_CIRCLE) {
            leave_playback(app);
        }
        return;
    }

    if (app->current_screen == SCR_LINK) {
        if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_SELECT)) {
            back_to_settings(app, ROW_ACCOUNT);
        } else if ((pressed & SCE_CTRL_TRIANGLE) && account_is_linked()) {
            account_unlink();
            show_toast(app, i18n_get(STR_UNLINKED));
        }
        return;
    }
    if (app->current_screen == SCR_DROPS) {
        if (pressed & (SCE_CTRL_CIRCLE | SCE_CTRL_SELECT)) {
            back_to_settings(app, ROW_DROPS);
        } else if (pressed & SCE_CTRL_TRIANGLE) {
            if (account_is_linked()) drops_refresh();
        } else if (pressed & SCE_CTRL_CROSS) {
            if (g_drop_sel >= 0 && g_drop_sel < g_drop_n && g_drop_rows[g_drop_sel].claimable) {
                drops_claim(g_drop_sel);
            }
        } else if (pressed & SCE_CTRL_UP) {
            for (int i = g_drop_sel - 1; i >= 0; i--) if (!g_drop_rows[i].header) { g_drop_sel = i; break; }
        } else if (pressed & SCE_CTRL_DOWN) {
            for (int i = g_drop_sel + 1; i < g_drop_n; i++) if (!g_drop_rows[i].header) { g_drop_sel = i; break; }
        }
        return;
    }

    // SELECT: Ajustes (y de vuelta a Favoritos)
    if (pressed & SCE_CTRL_SELECT) {
        if (app->current_screen == SCR_MORE) go_home(app);
        else open_settings(app);
        return;
    }

    // Atajo global □ para abrir teclado del sistema
    if (pressed & SCE_CTRL_SQUARE) {
        app->active_tab = TAB_SEARCH;
        open_system_keyboard(app);
        return;
    }

    switch (app->current_screen) {
        case SCR_FAVORITES: {
            sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
            int fav_n = g_fav_count;
            if (pressed & SCE_CTRL_LTRIGGER) {
                app->fav_view = (app->fav_view == FAV_VIEW_GRID) ? FAV_VIEW_LIST : FAV_VIEW_GRID;
                save_settings(app);
                app->scroll_offset = 0;
            } else if (pressed & SCE_CTRL_RTRIGGER) {
                sceKernelUnlockLwMutex(&g_data_mutex, 1);
                manual_refresh(app);
                return;
            } else if (fav_n > 0) {
                int grid = (app->fav_view == FAV_VIEW_GRID);
                if (grid && (pressed & SCE_CTRL_LEFT)) {
                    if (app->selected_index > 0) app->selected_index--;
                } else if (grid && (pressed & SCE_CTRL_RIGHT)) {
                    if (app->selected_index < fav_n - 1) app->selected_index++;
                } else if (pressed & SCE_CTRL_UP) {
                    if (grid) {
                        if (app->selected_index >= GRID_COLS) app->selected_index -= GRID_COLS;
                    } else {
                        app->selected_index--;
                        if (app->selected_index < 0) app->selected_index = fav_n - 1;
                    }
                } else if (pressed & SCE_CTRL_DOWN) {
                    if (grid) {
                        int nx = app->selected_index + GRID_COLS;
                        int last_row = (fav_n - 1) / GRID_COLS;
                        if (nx < fav_n) app->selected_index = nx;
                        else if (app->selected_index / GRID_COLS < last_row) app->selected_index = fav_n - 1;
                    } else {
                        app->selected_index++;
                        if (app->selected_index >= fav_n) app->selected_index = 0;
                    }
                } else if (pressed & SCE_CTRL_TRIANGLE) {
                    storage_remove_favorite(g_favorites, &g_fav_count, app->selected_index);
                    if (app->selected_index >= g_fav_count && g_fav_count > 0) {
                        app->selected_index = g_fav_count - 1;
                    }
                } else if (pressed & SCE_CTRL_CROSS) {
                    ChannelInfo ch = g_favorites[app->selected_index];
                    sceKernelUnlockLwMutex(&g_data_mutex, 1);
                    start_playback(app, &ch);
                    return;
                }
            }
            sceKernelUnlockLwMutex(&g_data_mutex, 1);
            break;
        }

        case SCR_HISTORY: {
            sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
            int total = 1 + g_hist_count;
            if (pressed & SCE_CTRL_UP) {
                app->selected_index--;
                if (app->selected_index < 0) app->selected_index = total - 1;
            } else if (pressed & SCE_CTRL_DOWN) {
                app->selected_index++;
                if (app->selected_index >= total) app->selected_index = 0;
            } else if (pressed & SCE_CTRL_CROSS) {
                if (app->selected_index == 0) {
                    sceKernelUnlockLwMutex(&g_data_mutex, 1);
                    open_system_keyboard(app);
                    return;
                } else if (app->selected_index > 0 && app->selected_index - 1 < g_hist_count) {
                    char q[64];
                    snprintf(q, sizeof(q), "%s", g_history[app->selected_index - 1]);
                    sceKernelUnlockLwMutex(&g_data_mutex, 1);
                    start_search_query(app, q);
                    return;
                }
            } else if (pressed & SCE_CTRL_TRIANGLE) {
                if (app->selected_index > 0 && app->selected_index - 1 < g_hist_count) {
                    storage_remove_history(g_history, &g_hist_count, app->selected_index - 1);
                    if (app->selected_index >= 1 + g_hist_count) {
                        app->selected_index = g_hist_count;
                    }
                }
            } else if (pressed & SCE_CTRL_CIRCLE) {
                sceKernelUnlockLwMutex(&g_data_mutex, 1);
                go_home(app);
                return;
            }
            sceKernelUnlockLwMutex(&g_data_mutex, 1);
            break;
        }

        case SCR_RESULTS: {
            if (pressed & SCE_CTRL_CIRCLE) {
                app->current_screen = SCR_HISTORY;
                app->selected_index = 0;
                app->scroll_offset = 0;
                return;
            }
            if (app->search_busy) break;

            sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
            int res_n = g_res_count;
            if (res_n > 0) {
                if (pressed & SCE_CTRL_UP) {
                    app->selected_index--;
                    if (app->selected_index < 0) app->selected_index = res_n - 1;
                } else if (pressed & SCE_CTRL_DOWN) {
                    app->selected_index++;
                    if (app->selected_index >= res_n) app->selected_index = 0;
                } else if (pressed & SCE_CTRL_TRIANGLE) {
                    storage_toggle_favorite(g_favorites, &g_fav_count, MAX_FAVORITES, &g_results[app->selected_index]);
                    fav_sort_locked();
                } else if (pressed & SCE_CTRL_CROSS) {
                    ChannelInfo ch = g_results[app->selected_index];
                    sceKernelUnlockLwMutex(&g_data_mutex, 1);
                    start_playback(app, &ch);
                    return;
                }
            }
            sceKernelUnlockLwMutex(&g_data_mutex, 1);
            break;
        }

        case SCR_MORE: {
            if (pressed & SCE_CTRL_UP) {
                app->selected_index--;
                if (app->selected_index < 0) app->selected_index = MORE_ROWS - 1;
                g_logout_armed = 0;
            } else if (pressed & SCE_CTRL_DOWN) {
                app->selected_index++;
                if (app->selected_index > MORE_ROWS - 1) app->selected_index = 0;
                g_logout_armed = 0;
            } else if (pressed & SCE_CTRL_CIRCLE) {
                go_home(app);
            } else {
                handle_more_action(app, pressed);
            }
            break;
        }

        default:
            break;
    }
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);

    ensure_data_dirs();
    sceKernelCreateLwMutex(&g_data_mutex, "KVitaDataMutex", 0, 0, NULL);

    SceAppUtilInitParam init_param;
    SceAppUtilBootParam boot_param;
    memset(&init_param, 0, sizeof(init_param));
    memset(&boot_param, 0, sizeof(boot_param));
    sceAppUtilInit(&init_param, &boot_param);
    sceCommonDialogSetConfigParam(&(SceCommonDialogConfigParam){0});

    vita2d_init();
    vita2d_set_clear_color(COL_BG);
    vita2d_set_vblank_wait(1);

    AppState app;
    memset(&app, 0, sizeof(app));
    app.active_tab            = TAB_FAVORITES;
    app.current_screen        = SCR_FAVORITES;
    app.prev_screen           = SCR_FAVORITES;
    app.settings.quality      = QUALITY_480;
    app.settings.lang         = LANG_ESP;
    app.settings.debug_log    = 0;
    app.settings.theme        = 0;
    app.settings.accent       = ACCENT_GREEN;
    app.running               = 1;

    storage_migrate_legacy();
    storage_load_settings(&app.settings);
    app.fav_view = app.settings.fav_view ? FAV_VIEW_GRID : FAV_VIEW_LIST;
    theme_apply(app.settings.theme, app.settings.accent);

    i18n_set_lang(app.settings.lang);
    kvita_logger_init(app.settings.debug_log);
    ui_font_init();

    kick_net_init();
    avatar_cache_init();
    img_cache_init();
    player_init();

    account_init();
    account_refresh_profile();     // foto/usuario al dia (sin bloquear el arranque)
    g_fav_count  = storage_load_favorites(g_favorites, MAX_FAVORITES);
    fav_sort_locked();
    g_hist_count = storage_load_history(g_history, MAX_HISTORY);
    if (g_fav_count > 0) {
        trigger_favorites_refresh();
    }

    unsigned int old_buttons = 0;
    unsigned int hold_dir = 0;
    int hold_frames = 0;

    while (app.running) {
        // Sincronizar estado de busqueda en segundo plano
        if (app.search_busy && !g_search_running) {
            app.search_busy = 0;
            app.search_err = g_search_err;
        }

        // Subir texturas de avatares / miniaturas / emotes ya decodificadas
        avatar_cache_tick();
        img_cache_tick();
        chat_tick();

        // Resultados en segundo plano de la cuenta (chat enviado / drop reclamado)
        {
            int cr = account_chat_poll();
            if (cr == 1) show_toast(&app, i18n_get(STR_CHAT_SENT));
            else if (cr == CHAT_SEND_FOLLOWERS_ONLY) show_toast(&app, i18n_get(STR_CHAT_ERR_FOLLOWERS));
            else if (cr == CHAT_SEND_SUBS_ONLY)      show_toast(&app, i18n_get(STR_CHAT_ERR_SUBS));
            else if (cr == CHAT_SEND_SLOW_MODE)      show_toast(&app, i18n_get(STR_CHAT_ERR_SLOW));
            else if (cr == CHAT_SEND_BANNED)         show_toast(&app, i18n_get(STR_CHAT_ERR_BANNED));
            else if (cr == CHAT_SEND_EMOTES_ONLY)    show_toast(&app, i18n_get(STR_CHAT_ERR_EMOTES));
            else if (cr < 0) {
                char t[96];
                snprintf(t, sizeof(t), i18n_get(STR_CHAT_SEND_ERR_FMT), cr);
                show_toast(&app, t);
            }
            int dr = drops_claim_poll();
            if (dr == 1) show_toast(&app, i18n_get(STR_DROPS_CLAIM_OK));
            else if (dr < 0) {
                char t[96];
                snprintf(t, sizeof(t), i18n_get(STR_DROPS_CLAIM_ERR_FMT), dr);
                show_toast(&app, t);
            }
            char pm[96];
            int pr = pred_vote_poll(pm, sizeof(pm));
            if (pr == 1) show_toast(&app, i18n_get(STR_PRED_OK));
            else if (pr < 0) {
                char t[160];
                if (pm[0]) snprintf(t, sizeof(t), "%s (%d)", pm, pr);
                else snprintf(t, sizeof(t), i18n_get(STR_PRED_ERR_FMT), pr);
                show_toast(&app, t);
            }
            if (g_vods_pending && !vods_busy()) {
                g_vod_n = vods_get(g_vods, VODS_MAX);
                g_vods_pending = 0;
                if (g_vod_sel >= g_vod_n) g_vod_sel = 0;
            }
            // Canales seguidos importados a Favoritos
            {
                static ChannelInfo fl[FOLLOWS_MAX];
                int done = 0;
                int fn = follows_poll(fl, FOLLOWS_MAX, &done);
                if (done) {
                    if (fn < 0) {
                        char t[96];
                        snprintf(t, sizeof(t), i18n_get(STR_IMPORT_ERR_FMT), fn);
                        show_toast(&app, t);
                    } else {
                        int added = 0;
                        sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
                        for (int i = 0; i < fn && g_fav_count < MAX_FAVORITES; i++) {
                            if (storage_find_favorite(g_favorites, g_fav_count, fl[i].slug) >= 0) continue;
                            g_favorites[g_fav_count++] = fl[i];
                            added++;
                        }
                        if (added) { fav_sort_locked(); storage_save_favorites(g_favorites, g_fav_count); }
                        sceKernelUnlockLwMutex(&g_data_mutex, 1);
                        char t[96];
                        if (fn == 0) snprintf(t, sizeof(t), "%s", i18n_get(STR_IMPORT_NONE));
                        else snprintf(t, sizeof(t), i18n_get(STR_IMPORT_OK_FMT), added);
                        show_toast(&app, t);
                        if (added) trigger_favorites_refresh();
                    }
                }
            }
            // "X esta en directo" + actualizacion automatica de Favoritos cada 3 minutos
            if (g_live_note_n > 0 && app.toast_ticks == 0) {
                sceKernelLockLwMutex(&g_data_mutex, 1, NULL);
                char who[64];
                snprintf(who, sizeof(who), "%s", g_live_notes[0]);
                for (int i = 1; i < g_live_note_n; i++) memcpy(g_live_notes[i - 1], g_live_notes[i], 64);
                g_live_note_n--;
                sceKernelUnlockLwMutex(&g_data_mutex, 1);
                char t[128];
                snprintf(t, sizeof(t), i18n_get(STR_NOW_LIVE_FMT), who);
                show_toast(&app, t);
            }
            {
                SceUInt64 nowt = sceKernelGetProcessTimeWide();
                if (g_next_auto_refresh == 0) g_next_auto_refresh = nowt + 180000000ULL;
                if (nowt >= g_next_auto_refresh) {
                    g_next_auto_refresh = nowt + 180000000ULL;
                    if (!app.ime_active) trigger_favorites_refresh();
                }
            }
            // Calidad elegida con SELECT dentro del directo
            if (g_q_pending >= 0 && sceKernelGetProcessTimeWide() >= g_q_apply_at) {
                if (app.current_screen == SCR_PLAYER || app.current_screen == SCR_LOADING) apply_stream_quality(&app);
                else g_q_pending = -1;
            }
            // Temporizador de apagado: detener el directo
            if (sleep_timer_expired() && (app.current_screen == SCR_PLAYER || app.current_screen == SCR_LOADING)) {
                leave_playback(&app);
                show_toast(&app, i18n_get(STR_SLEEP_DONE));
            }
            // Aviso cuando el canal abre una predicción nueva
            if (app.current_screen == SCR_PLAYER && (g_frame_counter % 30) == 0) {
                Prediction p;
                if (pred_get(&p) && p.state == PRED_ACTIVE && p.id[0] && strcmp(p.id, g_pred_seen_id) != 0) {
                    if (g_pred_seen_id[0] || !p.voted) {
                        if (!g_pred_open) show_toast(&app, i18n_get(STR_PRED_NEW));
                    }
                    snprintf(g_pred_seen_id, sizeof(g_pred_seen_id), "%s", p.id);
                }
            }
            if (app.current_screen == SCR_DROPS) {
                int had = g_drop_n;
                g_drop_n = drops_rows(g_drop_rows, DROPS_MAX_ROWS);
                if (g_drop_n > 0 && (had == 0 || g_drop_sel >= g_drop_n || g_drop_rows[g_drop_sel].header)) g_drop_sel = first_reward_row();
            }
        }

        // Reproductor: lanzar sesion pendiente / subir el frame que toca
        g_frame_counter++;
        player_tick();
        {
            PlayerState pst = player_get_state();
            if (app.current_screen == SCR_LOADING) {
                if (pst == PLAYER_PLAYING) {
                    app.current_screen = SCR_PLAYER;
                    g_hud_ticks = 180; // HUD visible 3 s al empezar
                } else if (pst == PLAYER_ERROR) {
                    app.current_screen = SCR_ERROR;
                }
            } else if (app.current_screen == SCR_PLAYER) {
                if (pst == PLAYER_ERROR) {
                    app.current_screen = SCR_ERROR;
                }
                // VOD: aplicar el salto cuando dejas de pulsar (reinicia el video en ese punto)
                int seek_to = 0;
                if (g_play_is_vod && player_vod_take_pending(&seek_to)) {
                    kvita_log("VOD: salto a %d s", seek_to);
                    int ao = player_is_audio_only();
                    player_stop();
                    player_start_vod(g_play_channel.slug, g_play_vod.id, seek_to, g_play_quality);
                    player_set_audio_only(ao);
                    app.current_screen = SCR_LOADING;
                }
                if (g_hud_ticks > 0 && !player_is_paused()) g_hud_ticks--;
                // Toque SOBRE EL VIDEO: pausa / reanuda. Fuera del video (chat, barras) o con un
                // panel abierto (emotes, prediccion, teclado) solo muestra el HUD.
                if (!kb_is_open() && read_touch_tap()) {
                    unsigned int tb = 0;
                    if (ui_hit_test(g_tap_x, g_tap_y, NULL, &tb) && tb) {   // aviso del pie: como el boton
                        g_touch_buttons |= tb;
                    } else {
                    int on_video = g_chat_on ? (g_tap_x < 640 && g_tap_y > 60 && g_tap_y < 470)
                                             : (g_tap_y > 50 && g_tap_y < 480);
                    if (on_video && !app.ime_active && !g_pred_open && !g_comp_open)
                        player_set_paused(!player_is_paused());
                    }
                    g_hud_ticks = 180;
                }
                // Evitar que la pantalla se atenue o la consola se suspenda viendo un directo
                if ((g_frame_counter % 60) == 0) sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            }
        }

        unsigned int pressed = read_nav_input(&old_buttons, &hold_dir, &hold_frames);
        pressed |= g_touch_buttons;
        g_touch_buttons = 0;
        unsigned int rear = read_rear_buttons();

        // Teclado propio abierto: recibe todos los botones y toques
        if (kb_is_open()) {
            if (rear & KV_BTN_L2) pressed |= SCE_CTRL_LTRIGGER;
            if (rear & KV_BTN_R2) pressed |= SCE_CTRL_RTRIGGER;
            rear = 0;
            int kr = KB_NONE;
            if (read_touch_tap()) {
                int hi = -1;
                unsigned int hb = 0;
                if (ui_hit_test(g_tap_x, g_tap_y, &hi, &hb)) {
                    if (hb) pressed |= hb;
                    else if (hi >= KB_HIT_BASE) kr = kb_tap(hi, g_tap_long);
                }
            }
            g_swipe_steps = 0;
            if (kr == KB_NONE) kr = kb_input(pressed, old_buttons);
            pressed = 0;
            if (kb_mode() == KB_CHAT) {
                snprintf(g_comp_draft, sizeof(g_comp_draft), "%s", kb_text());   // el borrador se conserva
                if (kr == KB_CANCEL) g_comp_open = 0;
                if (kr == KB_SUBMIT && g_comp_draft[0]) {
                    if (account_chat_busy()) show_toast(&app, i18n_get(STR_CHAT_SENDING));
                    else {
                        char conv[512];
                        emotes_replace_names(g_comp_draft, conv, sizeof(conv));   // "KEKW" -> emote
                        trim_spaces(conv);
                        account_chat_send(g_play_channel.slug, conv);
                        show_toast(&app, i18n_get(STR_CHAT_SENDING));
                        g_comp_draft[0] = 0;
                        kb_set_text("");
                        kb_close();
                        g_comp_open = 0;
                    }
                }
            } else if (kr == KB_SUBMIT) {
                char q[64];
                snprintf(q, sizeof(q), "%s", kb_text());
                trim_spaces(q);
                kb_close();
                if (q[0]) start_search_query(&app, q);
            }
        }

        // Pantalla tactil fuera del reproductor: tocar una tarjeta/fila la abre, tocar un aviso
        // del pie equivale a su boton, y deslizar mueve la seleccion
        if (!app.ime_active && app.current_screen != SCR_PLAYER) {
            if (read_touch_tap()) {
                int hi = -1;
                unsigned int hb = 0;
                if (ui_hit_test(g_tap_x, g_tap_y, &hi, &hb)) {
                    if (hb) pressed |= hb;
                    else if (hi >= 0) {
                        if (app.current_screen == SCR_VODS) g_vod_sel = hi;
                        else app.selected_index = hi;
                        pressed |= SCE_CTRL_CROSS;
                    }
                }
            }
            while (g_swipe_steps > 0) { handle_input(&app, SCE_CTRL_DOWN); g_swipe_steps--; }
            while (g_swipe_steps < 0) { handle_input(&app, SCE_CTRL_UP); g_swipe_steps++; }
        } else {
            g_swipe_steps = 0;
        }

        // Panel trasero (L2 / R2)
        if (rear && !app.ime_active) {
            int l2 = (rear & KV_BTN_L2) != 0, r2 = (rear & KV_BTN_R2) != 0;
            if (app.current_screen == SCR_PLAYER) {
                if (g_comp_open) {                         // emotes: cambiar de pestana
                    if (l2) pressed |= SCE_CTRL_LTRIGGER;
                    if (r2) pressed |= SCE_CTRL_RTRIGGER;
                } else if (g_play_is_vod) {                // VOD: -/+ 1 minuto
                    if (l2) pressed |= SCE_CTRL_LEFT;
                    if (r2) pressed |= SCE_CTRL_RIGHT;
                } else {                                   // directo: L2 chat, R2 escribir
                    if (l2) pressed |= SCE_CTRL_SQUARE;
                    if (r2) {
                        if (!g_chat_on) handle_input(&app, SCE_CTRL_SQUARE);
                        pressed |= SCE_CTRL_RTRIGGER;
                    }
                }
            } else {                                       // listas: pagina arriba / abajo
                for (int k = 0; k < 3; k++) handle_input(&app, l2 ? SCE_CTRL_UP : SCE_CTRL_DOWN);
            }
        }
        // Diagnostico: estado cada 20 s fuera del reproductor (para rastrear bloqueos)
        if ((g_frame_counter % 1200) == 0 && app.current_screen != SCR_PLAYER)
            kvita_log("estado: pantalla %d, teclado %d, tab %d", app.current_screen, app.ime_active, app.active_tab);
        if (g_open_search_next && !app.ime_active) {
            g_open_search_next = 0;
            pressed = 0;
            open_system_keyboard(&app);
        }
        if (!app.ime_active) {
            handle_input(&app, pressed);
        } else {
            // Si el teclado no llego a abrirse o ya se cerro sin avisar, no dejar la app bloqueada
            static int ime_none_frames = 0;
            if (sceImeDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_NONE) {
                if (++ime_none_frames > 30) {
                    kvita_log("IME: el teclado no estaba abierto, se libera la entrada");
                    sceImeDialogTerm();
                    app.ime_active = 0;
                    g_ime_purpose = IME_PURPOSE_SEARCH;
                    ime_none_frames = 0;
                }
            } else {
                ime_none_frames = 0;
            }
            if (app.ime_active && sceImeDialogGetStatus() == SCE_COMMON_DIALOG_STATUS_FINISHED) {
                SceImeDialogResult res;
                memset(&res, 0, sizeof(res));
                sceImeDialogGetResult(&res);

                char typed_query[640] = "";
                if (res.button == SCE_IME_DIALOG_BUTTON_ENTER) {
                    utf16_to_utf8(g_ime_input, typed_query, sizeof(typed_query));
                    trim_spaces(typed_query);
                }

                sceImeDialogTerm();
                app.ime_active = 0;
                if (!typed_query[0]) kvita_log("IME: cerrado sin texto (pantalla %d)", app.current_screen);

                if (typed_query[0]) {
                    if (g_ime_purpose == IME_PURPOSE_CHAT) {
                        if (app.current_screen == SCR_PLAYER && g_comp_open) {
                            char conv[512];
                            emotes_replace_names(typed_query, conv, sizeof(conv));   // "KEKW" -> emote
                            comp_append(conv);
                        } else if (app.current_screen == SCR_PLAYER) {
                            account_chat_send(g_play_channel.slug, typed_query);
                            show_toast(&app, i18n_get(STR_CHAT_SENDING));
                        }
                    } else {
                        typed_query[63] = 0;
                        start_search_query(&app, typed_query);
                    }
                }
                g_ime_purpose = IME_PURPOSE_SEARCH;
            }
        }

        // El reproductor (carga, video, chat, error) siempre en oscuro
        int dark_screen = (app.current_screen == SCR_LOADING || app.current_screen == SCR_PLAYER ||
                           app.current_screen == SCR_ERROR);
        if (dark_screen) theme_push_dark();
        if (g_logout_armed > 0) g_logout_armed--;
        if (app.current_screen == SCR_MORE) {
            if (app.selected_index < g_more_top) g_more_top = app.selected_index;
            if (app.selected_index >= g_more_top + MORE_VISIBLE) g_more_top = app.selected_index - MORE_VISIBLE + 1;
        }

        vita2d_set_clear_color(COL_BG);
        vita2d_start_drawing();
        ui_hits_begin();
        vita2d_clear_screen();

        if (app.ime_active && g_ime_purpose == IME_PURPOSE_SEARCH) {
            render_ime_backdrop();     // escribir en el chat: el teclado va encima del directo
        } else {
            switch (app.current_screen) {
                case SCR_FAVORITES:
                    render_favorites_screen(&app);
                    break;
                case SCR_HISTORY:
                    render_history_screen(&app);
                    break;
                case SCR_RESULTS:
                    render_results_screen(&app);
                    break;
                case SCR_MORE:
                    render_more_screen(&app);
                    break;
                case SCR_LOADING:
                    ui_render_loading(&g_play_channel, player_get_state(), g_frame_counter);
                    break;
                case SCR_PLAYER:
                    if (g_chat_on) ui_render_chat_mode(&g_play_channel, g_hud_ticks > 0, g_frame_counter);
                    else ui_render_player(&g_play_channel, g_hud_ticks > 0, g_frame_counter);
                    if (g_pred_open) {
                        Prediction p;
                        pred_get(&p);
                        if (g_pred_amt_idx >= pred_amount_count(p.balance)) g_pred_amt_idx = pred_amount_count(p.balance) - 1;
                        ui_render_pred_panel(&p, g_pred_sel, pred_amount_at(g_pred_amt_idx, p.balance),
                                             pred_vote_busy(), g_frame_counter);
                    }
                    if (g_comp_open) { ui_hits_clear(); kb_render(account_chat_busy(), g_frame_counter); }
                    break;
                case SCR_ERROR:
                    ui_render_error(!g_play_is_vod);
                    break;
                case SCR_LINK: {
                    char url[64];
                    link_server_url(url, sizeof(url));
                    ui_render_link_screen(url, g_link_err, g_frame_counter);
                    break;
                }
                case SCR_DROPS:
                    ui_render_drops_screen(g_drop_rows, g_drop_n, g_drop_sel, g_frame_counter);
                    break;
                case SCR_VODS: {
                    const char *nm = g_play_channel.username[0] ? g_play_channel.username : g_play_channel.slug;
                    ui_render_vods_screen(nm, g_vods, g_vods_pending ? 0 : g_vod_n, g_vod_sel, g_frame_counter);
                    break;
                }
                default:
                    render_favorites_screen(&app);
                    break;
            }
            // Teclado de busqueda: encima de la pantalla actual (el del chat lo dibuja el reproductor)
            if (kb_is_open() && kb_mode() == KB_SEARCH) { ui_hits_clear(); kb_render(0, g_frame_counter); }
            render_toast(&app);
        }

        vita2d_end_drawing();
        vita2d_common_dialog_update();
        vita2d_swap_buffers();
        if (dark_screen) theme_pop();
    }

    chat_stop();
    drops_watch_stop();
    pred_stop();
    link_server_stop();
    player_fini();
    img_cache_fini();
    avatar_cache_fini();
    ui_font_fini();
    vita2d_fini();
    kick_net_term();
    sceKernelDeleteLwMutex(&g_data_mutex);
    sceAppUtilShutdown();
    sceKernelExitProcess(0);
    return 0;
}
