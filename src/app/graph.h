/* wintopnv - graph control: Task Manager style filled history chart with a
   0..100 % fixed scale or a bytes scale, grid lines and a caption. The paint
   handler snapshots the visible history under the sampler lock. */
#ifndef WTP_GRAPH_H
#define WTP_GRAPH_H

#include <windows.h>
#include "sampler.h"

typedef enum { GRAPH_PCT = 0, GRAPH_BYTES = 1 } graph_kind;

#define GRAPH_WINDOW_NS (60LL * 1000000000LL)   /* 60 s like Task Manager */

void graph_register(HINSTANCE hinst);

/* Creates a graph. dev_idx is the adapter index; kind selects percent or
   bytes. dev_idx and kind can be changed later with graph_set_source. */
HWND graph_create(HINSTANCE hinst, HWND parent, int id, graph_kind kind);
void graph_set_source(HWND hwnd, sampler *sm, int dev_idx, graph_kind kind);

#endif /* WTP_GRAPH_H */
