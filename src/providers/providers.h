/* nvtop4win - providers: WDDM (DXGI + PDH), required tier. */
#ifndef GCM_PROVIDERS_H
#define GCM_PROVIDERS_H

#include <windows.h>
#include "../model/model.h"
#include "../platform/platform.h"

typedef struct wddm_state wddm_state;

wddm_state *wddm_create(void);
void        wddm_destroy(wddm_state *w);
int         wddm_enum_adapters(adapter *out, int max);
bool        wddm_collect(wddm_state *w, adapter *ads, int nad,
                         proc_rec *recs, int max_recs, int *nrecs);
bool        wddm_pdh_ok(const wddm_state *w);
void        wddm_rebuild(wddm_state *w);

/* optional tier 2: NVML, then nvidia-smi, then nothing */
typedef struct tier2 tier2;

tier2 *t2_create(int mode, adapter *ads, int nad);
void   t2_destroy(tier2 *t);
void   t2_apply(tier2 *t, adapter *ads, int nad, gcm_time now);
bool   t2_active(const tier2 *t);
int    t2_mode(const tier2 *t);
bool   t2_take_message(tier2 *t, WCHAR *out, size_t n);
bool   t2_process_util(tier2 *t, uint32_t pid, gcm_time now, double *out);

/* Pair vendor rows with adapters by name ordinal: the k-th adapter carrying a
   name takes the k-th row carrying that name, so identical cards stay apart.
   map[r] = adapter index for row r, or -1 when no adapter answers to it. */
void   gcm_match_rows(const char *const *ad_names, int nad,
                      const char *const *row_names, int nrows, int *map);

#endif /* GCM_PROVIDERS_H */
