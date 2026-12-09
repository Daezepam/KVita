#include "logger.h"
#include "app_config.h"

#include <psp2/rtc.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static int   g_log_enabled = 0;
static char  g_err_code[32] = "E-UNKNOWN";
static StrId g_err_summary = STR_ERR_OFFLINE_OR_NET;
static char  g_err_detail[512] = "";

void kvita_logger_init(int enabled) {
    g_log_enabled = enabled ? 1 : 0;
}

void kvita_logger_set_enabled(int enabled) {
    g_log_enabled = enabled ? 1 : 0;
}

int kvita_logger_is_enabled(void) {
    return g_log_enabled;
}

void kvita_log(const char *fmt, ...) {
    if (!g_log_enabled || !fmt) return;

    SceDateTime time;
    memset(&time, 0, sizeof(time));
    sceRtcGetCurrentClockLocalTime(&time);

    FILE *f = fopen(LOG_FILE, "a");
    if (!f) return;

    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] ",
            sceRtcGetYear(&time), sceRtcGetMonth(&time), sceRtcGetDay(&time),
            sceRtcGetHour(&time), sceRtcGetMinute(&time), sceRtcGetSecond(&time));

    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);

    fprintf(f, "\n");
    fclose(f);
}

void kvita_set_last_error(const char *code, StrId summary_id, const char *tech_detail) {
    if (code && code[0]) {
        snprintf(g_err_code, sizeof(g_err_code), "%s", code);
    } else {
        snprintf(g_err_code, sizeof(g_err_code), "E-UNKNOWN");
    }
    g_err_summary = summary_id;
    if (tech_detail && tech_detail[0]) {
        snprintf(g_err_detail, sizeof(g_err_detail), "%s", tech_detail);
    } else {
        g_err_detail[0] = '\0';
    }
    kvita_log("ERROR [%s]: %s", g_err_code, g_err_detail[0] ? g_err_detail : i18n_get(summary_id));
}

const char *kvita_get_last_error_code(void) {
    return g_err_code;
}

StrId kvita_get_last_error_summary(void) {
    return g_err_summary;
}

const char *kvita_get_last_error_detail(void) {
    return g_err_detail;
}
