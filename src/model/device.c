/* nvtop4win - model/device.c : adapter container helpers. */
#include "model.h"

#include <stdlib.h>
#include <string.h>

history *adapter_history(adapter *ad, metric_id m)
{
    if (m < 0 || m >= MET_COUNT) return NULL;
    if (!ad->hist[m].pts) history_init(&ad->hist[m], GCM_HIST_CAP);
    return &ad->hist[m];
}

void adapter_history_reset(adapter *ad)
{
    int i;
    for (i = 0; i < MET_COUNT; i++) history_clear(&ad->hist[i]);
}

void adapter_free(adapter *ad)
{
    int i;
    for (i = 0; i < MET_COUNT; i++) history_free(&ad->hist[i]);
    memset(ad, 0, sizeof(*ad));
}

int adapter_series_add(adapter *ad, metric_id m)
{
    int i;
    if (ad->nseries >= GCM_MAX_SERIES) return -1;
    for (i = 0; i < ad->nseries; i++)
        if (ad->series[i] == m) return i;
    ad->series[ad->nseries] = m;
    ad->nseries++;
    return ad->nseries - 1;
}

int adapter_series_remove(adapter *ad, metric_id m)
{
    int i, j;
    for (i = 0; i < ad->nseries; i++) {
        if (ad->series[i] == m) {
            for (j = i; j < ad->nseries - 1; j++) {
                ad->series[j] = ad->series[j + 1];
                ad->series_color[j] = ad->series_color[j + 1];
            }
            ad->nseries--;
            return i;
        }
    }
    return -1;
}

bool adapter_has_series(const adapter *ad, metric_id m)
{
    int i;
    for (i = 0; i < ad->nseries; i++)
        if (ad->series[i] == m) return true;
    return false;
}
