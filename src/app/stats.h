/* wintopnv - stats panel: a label/value list (Task Manager GPU page style)
   drawn from the sampler model under its lock. */
#ifndef WTP_STATS_H
#define WTP_STATS_H

#include <windows.h>
#include "sampler.h"

void stats_register(HINSTANCE hinst);
HWND stats_create(HINSTANCE hinst, HWND parent, int id);
void stats_set_source(HWND hwnd, sampler *sm, int dev_idx);

#endif /* WTP_STATS_H */
