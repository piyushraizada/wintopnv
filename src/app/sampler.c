/* wintopnv - sampler worker thread. Sampling semantics (utilisation merge,
   estimates, table update) follow the nvtop4win data layer it reuses. */
#include "sampler.h"

#include <stdio.h>
#include <string.h>

static void sample_once(sampler *s, gcm_time now)
{
    proc_rec recs[256];
    int nrecs = 0, i, j;
    uint32_t seen_pid[256];
    mval seen_cpu[256];
    int nseen = 0;

    wddm_collect(s->wddm, s->ads, s->nad, recs, 256, &nrecs);
    t2_apply(s->t2, s->ads, s->nad, now);

    for (i = 0; i < s->nad; i++) {
        sample *sm = &s->ads[i].s;
        sm->eff_load = effective_load(sm->gpu_util, sm->power, sm->power_limit);
    }

    for (i = 0; i < nrecs; i++) {
        proc_meta *pm = procmeta_get(recs[i].pid, now);
        bool dup = false;
        for (j = 0; j < nseen; j++) {
            if (seen_pid[j] == recs[i].pid) {
                recs[i].cpu = seen_cpu[j];
                dup = true;
                break;
            }
        }
        if (!dup) {
            mval c = procmeta_cpu(pm, now);
            if (nseen < 256) {
                seen_pid[nseen] = recs[i].pid;
                seen_cpu[nseen] = c;
                nseen++;
            }
            recs[i].cpu = c;
        }
        recs[i].user_valid = pm->user_valid;
        wcsncpy(recs[i].user, pm->user, GCM_USER_MAX - 1);
        recs[i].user[GCM_USER_MAX - 1] = 0;
        wcsncpy(recs[i].image, pm->image, GCM_NAME_MAX - 1);
        recs[i].image[GCM_NAME_MAX - 1] = 0;
        wcsncpy(recs[i].cmdline, pm->cmdline, GCM_CMD_MAX - 1);
        recs[i].cmdline[GCM_CMD_MAX - 1] = 0;
        {
            uint64_t mem = 0;
            recs[i].host_mem = proc_host_mem(recs[i].pid, &mem) ? mv((double)mem)
                                                                : mv_bad();
        }
    }

    /* vendor accounting, when the user enabled it, beats the WDDM counters */
    for (i = 0; i < nrecs; i++) {
        double v;
        if (t2_process_util(s->t2, recs[i].pid, now, &v))
            recs[i].gpu = util_max(recs[i].gpu, mv(v));
    }

    /* Some drivers never charge compute work to a pid; split the leftover
       across the VRAM owners and mark it as an estimate. */
    if (s->estimate_compute) {
        int a, k;
        for (a = 0; a < s->nad; a++) {
            double total = 0.0;
            if (!s->ads[a].s.unattributed.valid) continue;
            for (k = 0; k < nrecs; k++)
                if (luid_eq(recs[k].luid, s->ads[a].luid) && recs[k].gpu_mem.valid)
                    total += recs[k].gpu_mem.v;
            if (total <= 0.0) continue;
            for (k = 0; k < nrecs; k++) {
                double share;
                if (!luid_eq(recs[k].luid, s->ads[a].luid)) continue;
                if (!recs[k].gpu_mem.valid) continue;
                if (recs[k].gpu.valid && recs[k].gpu.v >= 1.0) continue;
                share = recs[k].gpu_mem.v / total;
                if (share < 0.10) continue;
                recs[k].gpu = mv(clamp100(s->ads[a].s.unattributed.v * share));
                recs[k].gpu_estimated = true;
            }
        }
    }

    model_table_update(&s->table, s->ads, s->nad, recs, nrecs,
                       plat_self_pid(), false);
}

static void push_histories(sampler *s, gcm_time now)
{
    int i;
    for (i = 0; i < s->nad; i++) {
        history *h = adapter_history(&s->ads[i], MET_GPURATE);
        mval v = model_metric_value(&s->ads[i], MET_GPURATE);
        if (h) {
            history_push(h, now, v.valid ? v.v : 0.0, v.valid);
            history_trim(h, now);
        }
        {
            mval m = s->ads[i].s.vram_used;
            history_push(&s->vram_hist[i], now, m.valid ? m.v : 0.0, m.valid);
            history_trim(&s->vram_hist[i], now);
        }
    }
}

static DWORD WINAPI sampler_thread(LPVOID param)
{
    sampler *s = (sampler *)param;

    s->wddm = wddm_create();
    if (!s->wddm) { s->fatal = true; return 1; }
    s->nad = wddm_enum_adapters(s->ads, GCM_MAX_ADAPTERS);
    if (s->nad <= 0) { s->fatal = true; return 1; }

    for (int i = 0; i < s->nad; i++) {
        s->ads[i].monitored = true;
        adapter_series_add(&s->ads[i], MET_GPURATE);
        history_init(&s->vram_hist[i], WTP_VRAM_HIST_CAP);
    }
    s->t2 = t2_create(1 /* auto: NVML then nvidia-smi */, s->ads, s->nad);

    for (;;) {
        gcm_time deadline;
        int wait_ms;
        sampler_lock(s);
        sample_once(s, plat_now());
        push_histories(s, plat_now());
        InterlockedIncrement(&s->tick);
        sampler_unlock(s);
        if (s->sink) PostMessageW(s->sink, WM_APP_SAMPLE, 0, 0);

        /* sleep in quanta so interval changes and stop take effect fast */
        deadline = gcmt_add_ns(plat_now(), (int64_t)s->interval_ms * 1000000LL);
        for (;;) {
            gcm_time now = plat_now();
            int64_t left = gcmt_diff_ns(deadline, now);
            wait_ms = left > 50000000LL ? 50 : (int)(left / 1000000LL);
            if (wait_ms <= 0) break;
            if (WaitForSingleObject(s->stop_ev, (DWORD)wait_ms) == WAIT_OBJECT_0)
                return 0;
        }
        if (WaitForSingleObject(s->stop_ev, 0) == WAIT_OBJECT_0) return 0;
    }
}

bool sampler_start(sampler *s, HWND sink, int interval_ms, bool estimate)
{
    memset(s, 0, sizeof(*s));
    InitializeCriticalSection(&s->cs);
    s->interval_ms = interval_ms;
    s->estimate_compute = estimate;
    s->sink = sink;
    s->stop_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->stop_ev) return false;
    s->thread = CreateThread(NULL, 0, sampler_thread, s, 0, NULL);
    return s->thread != NULL;
}

static void sampler_destroy_locked_data(sampler *s)
{
    int i;
    for (i = 0; i < s->nad; i++) {
        adapter_free(&s->ads[i]);
        history_free(&s->vram_hist[i]);
    }
    model_table_free(&s->table);
    s->nad = 0;
}

void sampler_stop(sampler *s)
{
    if (s->stop_ev) SetEvent(s->stop_ev);
    if (s->thread) {
        WaitForSingleObject(s->thread, 5000);
        CloseHandle(s->thread);
        s->thread = NULL;
    }
    if (s->t2)   { t2_destroy(s->t2);     s->t2 = NULL; }
    if (s->wddm) { wddm_destroy(s->wddm); s->wddm = NULL; }
    sampler_destroy_locked_data(s);
    DeleteCriticalSection(&s->cs);
}

void sampler_set_interval(sampler *s, int ms)
{
    if (ms < 250) ms = 250;
    s->interval_ms = ms;
}

void sampler_lock(const sampler *s)   { EnterCriticalSection((CRITICAL_SECTION *)&s->cs); }
void sampler_unlock(const sampler *s) { LeaveCriticalSection((CRITICAL_SECTION *)&s->cs); }

/* ------------------------------------------------------------- dump mode */

static void json_w(FILE *f, const wchar_t *w)
{
    char buf[GCM_CMD_MAX * 3];
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, (int)sizeof(buf) - 1,
                                NULL, NULL);
    const char *p;
    fputc('"', f);
    if (n > 0) {
        for (p = buf; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '"' || c == '\\') { fputc('\\', f); fputc(c, f); }
            else if (c == '\n') fputs("\\n", f);
            else if (c == '\r') fputs("\\r", f);
            else if (c == '\t') fputs("\\t", f);
            else if (c < 0x20)  fprintf(f, "\\u%04x", c);
            else fputc(c, f);
        }
    }
    fputc('"', f);
}

static void json_mval(FILE *f, mval v)
{
    if (v.valid) fprintf(f, "%.2f", v.v);
    else fputs("null", f);
}

static int dump_adapters(FILE *f, sampler *s)
{
    int i;
    fprintf(f, "{\"product\":\"wintopnv\",\"version\":\"%s\",\"nadapters\":%d,\"adapters\":[",
            "0.1.0", s->nad);
    for (i = 0; i < s->nad; i++) {
        const adapter *a = &s->ads[i];
        const sample *sm = &a->s;
        if (i) fputc(',', f);
        fprintf(f, "{\"index\":%d,\"name\":", a->index);
        json_w(f, a->wname);
        fprintf(f, ",\"driver\":\"%u.%u.%u.%u\"", a->driver[0], a->driver[1],
                a->driver[2], a->driver[3]);
        fprintf(f, ",\"gpu_util\":");   json_mval(f, sm->gpu_util);
        fprintf(f, ",\"temp_c\":");     json_mval(f, sm->temp);
        fprintf(f, ",\"power_w\":");    json_mval(f, sm->power);
        fprintf(f, ",\"gpu_clock\":");  json_mval(f, sm->gpu_clock);
        fprintf(f, ",\"mem_clock\":");  json_mval(f, sm->mem_clock);
        fprintf(f, ",\"vram_used\":");  json_mval(f, sm->vram_used);
        fprintf(f, ",\"vram_total\":"); json_mval(f, sm->vram_total);
        fputc('}', f);
    }
    fprintf(f, "],\"processes\":[");
    for (i = 0; i < s->table.count; i++) {
        const proc_row *r = &s->table.rows[i];
        if (i) fputc(',', f);
        fprintf(f, "{\"pid\":%lu,\"dev\":%d,\"gpu\":", (unsigned long)r->pid, r->dev);
        json_mval(f, r->gpu);
        fprintf(f, ",\"gpu_estimated\":%s", r->gpu_estimated ? "true" : "false");
        fprintf(f, ",\"gpu_mem\":");    json_mval(f, r->gpu_mem);
        fprintf(f, ",\"cpu\":");        json_mval(f, r->cpu);
        fprintf(f, ",\"host_mem\":");   json_mval(f, r->host_mem);
        fprintf(f, ",\"image\":");      json_w(f, r->image);
        fprintf(f, ",\"kind\":\"%s\"", kind_json(r->kind));
        fputc('}', f);
    }
    fprintf(f, "]}");
    return 0;
}

int sampler_dump(const wchar_t *path)
{
    sampler s;
    FILE *f;
    long ticks0;
    int rc;
    if (!sampler_start(&s, NULL, 500, true)) return 2;
    /* wait for at least three samples so rates and clocks are real */
    for (int waited = 0; waited < 15000; waited += 100) {
        ticks0 = s.tick;
        if (s.fatal) { sampler_stop(&s); return 3; }
        if (ticks0 >= 3) break;
        Sleep(100);
    }
    f = _wfopen(path, L"w");
    if (!f) { sampler_stop(&s); return 4; }
    sampler_lock(&s);
    rc = dump_adapters(f, &s);
    sampler_unlock(&s);
    fclose(f);
    sampler_stop(&s);
    return rc;
}
