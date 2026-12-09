#include "sleep_timer.h"

#include <psp2/kernel/processmgr.h>

static const int k_steps[] = { 0, 15, 30, 60, 90 };
static int g_step = 0;
static SceUInt64 g_end_us = 0;

static SceUInt64 now_us(void) { return sceKernelGetProcessTimeWide(); }

int sleep_timer_cycle(void) {
    g_step = (g_step + 1) % (int)(sizeof(k_steps) / sizeof(k_steps[0]));
    int m = k_steps[g_step];
    g_end_us = m ? now_us() + (SceUInt64)m * 60ULL * 1000000ULL : 0;
    return m;
}

void sleep_timer_off(void) {
    g_step = 0;
    g_end_us = 0;
}

int sleep_timer_remaining(void) {
    if (!g_end_us) return 0;
    SceUInt64 n = now_us();
    if (n >= g_end_us) return 0;
    return (int)((g_end_us - n + 999999ULL) / 1000000ULL);
}

int sleep_timer_expired(void) {
    if (!g_end_us) return 0;
    if (now_us() < g_end_us) return 0;
    sleep_timer_off();
    return 1;
}
