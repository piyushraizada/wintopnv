/* nvtop4win - providers/wddm.c : DXGI adapter discovery + PDH counters. */
#include "providers.h"

#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_RECS 256
#define MAX_INST_TOKENS 24

struct wddm_state {
    PDH_HQUERY q;
    PDH_HCOUNTER h_eng, h_adp, h_prc;
    bool built;
    bool pdh_ok;
    bool have_baseline;
    int zero_runs;
    PDH_FMT_COUNTERVALUE_ITEM_W *eng, *adp, *prc;
    DWORD eng_cap, adp_cap, prc_cap;
};

static const GUID IID_IDXGIDevice_gcm = {
    0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c }
};

static const GUID IID_IDXGIFactory1_gcm = {
    0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 }
};

typedef struct {
    uint32_t pid;
    gcm_luid luid;
    double gpu, enc, dec, mem;
    bool has3d, hascopy;
    bool mem_valid;
} rec_acc;

/* ------------------------------------------------------------ discovery */

static void desc_to_adapter(const DXGI_ADAPTER_DESC1 *d, adapter *a)
{
    int n;
    a->luid.low = d->AdapterLuid.LowPart;
    a->luid.high = d->AdapterLuid.HighPart;
    a->vram_total = (uint64_t)d->DedicatedVideoMemory;
    a->shared_total = (uint64_t)d->SharedSystemMemory;
    a->vendor_id = d->VendorId;
    a->device_id = d->DeviceId;
    a->subsys_id = d->SubSysId;
    a->integrated = (a->vram_total == 0);
    a->fan_present = (d->VendorId == 0x10DE);
    n = WideCharToMultiByte(CP_UTF8, 0, d->Description, -1, a->name,
                            (int)sizeof(a->name) - 1, NULL, NULL);
    if (n <= 0) a->name[0] = 0;
    a->name[sizeof(a->name) - 1] = 0;
    wcsncpy(a->wname, d->Description, GCM_NAME_MAX - 1);
    a->wname[GCM_NAME_MAX - 1] = 0;
}

static void driver_version(IDXGIAdapter1 *ad, adapter *a)
{
    LARGE_INTEGER v;
    uint64_t u;
    memset(&v, 0, sizeof(v));
    if (SUCCEEDED(ad->lpVtbl->CheckInterfaceSupport(ad, &IID_IDXGIDevice_gcm, &v))) {
        u = (uint64_t)v.QuadPart;
        a->driver[0] = (uint16_t)((u >> 48) & 0xFFFF);
        a->driver[1] = (uint16_t)((u >> 32) & 0xFFFF);
        a->driver[2] = (uint16_t)((u >> 16) & 0xFFFF);
        a->driver[3] = (uint16_t)(u & 0xFFFF);
    }
}

int wddm_enum_adapters(adapter *out, int max)
{
    IDXGIFactory1 *factory = NULL;
    IDXGIAdapter1 *ad = NULL;
    int count = 0;
    UINT i;

    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1_gcm, (void **)&factory)))
        return 0;

    for (i = 0;; i++) {
        ad = NULL;
        if (factory->lpVtbl->EnumAdapters1(factory, i, &ad) == DXGI_ERROR_NOT_FOUND)
            break;
        if (!ad) break;
        if (count < max) {
            DXGI_ADAPTER_DESC1 d;
            memset(&d, 0, sizeof(d));
            if (SUCCEEDED(ad->lpVtbl->GetDesc1(ad, &d)) &&
                !(d.Flags & (UINT)DXGI_ADAPTER_FLAG_SOFTWARE)) {
                adapter *a = &out[count];
                memset(a, 0, sizeof(*a));
                desc_to_adapter(&d, a);
                driver_version(ad, a);
                count++;
            }
        }
        ad->lpVtbl->Release(ad);
        ad = NULL;
    }
    factory->lpVtbl->Release(factory);

    /* order: descending dedicated VRAM, then LUID */
    for (i = 1; i < (UINT)count; i++) {
        adapter tmp = out[i];
        int j = (int)i - 1;
        while (j >= 0) {
            bool after = (out[j].vram_total < tmp.vram_total) ||
                         (out[j].vram_total == tmp.vram_total &&
                          out[j].luid.low > tmp.luid.low);
            if (!after) break;
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = tmp;
    }
    for (i = 0; i < (UINT)count; i++) out[i].index = (int)i;
    return count;
}

/* ---------------------------------------------------------------- PDH */

wddm_state *wddm_create(void)
{
    wddm_state *w = (wddm_state *)calloc(1, sizeof(wddm_state));
    return w;
}

void wddm_rebuild(wddm_state *w)
{
    if (!w) return;
    if (w->q) {
        PdhCloseQuery(w->q);
        w->q = NULL;
    }
    w->h_eng = w->h_adp = w->h_prc = NULL;
    w->built = false;
    w->have_baseline = false;
    w->zero_runs = 0;
}

void wddm_destroy(wddm_state *w)
{
    if (!w) return;
    wddm_rebuild(w);
    free(w->eng);
    free(w->adp);
    free(w->prc);
    free(w);
}

static bool build_query(wddm_state *w)
{
    if (w->built) return w->pdh_ok;
    w->built = true;
    w->pdh_ok = false;
    if (PdhOpenQueryW(NULL, 0, &w->q) != ERROR_SUCCESS) {
        w->q = NULL;
        return false;
    }
    if (PdhAddEnglishCounterW(w->q, L"\\GPU Engine(*)\\Utilization Percentage", 0,
                              &w->h_eng) != ERROR_SUCCESS)
        w->h_eng = NULL;
    if (PdhAddEnglishCounterW(w->q, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0,
                              &w->h_adp) != ERROR_SUCCESS)
        w->h_adp = NULL;
    if (PdhAddEnglishCounterW(w->q, L"\\GPU Process Memory(*)\\Dedicated Usage", 0,
                              &w->h_prc) != ERROR_SUCCESS)
        w->h_prc = NULL;

    if (!w->h_eng && !w->h_adp && !w->h_prc) {
        PdhCloseQuery(w->q);
        w->q = NULL;
        return false;
    }
    /* baseline collection: the next sample then has a delta */
    PdhCollectQueryData(w->q);
    w->have_baseline = true;
    w->pdh_ok = true;
    return true;
}

bool wddm_pdh_ok(const wddm_state *w)
{
    return w && w->pdh_ok;
}

static bool get_array(PDH_HCOUNTER h, PDH_FMT_COUNTERVALUE_ITEM_W **buf,
                      DWORD *cap, DWORD *count)
{
    DWORD size = 0;
    PDH_STATUS st;
    PDH_FMT_COUNTERVALUE_ITEM_W *p;

    *count = 0;
    if (!h) return false;
    st = PdhGetFormattedCounterArrayW(h, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                      &size, count, NULL);
    if (st != PDH_MORE_DATA) {
        if (st != ERROR_SUCCESS) return false;
        if (size == 0) return true;
    }
    if (size > *cap) {
        p = (PDH_FMT_COUNTERVALUE_ITEM_W *)realloc(*buf, size + 256);
        if (!p) return false;
        *buf = p;
        *cap = size + 256;
    }
    st = PdhGetFormattedCounterArrayW(h, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                      &size, count, *buf);
    if (st != ERROR_SUCCESS) {
        *count = 0;
        return false;
    }
    return true;
}

static bool item_value(const PDH_FMT_COUNTERVALUE_ITEM_W *it, double *out)
{
    if (it->FmtValue.CStatus != PDH_CSTATUS_VALID_DATA &&
        it->FmtValue.CStatus != PDH_CSTATUS_NEW_DATA)
        return false;
    *out = it->FmtValue.doubleValue;
    return true;
}

/* instance name -> pid / luid / engine type */
static void parse_instance(const WCHAR *wname, uint32_t *pid, gcm_luid *luid,
                           char *eng, size_t engn)
{
    char buf[320];
    char *tok[MAX_INST_TOKENS];
    int n = 0, i;
    char *p;

    *pid = 0;
    luid->low = 0;
    luid->high = 0;
    if (eng && engn) eng[0] = 0;
    if (WideCharToMultiByte(CP_UTF8, 0, wname, -1, buf, (int)sizeof(buf) - 1,
                            NULL, NULL) <= 0)
        return;
    buf[sizeof(buf) - 1] = 0;

    tok[n++] = buf;
    for (p = buf; *p && n < MAX_INST_TOKENS; p++) {
        if (*p == '_') {
            *p = 0;
            tok[n++] = p + 1;
        }
    }
    for (i = 0; i < n; i++) {
        if (strcmp(tok[i], "pid") == 0 && i + 1 < n) {
            *pid = (uint32_t)strtoul(tok[i + 1], NULL, 10);
        } else if (strcmp(tok[i], "luid") == 0 && i + 2 < n) {
            luid->high = (int32_t)strtoul(tok[i + 1], NULL, 0);
            luid->low = (uint32_t)strtoul(tok[i + 2], NULL, 0);
        } else if (strcmp(tok[i], "engtype") == 0) {
            if (eng && engn) {
                if (i + 1 < n) {
                    strncpy(eng, tok[i + 1], engn - 1);
                    eng[engn - 1] = 0;
                } else {
                    eng[0] = 0;
                }
            }
        }
    }
}

static int find_adapter(const adapter *ads, int nad, gcm_luid luid)
{
    int i;
    for (i = 0; i < nad; i++)
        if (luid_eq(ads[i].luid, luid)) return i;
    return -1;
}

static rec_acc *rec_find(rec_acc *recs, int n, uint32_t pid, gcm_luid luid)
{
    int i;
    for (i = 0; i < n; i++) {
        if (recs[i].pid == pid && luid_eq(recs[i].luid, luid)) return &recs[i];
    }
    return NULL;
}

bool wddm_collect(wddm_state *w, adapter *ads, int nad,
                  proc_rec *recs, int max_recs, int *nrecs)
{
    DWORD count = 0, i;
    rec_acc acc[MAX_RECS];
    int nacc = 0;
    double eng_sum[GCM_MAX_ADAPTERS][5];
    bool eng_valid[GCM_MAX_ADAPTERS];
    bool any_eng = false;
    int a;

    *nrecs = 0;
    if (!w) return false;
    for (a = 0; a < nad && a < GCM_MAX_ADAPTERS; a++) {
        int k;
        for (k = 0; k < 5; k++) eng_sum[a][k] = 0.0;
        eng_valid[a] = false;
        memset(&ads[a].s, 0, sizeof(ads[a].s));
        ads[a].s.t = plat_now();
        ads[a].s.vram_total = mv((double)ads[a].vram_total);
    }

    if (!build_query(w)) return false;

    if (PdhCollectQueryData(w->q) != ERROR_SUCCESS) return false;

    /* engine instances */
    if (get_array(w->h_eng, &w->eng, &w->eng_cap, &count)) {
        if (count == 0) {
            w->zero_runs++;
            if (w->zero_runs >= 2) {
                wddm_rebuild(w);
                build_query(w);
            }
        } else {
            w->zero_runs = 0;
            any_eng = true;
        }
        for (i = 0; i < count; i++) {
            uint32_t pid;
            gcm_luid luid;
            char eng[40];
            double v;
            int ai;
            rec_acc *r;

            parse_instance(w->eng[i].szName, &pid, &luid, eng, sizeof(eng));
            if (!item_value(&w->eng[i], &v)) continue;
            ai = find_adapter(ads, nad, luid);
            if (ai < 0) continue;

            if (_stricmp(eng, "3D") == 0) {
                eng_sum[ai][0] += v;
                eng_valid[ai] = true;
            } else if (_stricmp(eng, "VideoEncode") == 0) {
                eng_sum[ai][1] += v;
                eng_valid[ai] = true;
            } else if (_stricmp(eng, "VideoDecode") == 0) {
                eng_sum[ai][2] += v;
                eng_valid[ai] = true;
            } else if (_stricmp(eng, "Copy") == 0) {
                eng_sum[ai][3] += v;
                eng_valid[ai] = true;
            } else if (_stricmp(eng, "VideoProcessing") == 0) {
                eng_sum[ai][4] += v;
                eng_valid[ai] = true;
            }

            if (pid == 0) continue;
            r = rec_find(acc, nacc, pid, luid);
            if (!r && nacc < MAX_RECS) {
                r = &acc[nacc++];
                memset(r, 0, sizeof(*r));
                r->pid = pid;
                r->luid = luid;
            }
            if (r) {
                if (_stricmp(eng, "3D") == 0) {
                    r->gpu += v;
                    r->has3d = true;
                } else if (_stricmp(eng, "VideoEncode") == 0) {
                    r->enc += v;
                } else if (_stricmp(eng, "VideoDecode") == 0) {
                    r->dec += v;
                } else if (_stricmp(eng, "Copy") == 0) {
                    r->hascopy = true;
                }
            }
        }
    }

    for (a = 0; a < nad && a < GCM_MAX_ADAPTERS; a++) {
        sample *s = &ads[a].s;
        if (eng_valid[a]) {
            s->gpu_util = mv(clamp100(eng_sum[a][0]));
            s->enc_util = mv(clamp100(eng_sum[a][1]));
            s->dec_util = mv(clamp100(eng_sum[a][2]));
            s->copy_util = mv(clamp100(eng_sum[a][3]));
            s->vidproc_util = mv(clamp100(eng_sum[a][4]));
        }
    }
    if (!any_eng) {
        for (a = 0; a < nad && a < GCM_MAX_ADAPTERS; a++) {
            ads[a].s.gpu_util = mv_bad();
            ads[a].s.enc_util = mv_bad();
            ads[a].s.dec_util = mv_bad();
        }
    }

    /* adapter dedicated usage */
    if (get_array(w->h_adp, &w->adp, &w->adp_cap, &count)) {
        for (i = 0; i < count; i++) {
            uint32_t pid;
            gcm_luid luid;
            double v;
            int ai;
            parse_instance(w->adp[i].szName, &pid, &luid, NULL, 0);
            if (!item_value(&w->adp[i], &v)) continue;
            ai = find_adapter(ads, nad, luid);
            if (ai < 0) continue;
            ads[ai].s.vram_used = mv(v);
        }
    }

    /* process dedicated usage */
    if (get_array(w->h_prc, &w->prc, &w->prc_cap, &count)) {
        for (i = 0; i < count; i++) {
            uint32_t pid;
            gcm_luid luid;
            double v;
            rec_acc *r;
            parse_instance(w->prc[i].szName, &pid, &luid, NULL, 0);
            if (!item_value(&w->prc[i], &v)) continue;
            r = rec_find(acc, nacc, pid, luid);
            if (!r && nacc < MAX_RECS) {
                r = &acc[nacc++];
                memset(r, 0, sizeof(*r));
                r->pid = pid;
                r->luid = luid;
            }
            if (r) {
                r->mem += v;
                r->mem_valid = true;
            }
        }
    }

    for (a = 0; a < nad && a < GCM_MAX_ADAPTERS; a++) {
        sample *s = &ads[a].s;
        uint64_t total = ads[a].vram_total;
        s->vram_total = mv((double)total);
        if (s->vram_used.valid) {
            double used = s->vram_used.v;
            s->vram_free = mv(used < (double)total ? (double)total - used : 0.0);
            if (total > 0)
                s->mem_util = mv(clamp100(used * 100.0 / (double)total));
            else
                s->mem_util = mv_bad();
        } else {
            s->vram_free = mv_bad();
            s->mem_util = mv_bad();
        }
    }

    for (i = 0; i < (DWORD)nacc && (int)i < max_recs; i++) {
        proc_rec *r = &recs[i];
        memset(r, 0, sizeof(*r));
        r->pid = acc[i].pid;
        r->luid = acc[i].luid;
        r->gpu = mv(clamp100(acc[i].gpu));
        r->enc = mv(clamp100(acc[i].enc));
        r->dec = mv(clamp100(acc[i].dec));
        r->has3d = acc[i].has3d;
        r->has_copy = acc[i].hascopy;
        r->gpu_mem = acc[i].mem_valid ? mv(acc[i].mem) : mv_bad();
    }
    *nrecs = (int)((DWORD)nacc < (DWORD)max_recs ? (DWORD)nacc : (DWORD)max_recs);
    return true;
}
