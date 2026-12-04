/* nvtop4win - model layer. Pure data and arithmetic, no I/O, no Win32. */
#ifndef GCM_MODEL_H
#define GCM_MODEL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

#define GCM_MAX_ADAPTERS 8
#define GCM_MAX_SERIES   4
#define GCM_NAME_MAX     128
#define GCM_CMD_MAX      512
#define GCM_USER_MAX     64
#define GCM_HIST_CAP     6000
#define GCM_HIST_WINDOW_NS (600LL * 1000000000LL)

/* ------------------------------------------------------------------ time */

typedef struct { int64_t sec; int32_t nsec; } gcm_time;

gcm_time gcmt_from_ns(int64_t ns);
gcm_time gcmt_add_ns(gcm_time a, int64_t ns);
int64_t  gcmt_diff_ns(gcm_time a, gcm_time b);   /* a - b */
int      gcmt_cmp(gcm_time a, gcm_time b);
double   gcmt_seconds(gcm_time a);

/* ------------------------------------------------------------- validity */

typedef struct { double v; bool valid; } mval;

mval mv(double v);
mval mv_bad(void);

typedef struct { uint32_t low; int32_t high; } gcm_luid;
bool luid_eq(gcm_luid a, gcm_luid b);

/* --------------------------------------------------------------- metrics */

typedef enum {
    MET_GPURATE = 0,
    MET_MEMRATE,
    MET_ENCRATE,
    MET_DECRATE,
    MET_TEMP,
    MET_POWER,
    MET_FAN,
    MET_GPUCLOCK,
    MET_MEMCLOCK,
    MET_EFFLOAD,
    MET_PCIERX,
    MET_PCIETX,
    MET_COUNT
} metric_id;

const char    *metric_key(metric_id m);
const wchar_t *metric_label(metric_id m);
metric_id      metric_from_key(const char *k, bool *ok);

/* --------------------------------------------------------------- process */

typedef enum {
    KIND_UNKNOWN = 0,
    KIND_GRAPHIC,
    KIND_COMPUTE,
    KIND_BOTH
} proc_kind;

const char    *kind_json(proc_kind k);
const wchar_t *kind_display(proc_kind k);

typedef struct {
    uint32_t pid;
    gcm_luid luid;
    mval gpu, enc, dec, gpu_mem, cpu, host_mem;
    bool has3d, has_copy;
    bool gpu_estimated;
    bool user_valid;
    wchar_t user[GCM_USER_MAX];
    wchar_t image[GCM_NAME_MAX];
    wchar_t cmdline[GCM_CMD_MAX];
} proc_rec;

typedef struct {
    uint32_t pid;
    int      dev;
    mval gpu, enc, dec, gpu_mem, cpu, host_mem;
    proc_kind kind;
    bool user_valid;
    bool gpu_estimated;
    bool seen;
    wchar_t user[GCM_USER_MAX];
    wchar_t image[GCM_NAME_MAX];
    wchar_t cmdline[GCM_CMD_MAX];
} proc_row;

typedef struct {
    proc_row *rows;
    int       count, cap;
} proc_table;

/* ---------------------------------------------------------------- sample */

typedef struct {
    gcm_time t;
    mval gpu_util, mem_util, enc_util, dec_util, copy_util, vidproc_util;
    mval vram_used, vram_total, vram_free;
    mval temp, mem_temp, fan, power, power_limit, slowdown_temp;
    mval gpu_clock, mem_clock, max_sm_clock;
    mval pcie_gen, pcie_width, pcie_gen_max, pcie_width_max;
    mval pcie_rx, pcie_tx;
    mval eff_load;
    mval unattributed;   /* adapter busy with work no process owns */
    mval sys_total, sys_avail;
} sample;

/* -------------------------------------------------------------- history */

typedef struct { gcm_time t; double v; bool valid; } hist_pt;

typedef struct {
    hist_pt *pts;
    int      cap, head, count;
} history;

void history_init(history *h, int cap);
void history_free(history *h);
void history_clear(history *h);
void history_push(history *h, gcm_time t, double v, bool valid);
void history_trim(history *h, gcm_time now);
const hist_pt *history_at(const history *h, int i);

/* -------------------------------------------------------------- adapter */

typedef struct {
    gcm_luid luid;
    char     name[GCM_NAME_MAX];
    wchar_t  wname[GCM_NAME_MAX];
    uint64_t vram_total;
    uint64_t shared_total;
    uint32_t vendor_id, device_id, subsys_id;
    uint16_t driver[4];
    int      index;
    bool     present;
    bool     monitored;
    bool     integrated;
    bool     fan_present;
    bool     enc_dec_hidden;
    int      enc_dec_zero_ms;
    sample   s;
    history  hist[MET_COUNT];
    metric_id series[GCM_MAX_SERIES];
    int      nseries;
    int      series_color[GCM_MAX_SERIES];
} adapter;

/* ------------------------------------------------------------- settings */

typedef enum {
    COL_PID = 0,
    COL_USER,
    COL_DEV,
    COL_TYPE,
    COL_GPU,
    COL_ENC,
    COL_DEC,
    COL_GPUMEM,
    COL_CPU,
    COL_HOSTMEM,
    COL_CMD,
    COL_COUNT
} column_id;

const char    *column_key(column_id c);
const wchar_t *column_title(column_id c);
int            column_width(column_id c);
column_id      column_from_key(const char *k, bool *ok);
unsigned       column_default_mask(void);

typedef struct {
    bool color;
    bool fahrenheit;
    bool startup_msgs;
    int  interval_ms;
    int  meter_style;        /* 0 graphical, 1 legacy */
    bool meter_eff_overlay;
    bool meter_yellow;
    int  meter_yellow_from;
    bool meter_red;
    int  meter_red_from;
    bool plot_rtl;           /* true = newest at right */
    int  plot_style;         /* 0 braille, 1 eighth, 2 ascii */
    int  enc_hide_s;
    int  info_level;         /* 0 off, 1 dynamic, 2 full */
    bool hide_table;
    bool hide_self;
    bool estimate_compute;   /* attribute unattributed adapter work by VRAM */
    int  table_min_rows;     /* 0 = strict section 5.2 geometry */
    int  sort_col;
    bool sort_desc;
    unsigned columns;
    bool fixed_units;
    bool show_sysmem;
    int  glyph_mode;         /* 0 auto, 1 unicode, 2 ascii */
    int  tier2;              /* 0 none, 1 auto, 2 nvidia */
    bool hotspot;
} settings;

void settings_defaults(settings *st);

/* ------------------------------------------------------- model functions */

double clamp100(double v);
mval   util_max(mval a, mval b);
mval   effective_load(mval util, mval draw, mval limit);
proc_kind classify_kind(bool has3d, bool has_copy);
mval   model_metric_value(const adapter *ad, metric_id m);
int    model_default_sort_column(unsigned mask);

/* global process table (all adapters, one row per pid+dev) */
void model_table_update(proc_table *t, const adapter *ads, int nad,
                        const proc_rec *recs, int n, uint32_t self_pid,
                        bool hide_self);
void model_table_sort(proc_table *t, column_id col, bool desc);
void model_table_free(proc_table *t);
/* device container */
history *adapter_history(adapter *ad, metric_id m);
void     adapter_history_reset(adapter *ad);
void     adapter_free(adapter *ad);
int      adapter_series_add(adapter *ad, metric_id m);
int      adapter_series_remove(adapter *ad, metric_id m);
bool     adapter_has_series(const adapter *ad, metric_id m);

/* ---------------------------------------------------------- formatting */

void fmt_bytes(double bytes, bool fixed_mib, wchar_t *out, size_t n);
void fmt_bytes_short(double bytes, wchar_t *out, size_t n);
void fmt_rate(double bytes_per_s, wchar_t *out, size_t n);
void fmt_pct(double v, wchar_t *out, size_t n);
void fmt_temp(double c, bool f, wchar_t *out, size_t n);
void fmt_power(double w, wchar_t *out, size_t n);
void fmt_clock(double mhz, wchar_t *out, size_t n);
void fmt_na(wchar_t *out, size_t n);

#endif /* GCM_MODEL_H */
