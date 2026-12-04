/* nvtop4win - model/derive.c : arithmetic, formatting, catalogue tables. */
#include "model.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

/* ---------------------------------------------------------------- time */

gcm_time gcmt_from_ns(int64_t ns)
{
    gcm_time t;
    t.sec = ns / 1000000000LL;
    t.nsec = (int32_t)(ns % 1000000000LL);
    if (t.nsec < 0) {
        t.nsec += 1000000000;
        t.sec -= 1;
    }
    return t;
}

gcm_time gcmt_add_ns(gcm_time a, int64_t ns)
{
    int64_t total = a.sec * 1000000000LL + (int64_t)a.nsec + ns;
    return gcmt_from_ns(total);
}

int64_t gcmt_diff_ns(gcm_time a, gcm_time b)
{
    return (a.sec - b.sec) * 1000000000LL + (int64_t)(a.nsec - b.nsec);
}

int gcmt_cmp(gcm_time a, gcm_time b)
{
    if (a.sec != b.sec)
        return a.sec < b.sec ? -1 : 1;
    if (a.nsec != b.nsec)
        return a.nsec < b.nsec ? -1 : 1;
    return 0;
}

double gcmt_seconds(gcm_time a)
{
    return (double)a.sec + (double)a.nsec / 1e9;
}

/* -------------------------------------------------------------- values */

mval mv(double v)
{
    mval m;
    m.v = v;
    m.valid = true;
    return m;
}

mval mv_bad(void)
{
    mval m;
    m.v = 0.0;
    m.valid = false;
    return m;
}

bool luid_eq(gcm_luid a, gcm_luid b)
{
    return a.low == b.low && a.high == b.high;
}

double clamp100(double v)
{
    if (v < 0.0) return 0.0;
    if (v > 100.0) return 100.0;
    return v;
}

/* Two providers can both know how busy the adapter is: PDH sees the
   graphics engines, NVML/nvidia-smi sees compute kernels the WDDM counters
   miss. The busier reading is the honest answer. */
mval util_max(mval a, mval b)
{
    if (!a.valid) return b;
    if (!b.valid) return a;
    return a.v >= b.v ? a : b;
}

mval effective_load(mval util, mval draw, mval limit)
{
    if (!util.valid || !draw.valid || !limit.valid || limit.v <= 0.0)
        return mv_bad();
    return mv(clamp100((double)(long)(util.v * draw.v / limit.v + 0.5)));
}

proc_kind classify_kind(bool has3d, bool has_copy)
{
    if (has3d && has_copy) return KIND_BOTH;
    if (has3d) return KIND_GRAPHIC;
    if (has_copy) return KIND_COMPUTE;
    return KIND_UNKNOWN;
}

/* ------------------------------------------------------------- metrics */

static const char *const g_metric_keys[MET_COUNT] = {
    "GPURate", "GPUMemRate", "ENCRate", "DECRate", "Temp", "Power",
    "Fan", "GPUClock", "MemClock", "EffLoad", "PCIeRX", "PCIeTX"
};

static const wchar_t *const g_metric_labels[MET_COUNT] = {
    L"GPU %", L"MEM %", L"ENC %", L"DEC %", L"Temp", L"POWER",
    L"FAN", L"GPUCLK", L"MEMCLK", L"LOAD", L"RX", L"TX"
};

const char *metric_key(metric_id m)
{
    if (m < 0 || m >= MET_COUNT) return "";
    return g_metric_keys[m];
}

const wchar_t *metric_label(metric_id m)
{
    if (m < 0 || m >= MET_COUNT) return L"";
    return g_metric_labels[m];
}

metric_id metric_from_key(const char *k, bool *ok)
{
    int i;
    if (ok) *ok = false;
    if (!k) return MET_GPURATE;
    for (i = 0; i < MET_COUNT; i++) {
        if (_stricmp(k, g_metric_keys[i]) == 0) {
            if (ok) *ok = true;
            return (metric_id)i;
        }
    }
    return MET_GPURATE;
}

mval model_metric_value(const adapter *ad, metric_id m)
{
    const sample *s = &ad->s;
    switch (m) {
    case MET_GPURATE:  return s->gpu_util;
    case MET_MEMRATE:  return s->mem_util;
    case MET_ENCRATE:  return s->enc_util;
    case MET_DECRATE:  return s->dec_util;
    case MET_TEMP:     return s->temp;
    case MET_POWER:    return s->power;
    case MET_FAN:      return s->fan;
    case MET_GPUCLOCK: return s->gpu_clock;
    case MET_MEMCLOCK: return s->mem_clock;
    case MET_EFFLOAD:  return s->eff_load;
    case MET_PCIERX:   return s->pcie_rx;
    case MET_PCIETX:   return s->pcie_tx;
    default:           return mv_bad();
    }
}

/* ------------------------------------------------------------- columns */

static const char *const g_col_keys[COL_COUNT] = {
    "PID", "USER", "DEV", "TYPE", "GPU", "ENC", "DEC",
    "GPUMemory", "CPU", "HostMemory", "Command"
};

static const wchar_t *const g_col_titles[COL_COUNT] = {
    L"PID", L"USER", L"DEV", L"TYPE", L"GPU", L"ENC", L"DEC",
    L"GPU MEM", L"CPU", L"HOST MEM", L"Command"
};

static const int g_col_widths[COL_COUNT] = {
    7, 4, 3, 8, 4, 4, 4, 14, 6, 9, 0 /* remainder */
};

const char *column_key(column_id c)
{
    if (c < 0 || c >= COL_COUNT) return "";
    return g_col_keys[c];
}

const wchar_t *column_title(column_id c)
{
    if (c < 0 || c >= COL_COUNT) return L"";
    return g_col_titles[c];
}

int column_width(column_id c)
{
    if (c < 0 || c >= COL_COUNT) return 0;
    return g_col_widths[c];
}

column_id column_from_key(const char *k, bool *ok)
{
    int i;
    if (ok) *ok = false;
    if (!k) return COL_PID;
    for (i = 0; i < COL_COUNT; i++) {
        if (_stricmp(k, g_col_keys[i]) == 0) {
            if (ok) *ok = true;
            return (column_id)i;
        }
    }
    return COL_PID;
}

unsigned column_default_mask(void)
{
    unsigned m = 0;
    int i;
    for (i = 0; i < COL_COUNT; i++) {
        if (i == COL_ENC || i == COL_DEC) continue;
        m |= 1u << i;
    }
    return m;
}

int model_default_sort_column(unsigned mask)
{
    static const column_id order[] = {
        COL_GPUMEM, COL_HOSTMEM, COL_GPU, COL_CPU, COL_CMD, COL_TYPE,
        COL_USER, COL_DEV, COL_PID
    };
    size_t i;
    for (i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        if (mask & (1u << order[i])) return (int)order[i];
    }
    return COL_PID;
}

const char *kind_json(proc_kind k)
{
    switch (k) {
    case KIND_GRAPHIC: return "graphic";
    case KIND_COMPUTE: return "compute";
    case KIND_BOTH:    return "graphic+compute";
    default:           return "unknown";
    }
}

const wchar_t *kind_display(proc_kind k)
{
    switch (k) {
    case KIND_GRAPHIC: return L"Graphic";
    case KIND_COMPUTE: return L"Compute";
    case KIND_BOTH:    return L"Graphic+Compute";
    default:           return L"Unknown";
    }
}

/* --------------------------------------------------------- formatting */

void fmt_na(wchar_t *out, size_t n)
{
    if (n >= 2) {
        wcsncpy(out, L"N/A", n - 1);
        out[n - 1] = 0;
    } else if (n == 1) {
        out[0] = 0;
    }
}

static void fmt_double(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    wchar_t tmp[96];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(tmp, 95, fmt, ap);
    va_end(ap);
    tmp[95] = 0;
    if (n) {
        wcsncpy(out, tmp, n - 1);
        out[n - 1] = 0;
    }
}

void fmt_bytes(double bytes, bool fixed_mib, wchar_t *out, size_t n)
{
    static const wchar_t *const units[] = { L"T", L"G", L"M", L"K" };
    double v = bytes;
    int u;

    if (fixed_mib) {
        fmt_double(out, n, L"%.0f M", bytes / 1048576.0);
        return;
    }
    if (v < 0) v = 0;
    if (v < 1000.0) {
        fmt_double(out, n, L"%.0f B", v);
        return;
    }
    if (v < 10000.0) {
        fmt_double(out, n, L"%.1f K", v / 1000.0);
        return;
    }
    if (v < 1000000.0) {
        fmt_double(out, n, L"%.0f K", v / 1000.0);
        return;
    }
    v /= 1000000.0;
    u = 2; /* M */
    while (v >= 1000.0 && u > 0) {
        v /= 1000.0;
        u--;
    }
    if (v < 10.0)
        fmt_double(out, n, L"%.1f %ls", v, units[u]);
    else
        fmt_double(out, n, L"%.0f %ls", v, units[u]);
}

void fmt_bytes_short(double bytes, wchar_t *out, size_t n)
{
    static const wchar_t *const units[] = { L"T", L"G", L"M", L"K" };
    double v = bytes;
    int u;
    if (v < 0) v = 0;
    if (v < 1000.0) {
        fmt_double(out, n, L"%.0fB", v);
        return;
    }
    if (v < 10000.0) {
        fmt_double(out, n, L"%.1fK", v / 1000.0);
        return;
    }
    if (v < 1000000.0) {
        fmt_double(out, n, L"%.0fK", v / 1000.0);
        return;
    }
    v /= 1000000.0;
    u = 2;
    while (v >= 1000.0 && u > 0) {
        v /= 1000.0;
        u--;
    }
    if (v < 10.0)
        fmt_double(out, n, L"%.1f%ls", v, units[u]);
    else
        fmt_double(out, n, L"%.0f%ls", v, units[u]);
}

void fmt_rate(double bytes_per_s, wchar_t *out, size_t n)
{
    wchar_t num[32];
    fmt_bytes(bytes_per_s, false, num, 32);
    if (n) {
        swprintf(out, n, L"%ls/s", num);
    }
}

void fmt_pct(double v, wchar_t *out, size_t n)
{
    fmt_double(out, n, L"%.0f%%", v);
}

void fmt_temp(double c, bool f, wchar_t *out, size_t n)
{
    if (f) {
        double v = c * 9.0 / 5.0 + 32.0;
        fmt_double(out, n, L"%.0f\x00B0""F", v);
    } else {
        fmt_double(out, n, L"%.0f\x00B0""C", c);
    }
}

void fmt_power(double w, wchar_t *out, size_t n)
{
    if (w < 100.0)
        fmt_double(out, n, L"%.1fW", w);
    else
        fmt_double(out, n, L"%.0fW", w);
}

void fmt_clock(double mhz, wchar_t *out, size_t n)
{
    fmt_double(out, n, L"%.0fMHz", mhz);
}

/* ------------------------------------------------------------ settings */

void settings_defaults(settings *st)
{
    memset(st, 0, sizeof(*st));
    st->color = true;
    st->fahrenheit = false;
    st->startup_msgs = true;
    st->interval_ms = 1000;
    st->meter_style = 0;
    st->meter_eff_overlay = true;
    st->meter_yellow = true;
    st->meter_yellow_from = 75;
    st->meter_red = true;
    st->meter_red_from = 90;
    st->plot_rtl = true;
    st->plot_style = 0;
    st->enc_hide_s = 30;
    st->info_level = 0;
    st->hide_table = false;
    st->hide_self = true;
    st->estimate_compute = true;
    st->table_min_rows = 6;
    st->sort_col = COL_GPUMEM;
    st->sort_desc = true;
    st->columns = column_default_mask();
    st->fixed_units = false;
    st->show_sysmem = false;
    st->glyph_mode = 0;
    st->tier2 = 1;
    st->hotspot = true;
}
