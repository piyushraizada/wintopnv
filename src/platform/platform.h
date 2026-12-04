/* nvtop4win - platform layer: console surface, clock, process info, config, sysmem. */
#ifndef GCM_PLATFORM_H
#define GCM_PLATFORM_H

#include <windows.h>
#include "../model/model.h"

/* -------------------------------------------------------- counter health */

#include <stdio.h>

int counters_check(FILE *out);     /* print the report; returns problem count */
int counters_problems(void);       /* silent problem count */
int counters_repair(FILE *out);    /* lodctr /r (asks for admin), then re-check */

/* ------------------------------------------------------------- colours */

#define GCM_ATTR_DEFAULT (FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE)
#define GCM_ATTR_LABEL   (FOREGROUND_GREEN | FOREGROUND_BLUE)
#define GCM_ATTR_GREEN   (FOREGROUND_GREEN)
#define GCM_ATTR_YELLOW  (FOREGROUND_RED | FOREGROUND_GREEN)
#define GCM_ATTR_RED     (FOREGROUND_RED)
#define GCM_ATTR_BLUE    (FOREGROUND_BLUE)
#define GCM_ATTR_CYAN    (FOREGROUND_GREEN | FOREGROUND_BLUE)
#define GCM_ATTR_DIM     (FOREGROUND_INTENSITY)
#define GCM_ATTR_BOLD    (FOREGROUND_INTENSITY)
/* explicit reverse (black on white): the LVB_REVERSE_VIDEO bit is not
   honoured by every console host, a swapped pair always is */
#define GCM_ATTR_REV     (BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE)

/* --------------------------------------------------------------- clock */

gcm_time plat_now(void);
void     plat_sleep_ms(int ms);

/* ------------------------------------------------------------- console */

typedef struct { WCHAR ch; WORD attr; } cell;

typedef struct {
    HANDLE hout;
    HANDLE hin;
    HANDLE hold;
    DWORD  saved_in_mode;
    CONSOLE_CURSOR_INFO saved_cursor;
    int    w, h;
    cell  *back;
    cell  *front;
    int    glyphs;      /* 0 ascii, 1 eighth blocks, 2 braille */
    bool   color;
    bool   ok;
} console;

bool con_open(console *c, bool color);
void con_close(console *c);
bool con_resize(console *c, int w, int h);
void con_clear(console *c);
void con_flush(console *c);
void con_put(console *c, int x, int y, const WCHAR *s, int maxw, WORD attr);
void con_putn(console *c, int x, int y, const WCHAR *s, int len, WORD attr);
void con_fill(console *c, int x, int y, int w, WCHAR ch, WORD attr);
void con_fill_rect(console *c, int x, int y, int w, int h, WCHAR ch, WORD attr);
int  con_probe_glyphs(console *c, int mode);
DWORD con_wait(console *c, HANDLE stop, DWORD ms);
int  con_read(console *c, INPUT_RECORD *recs, int max);

/* ------------------------------------------------------------- process */

typedef struct {
    uint32_t pid;
    bool     valid;
    bool     user_valid;
    bool     have_times;
    bool     cpu_primed;
    WCHAR    image[GCM_NAME_MAX];
    WCHAR    cmdline[GCM_CMD_MAX];
    WCHAR    user[GCM_USER_MAX];
    uint64_t ktime, utime;
    gcm_time t_times;
    gcm_time expiry;
    gcm_time last_use;
} proc_meta;

void       procmeta_reset(void);
proc_meta *procmeta_get(uint32_t pid, gcm_time now);
mval       procmeta_cpu(proc_meta *pm, gcm_time now);
bool       proc_host_mem(uint32_t pid, uint64_t *out);
uint32_t   plat_self_pid(void);
uint32_t   plat_cpu_count(void);
bool       proc_kill(uint32_t pid, bool graceful, DWORD *err);
void       proc_drop(uint32_t pid);

/* ------------------------------------------------------------- sysmem */

void plat_sysmem(uint64_t *total, uint64_t *avail);

/* -------------------------------------------------------------- config */

typedef struct {
    char     luid[32];
    char     name[GCM_NAME_MAX];
    bool     monitored;
    bool     have_monitored;
    metric_id metrics[GCM_MAX_SERIES];
    int      nmetrics;
    int      colors[GCM_MAX_SERIES];
    int      ncolors;
} cfg_device;

bool cfg_load(const WCHAR *path, settings *st, cfg_device *devs, int *ndev,
              bool *corrupt, WCHAR *msg, size_t msgn);
bool cfg_save(const WCHAR *path, const settings *st, adapter *ads, int nad);
void cfg_reset(void);
void cfg_default_path(WCHAR *out, size_t n);
void cfg_ensure_dir(const WCHAR *dir);

#endif /* GCM_PLATFORM_H */
