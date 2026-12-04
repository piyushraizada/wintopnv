/* wintopnv - sampler: worker thread that fills adapters, histories and the
   process table. The UI reads everything under sampler_lock(); the sampler
   thread never touches windows other than posting WM_APP_SAMPLE. */
#ifndef WTP_SAMPLER_H
#define WTP_SAMPLER_H

#include <windows.h>
#include "../model/model.h"
#include "../providers/providers.h"
#include "../platform/platform.h"

#define WM_APP_SAMPLE (WM_APP + 1)

#define WTP_VRAM_HIST_CAP 2400   /* 1 s samples, 40 min */

typedef struct {
    adapter ads[GCM_MAX_ADAPTERS];
    int     nad;
    history vram_hist[GCM_MAX_ADAPTERS];  /* dedicated bytes used, per adapter */
    proc_table table;
    int     interval_ms;
    bool    estimate_compute;

    /* private to the sampler thread (valid until sampler_stop joins it) */
    wddm_state *wddm;
    tier2      *t2;
    HANDLE      stop_ev;
    HANDLE      thread;
    HWND        sink;

    CRITICAL_SECTION cs;
    volatile LONG tick;
    volatile bool fatal;
} sampler;

/* Starts the worker thread. s->interval_ms and s->estimate_compute must be
   set before the call. Returns false when the sampler could not start. */
bool sampler_start(sampler *s, HWND sink, int interval_ms, bool estimate);
void sampler_stop(sampler *s);
void sampler_set_interval(sampler *s, int ms);

void sampler_lock(const sampler *s);
void sampler_unlock(const sampler *s);

/* Headless contract: sample for ~3 intervals, write a UTF-8 JSON summary to
   path (wide), destroy the sampler. Returns 0 on success. */
int sampler_dump(const wchar_t *path);

#endif /* WTP_SAMPLER_H */
