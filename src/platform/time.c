/* nvtop4win - platform/time.c : one monotonic clock. */
#include "platform.h"

static int64_t g_freq = 0;

static void ensure_freq(void)
{
    LARGE_INTEGER f;
    if (g_freq) return;
    if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) {
        g_freq = 1000;
        return;
    }
    g_freq = f.QuadPart;
}

gcm_time plat_now(void)
{
    LARGE_INTEGER c;
    int64_t ns;
    ensure_freq();
    QueryPerformanceCounter(&c);
    ns = (int64_t)((double)c.QuadPart * 1e9 / (double)g_freq);
    return gcmt_from_ns(ns);
}

void plat_sleep_ms(int ms)
{
    if (ms > 0) Sleep((DWORD)ms);
}
