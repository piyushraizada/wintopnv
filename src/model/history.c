/* nvtop4win - model/history.c : time-sized ring buffers. */
#include "model.h"

#include <stdlib.h>

void history_init(history *h, int cap)
{
    if (h->pts) return;
    if (cap < 2) cap = 2;
    h->pts = (hist_pt *)calloc((size_t)cap, sizeof(hist_pt));
    h->cap = h->pts ? cap : 0;
    h->head = 0;
    h->count = 0;
}

void history_free(history *h)
{
    free(h->pts);
    h->pts = NULL;
    h->cap = h->head = h->count = 0;
}

void history_clear(history *h)
{
    h->head = 0;
    h->count = 0;
}

void history_push(history *h, gcm_time t, double v, bool valid)
{
    int idx;
    if (!h->pts || h->cap <= 0) return;
    if (h->count == h->cap) {
        h->head = (h->head + 1) % h->cap;
        h->count--;
    }
    idx = (h->head + h->count) % h->cap;
    h->pts[idx].t = t;
    h->pts[idx].v = v;
    h->pts[idx].valid = valid;
    h->count++;
}

void history_trim(history *h, gcm_time now)
{
    if (!h->pts) return;
    while (h->count > 0) {
        const hist_pt *p = &h->pts[h->head];
        if (gcmt_diff_ns(now, p->t) <= GCM_HIST_WINDOW_NS)
            break;
        h->head = (h->head + 1) % h->cap;
        h->count--;
    }
}

const hist_pt *history_at(const history *h, int i)
{
    if (!h->pts || i < 0 || i >= h->count) return NULL;
    return &h->pts[(h->head + i) % h->cap];
}
