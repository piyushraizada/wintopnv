/* nvtop4win - providers/nvidia.c : optional tier 2 (NVML, then nvidia-smi). */
#include "providers.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define T2_POLL_MS 5000
#define T2_STALE_NS (3LL * T2_POLL_MS * 1000000LL)
/* vendor rows buffered per poll: a machine never reports more GPUs than the
   adapter table holds, but leave headroom so a mismatch cannot overrun */
#define T2_MAX_ROWS (GCM_MAX_ADAPTERS * 2)

typedef struct {
    bool     valid;
    gcm_time t;
    double   temp, tlimit, mem_temp, fan, power, limit;
    double   clk_sm, clk_mem, clk_max_sm;
    int      gen, width, gen_max, width_max;
    double   rx, tx;
    double   util;
    double   mem_total;
    char     name[GCM_NAME_MAX];
} t2dev;

struct tier2 {
    CRITICAL_SECTION lock;
    int      mode;      /* requested: 0 none, 1 auto, 2 nvidia */
    int      active;    /* 0 none, 1 nvml, 2 smi */
    bool     disabled;
    int      failures;
    HANDLE   thread;
    HANDLE   stop;
    t2dev    dev[GCM_MAX_ADAPTERS];
    struct {
        uint32_t pid;
        double   gpu;
        gcm_time t;
    }        acct[64];
    int      acct_count;
    int      acct_empty;
    bool     acct_off;
    WCHAR    msg[160];
    bool     have_msg;
};

/* ---------------------------------------------------------- PE bitness */

static bool pe_machine(const WCHAR *path, WORD *out)
{
    HANDLE h;
    DWORD got = 0;
    IMAGE_DOS_HEADER dos;
    DWORD sig = 0;
    IMAGE_FILE_HEADER fh;
    bool ok = false;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    if (ReadFile(h, &dos, sizeof(dos), &got, NULL) && got == sizeof(dos) &&
        dos.e_magic == IMAGE_DOS_SIGNATURE) {
        if (SetFilePointer(h, dos.e_lfanew, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
            ReadFile(h, &sig, sizeof(sig), &got, NULL) && sig == IMAGE_NT_SIGNATURE &&
            ReadFile(h, &fh, sizeof(fh), &got, NULL) && got == sizeof(fh)) {
            *out = fh.Machine;
            ok = true;
        }
    }
    CloseHandle(h);
    return ok;
}

/* ----------------------------------------------------------------- NVML */

typedef void *nvmlDevice_t;
typedef int nvmlReturn_t;

typedef struct {
    unsigned int gpu;
    unsigned int memory;
} nvmlUtilization_t;

typedef struct {
    HMODULE lib;
    nvmlReturn_t (*init)(void);
    nvmlReturn_t (*shutdown)(void);
    nvmlReturn_t (*count)(unsigned *);
    nvmlReturn_t (*handle)(unsigned, nvmlDevice_t *);
    nvmlReturn_t (*name)(nvmlDevice_t, char *, unsigned);
    nvmlReturn_t (*temp)(nvmlDevice_t, int, unsigned *);
    nvmlReturn_t (*temp_thresh)(nvmlDevice_t, int, unsigned *);
    nvmlReturn_t (*power)(nvmlDevice_t, unsigned *);
    nvmlReturn_t (*power_limit)(nvmlDevice_t, unsigned *);
    nvmlReturn_t (*fan)(nvmlDevice_t, unsigned *);
    nvmlReturn_t (*clock)(nvmlDevice_t, int, unsigned *);
    nvmlReturn_t (*max_clock)(nvmlDevice_t, int, unsigned *);
    nvmlReturn_t (*pcie_gen)(nvmlDevice_t, unsigned *);
    nvmlReturn_t (*pcie_width)(nvmlDevice_t, unsigned *);
    nvmlReturn_t (*pcie_tput)(nvmlDevice_t, int, unsigned *);
    nvmlReturn_t (*utilization)(nvmlDevice_t, nvmlUtilization_t *);
    bool ok;
} nvml_api;

#define NVML_SUCCESS 0
#define NVML_TEMP_GPU 0
#define NVML_THRESH_SLOWDOWN 0
#define NVML_CLOCK_SM 1
#define NVML_CLOCK_MEM 2
#define NVML_PCIE_TX 0
#define NVML_PCIE_RX 1

static nvml_api g_nvml;

static void *nv_sym(HMODULE lib, const char *name)
{
    return (void *)GetProcAddress(lib, name);
}

static bool nvml_load(void)
{
    WCHAR path[MAX_PATH];
    WORD machine = 0;
    HMODULE lib;
    UINT syslen;

    memset(&g_nvml, 0, sizeof(g_nvml));
    syslen = GetSystemDirectoryW(path, MAX_PATH);
    if (syslen == 0 || syslen > MAX_PATH - 16) return false;
    wcscat(path, L"\\nvml.dll");
    if (!pe_machine(path, &machine)) return false;
    /* NVML must match THIS process's bitness (LoadLibrary rejects a foreign
       one). nvtop4win ships Win32 and accepted the I386 copy under SysWOW64;
       wintopnv is x64 and must take the AMD64 copy under System32.
       Deliberate port divergence from the vendored file. */
#ifdef _WIN64
    if (machine != IMAGE_FILE_MACHINE_AMD64) return false;
#else
    if (machine != IMAGE_FILE_MACHINE_I386) return false;
#endif

    lib = LoadLibraryW(path);
    if (!lib) return false;
    g_nvml.lib = lib;
    g_nvml.init = (nvmlReturn_t(*)(void))nv_sym(lib, "nvmlInit_v2");
    g_nvml.shutdown = (nvmlReturn_t(*)(void))nv_sym(lib, "nvmlShutdown");
    g_nvml.count = (nvmlReturn_t(*)(unsigned *))nv_sym(lib, "nvmlDeviceGetCount_v2");
    g_nvml.handle = (nvmlReturn_t(*)(unsigned, nvmlDevice_t *))nv_sym(lib, "nvmlDeviceGetHandleByIndex_v2");
    g_nvml.name = (nvmlReturn_t(*)(nvmlDevice_t, char *, unsigned))nv_sym(lib, "nvmlDeviceGetName");
    g_nvml.temp = (nvmlReturn_t(*)(nvmlDevice_t, int, unsigned *))nv_sym(lib, "nvmlDeviceGetTemperature");
    g_nvml.temp_thresh = (nvmlReturn_t(*)(nvmlDevice_t, int, unsigned *))nv_sym(lib, "nvmlDeviceGetTemperatureThreshold");
    g_nvml.power = (nvmlReturn_t(*)(nvmlDevice_t, unsigned *))nv_sym(lib, "nvmlDeviceGetPowerUsage");
    g_nvml.power_limit = (nvmlReturn_t(*)(nvmlDevice_t, unsigned *))nv_sym(lib, "nvmlDeviceGetEnforcedPowerLimit");
    g_nvml.fan = (nvmlReturn_t(*)(nvmlDevice_t, unsigned *))nv_sym(lib, "nvmlDeviceGetFanSpeed");
    g_nvml.clock = (nvmlReturn_t(*)(nvmlDevice_t, int, unsigned *))nv_sym(lib, "nvmlDeviceGetClockInfo");
    g_nvml.max_clock = (nvmlReturn_t(*)(nvmlDevice_t, int, unsigned *))nv_sym(lib, "nvmlDeviceGetMaxClockInfo");
    g_nvml.pcie_gen = (nvmlReturn_t(*)(nvmlDevice_t, unsigned *))nv_sym(lib, "nvmlDeviceGetCurrPcieLinkGeneration");
    g_nvml.pcie_width = (nvmlReturn_t(*)(nvmlDevice_t, unsigned *))nv_sym(lib, "nvmlDeviceGetCurrPcieLinkWidth");
    g_nvml.pcie_tput = (nvmlReturn_t(*)(nvmlDevice_t, int, unsigned *))nv_sym(lib, "nvmlDeviceGetPcieThroughput");
    g_nvml.utilization = (nvmlReturn_t(*)(nvmlDevice_t, nvmlUtilization_t *))nv_sym(lib, "nvmlDeviceGetUtilizationRates");

    if (!g_nvml.init || !g_nvml.count || !g_nvml.handle || !g_nvml.name)
        return false;
    if (g_nvml.init() != NVML_SUCCESS) return false;
    g_nvml.ok = true;
    return true;
}

static int nvml_poll(adapter *ads, int nad)
{
    unsigned n = 0, i;
    int matched = 0;
    int rn = 0, r, a;
    nvmlDevice_t devs[T2_MAX_ROWS];
    char names[T2_MAX_ROWS][96];
    const char *ad_names[GCM_MAX_ADAPTERS];
    const char *row_names[T2_MAX_ROWS];
    int map[T2_MAX_ROWS];

    if (!g_nvml.ok) return 0;
    if (g_nvml.count(&n) != NVML_SUCCESS || n == 0) return 0;
    for (i = 0; i < n && rn < T2_MAX_ROWS; i++) {
        nvmlDevice_t d;
        if (g_nvml.handle(i, &d) != NVML_SUCCESS) continue;
        memset(names[rn], 0, sizeof(names[rn]));
        if (!g_nvml.name ||
            g_nvml.name(d, names[rn], sizeof(names[rn]) - 1) != NVML_SUCCESS)
            continue;
        devs[rn] = d;
        rn++;
    }
    /* identical cards share a name, so match by ordinal, never by first hit */
    for (a = 0; a < nad; a++) ad_names[a] = ads[a].name;
    for (r = 0; r < rn; r++) row_names[r] = names[r];
    gcm_match_rows(ad_names, nad, row_names, rn, map);

    for (r = 0; r < rn; r++) {
        nvmlDevice_t d;
        unsigned v;
        a = map[r];
        if (a < 0) continue;
        d = devs[r];
            if (g_nvml.utilization) {
                nvmlUtilization_t u;
                memset(&u, 0, sizeof(u));
                if (g_nvml.utilization(d, &u) == NVML_SUCCESS) {
                    mval pdh = ads[a].s.gpu_util;
                    mval merged = util_max(pdh, mv((double)u.gpu));
                    if (pdh.valid && merged.valid && merged.v - pdh.v >= 20.0)
                        ads[a].s.unattributed = mv(merged.v - pdh.v);
                    ads[a].s.gpu_util = merged;
                }
            }
            if (g_nvml.temp && g_nvml.temp(d, NVML_TEMP_GPU, &v) == NVML_SUCCESS)
                ads[a].s.temp = mv((double)v);
            if (g_nvml.temp_thresh && g_nvml.temp_thresh(d, NVML_THRESH_SLOWDOWN, &v) == NVML_SUCCESS)
                ads[a].s.slowdown_temp = mv((double)v);
            if (g_nvml.power && g_nvml.power(d, &v) == NVML_SUCCESS)
                ads[a].s.power = mv((double)v / 1000.0);
            if (g_nvml.power_limit && g_nvml.power_limit(d, &v) == NVML_SUCCESS)
                ads[a].s.power_limit = mv((double)v / 1000.0);
            if (g_nvml.fan && g_nvml.fan(d, &v) == NVML_SUCCESS)
                ads[a].s.fan = mv((double)v);
            if (g_nvml.clock && g_nvml.clock(d, NVML_CLOCK_SM, &v) == NVML_SUCCESS)
                ads[a].s.gpu_clock = mv((double)v);
            if (g_nvml.clock && g_nvml.clock(d, NVML_CLOCK_MEM, &v) == NVML_SUCCESS)
                ads[a].s.mem_clock = mv((double)v);
            if (g_nvml.max_clock && g_nvml.max_clock(d, NVML_CLOCK_SM, &v) == NVML_SUCCESS)
                ads[a].s.max_sm_clock = mv((double)v);
            if (g_nvml.pcie_gen && g_nvml.pcie_gen(d, &v) == NVML_SUCCESS)
                ads[a].s.pcie_gen = mv((double)v);
            if (g_nvml.pcie_width && g_nvml.pcie_width(d, &v) == NVML_SUCCESS)
                ads[a].s.pcie_width = mv((double)v);
            if (g_nvml.pcie_tput) {
                unsigned tx = 0, rx = 0;
                if (g_nvml.pcie_tput(d, NVML_PCIE_TX, &tx) == NVML_SUCCESS)
                    ads[a].s.pcie_tx = mv((double)tx * 1024.0);
                if (g_nvml.pcie_tput(d, NVML_PCIE_RX, &rx) == NVML_SUCCESS)
                    ads[a].s.pcie_rx = mv((double)rx * 1024.0);
            }
        matched++;
    }
    return matched;
}

/* --------------------------------------------------------- nvidia-smi */

static const WCHAR *g_query =
    L"--query-gpu=index,name,driver_version,temperature.gpu,temperature.gpu.tlimit,"
    L"temperature.memory,utilization.gpu,utilization.memory,utilization.encoder,"
    L"utilization.decoder,memory.used,memory.total,power.draw,power.limit,"
    L"power.max_limit,clocks.sm,clocks.mem,clocks.max.sm,fan.speed,"
    L"pcie.link.gen.current,pcie.link.gen.max,pcie.link.width.current,"
    L"pcie.link.width.max,pcie.link.gen.gpucurrent";

static bool smi_path(WCHAR *out, size_t n)
{
    WCHAR sys[MAX_PATH];
    WCHAR pf[MAX_PATH];
    UINT len;
    BOOL wow = FALSE;

    IsWow64Process(GetCurrentProcess(), &wow);
    len = GetSystemDirectoryW(sys, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 32) {
        if (wow) {
            WCHAR *slash = wcsrchr(sys, L'\\');
            if (slash) *slash = 0;
            swprintf(out, n, L"%ls\\Sysnative\\nvidia-smi.exe", sys);
        } else {
            swprintf(out, n, L"%ls\\nvidia-smi.exe", sys);
        }
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return true;
    }
    len = GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH);
    if (len > 0 && len < MAX_PATH - 64) {
        swprintf(out, n, L"%ls\\NVIDIA Corporation\\NVSMI\\nvidia-smi.exe", pf);
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return true;
    }
    out[0] = 0;
    return false;
}

static double parse_num(const char *s, bool *ok)
{
    char tmp[64];
    char *end = NULL;
    size_t i;
    double v;

    *ok = false;
    while (*s == ' ') s++;
    if (!*s) return 0.0;
    if (strncmp(s, "[N/A]", 5) == 0 || strncmp(s, "N/A", 3) == 0) return 0.0;
    for (i = 0; i + 1 < sizeof(tmp) && s[i] && s[i] != ','; i++) tmp[i] = s[i];
    tmp[i] = 0;
    v = strtod(tmp, &end);
    if (end == tmp) return 0.0;
    *ok = true;
    return v;
}

/* Run nvidia-smi with the given query and return its stdout (malloc'd, NUL
   terminated), or NULL. One short-lived hidden process, 3 s cap. */
static char *run_smi(const WCHAR *args)
{
    WCHAR path[MAX_PATH];
    WCHAR cmdline[MAX_PATH + 512];
    SECURITY_ATTRIBUTES sa;
    HANDLE rd = NULL, wr = NULL;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    DWORD got = 0;

    if (!smi_path(path, MAX_PATH)) return NULL;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return NULL;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    swprintf(cmdline, MAX_PATH + 512, L"\"%ls\" %ls --format=csv,noheader,nounits",
             path, args);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = NULL;
    memset(&pi, 0, sizeof(pi));

    if (!CreateProcessW(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL,
                        NULL, &si, &pi)) {
        CloseHandle(rd);
        CloseHandle(wr);
        return NULL;
    }
    CloseHandle(wr);

    if (WaitForSingleObject(pi.hProcess, 3000) == WAIT_TIMEOUT)
        TerminateProcess(pi.hProcess, 1);

    for (;;) {
        char chunk[512];
        if (!ReadFile(rd, chunk, sizeof(chunk), &got, NULL) || got == 0) break;
        if (len + got + 1 > cap) {
            char *p;
            cap = (len + got + 1) * 2;
            p = (char *)realloc(buf, cap);
            if (!p) break;
            buf = p;
        }
        memcpy(buf + len, chunk, got);
        len += got;
    }
    if (buf) buf[len] = 0;
    CloseHandle(rd);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return buf;
}

static int smi_poll(adapter *ads, int nad, t2dev *out)
{
    char *buf;
    int matched = 0;
    int rn = 0, r, a;
    t2dev rows[T2_MAX_ROWS];
    char names[T2_MAX_ROWS][GCM_NAME_MAX];
    const char *ad_names[GCM_MAX_ADAPTERS];
    const char *row_names[T2_MAX_ROWS];
    int map[T2_MAX_ROWS];

    buf = run_smi(g_query);
    if (!buf) return -1;

    {
        char *line = buf;
        while (line && *line) {
            char *next = strchr(line, '\n');
            char *fields[32];
            int nf = 0;
            char *p = line;
            bool ok;
            double v;
            int idx;
            char name[GCM_NAME_MAX];
            int i;

            if (next) *next++ = 0;
            if (*line) {
                fields[nf++] = p;
                for (; *p && nf < 32; p++) {
                    if (*p == ',') {
                        *p = 0;
                        fields[nf++] = p + 1;
                    }
                }
                /* trim */
                for (i = 0; i < nf; i++) {
                    char *s = fields[i];
                    char *e;
                    while (*s == ' ') s++;
                    e = s + strlen(s);
                    while (e > s && (e[-1] == ' ' || e[-1] == '\r')) *--e = 0;
                    fields[i] = s;
                }
                if (nf >= 19 && rn < T2_MAX_ROWS) {
                    idx = (int)parse_num(fields[0], &ok);
                    (void)idx;
                    strncpy(name, fields[1], sizeof(name) - 1);
                    name[sizeof(name) - 1] = 0;
                    strncpy(names[rn], name, GCM_NAME_MAX - 1);
                    names[rn][GCM_NAME_MAX - 1] = 0;
                    memset(&rows[rn], 0, sizeof(rows[rn]));
                    rows[rn].t = plat_now();
                    rows[rn].valid = true;
                    strncpy(rows[rn].name, name, GCM_NAME_MAX - 1);
                    v = parse_num(fields[3], &ok);
                    if (ok) rows[rn].temp = v;
                    v = parse_num(fields[4], &ok);
                    if (ok) rows[rn].tlimit = v;
                    v = parse_num(fields[5], &ok);
                    if (ok) rows[rn].mem_temp = v;
                    v = parse_num(fields[11], &ok);
                    if (ok) rows[rn].mem_total = v * 1048576.0;
                    v = parse_num(fields[6], &ok);
                    if (ok) rows[rn].util = v;
                    v = parse_num(fields[12], &ok);
                    if (ok) rows[rn].power = v;
                    v = parse_num(fields[13], &ok);
                    if (ok) rows[rn].limit = v;
                    else {
                        v = parse_num(fields[14], &ok);
                        if (ok) rows[rn].limit = v;
                    }
                    v = parse_num(fields[15], &ok);
                    if (ok) rows[rn].clk_sm = v;
                    v = parse_num(fields[16], &ok);
                    if (ok) rows[rn].clk_mem = v;
                    v = parse_num(fields[17], &ok);
                    if (ok) rows[rn].clk_max_sm = v;
                    v = parse_num(fields[18], &ok);
                    if (ok) rows[rn].fan = v;
                    v = parse_num(fields[19], &ok);
                    if (ok) rows[rn].gen = (int)v;
                    v = parse_num(fields[20], &ok);
                    if (ok) rows[rn].gen_max = (int)v;
                    v = parse_num(fields[21], &ok);
                    if (ok) rows[rn].width = (int)v;
                    v = parse_num(fields[22], &ok);
                    if (ok) rows[rn].width_max = (int)v;
                    rn++;
                }
            }
            line = next;
        }
    }
    free(buf);

    /* identical cards share a name: pair the k-th adapter with that name to the
       k-th row with that name, so no card is overwritten by its twin */
    for (a = 0; a < nad; a++) ad_names[a] = ads[a].name;
    for (r = 0; r < rn; r++) row_names[r] = names[r];
    gcm_match_rows(ad_names, nad, row_names, rn, map);
    for (r = 0; r < rn; r++) {
        a = map[r];
        if (a < 0) continue;
        out[a] = rows[r];
        matched++;
    }
    return matched;
}

/* Per-process compute utilisation, when NVIDIA accounting is enabled
   (`nvidia-smi -am 1`, admin, persists until disabled). Without it the query
   returns no rows and per-process numbers stay PDH-only. */
static void smi_accounted(tier2 *t)
{
    char *buf;
    char *line;

    if (t->acct_off) return;
    buf = run_smi(L"--query-accounted-apps=pid,gpu_util,mem_util");
    if (!buf) {
        t->acct_off = true;
        return;
    }

    EnterCriticalSection(&t->lock);
    t->acct_count = 0;
    line = buf;
    while (line && *line) {
        char *next = strchr(line, 10);
        char *fields[8];
        int nf = 0;
        char *p = line;
        char *comma;

        if (next) *next++ = 0;
        fields[nf++] = p;
        for (comma = p; *comma && nf < 8; comma++) {
            if (*comma == ',') {
                *comma = 0;
                fields[nf++] = comma + 1;
            }
        }
        if (nf >= 2 && t->acct_count < 64) {
            uint32_t pid = (uint32_t)strtoul(fields[0], NULL, 10);
            bool ok = false;
            double v = parse_num(fields[1], &ok);
            if (pid && ok) {
                int i = t->acct_count++;
                t->acct[i].pid = pid;
                t->acct[i].gpu = v;
                t->acct[i].t = plat_now();
            }
        }
        line = next;
    }
    if (t->acct_count == 0 && ++t->acct_empty >= 3)
        t->acct_off = true; /* accounting disabled; stop asking */
    LeaveCriticalSection(&t->lock);
    free(buf);
}

bool t2_process_util(tier2 *t, uint32_t pid, gcm_time now, double *out)
{
    int i;
    bool found = false;

    if (!t || !t->acct_count) return false;
    EnterCriticalSection(&t->lock);
    for (i = 0; i < t->acct_count; i++) {
        if (t->acct[i].pid == pid &&
            gcmt_diff_ns(now, t->acct[i].t) <= T2_STALE_NS) {
            *out = t->acct[i].gpu;
            found = true;
            break;
        }
    }
    LeaveCriticalSection(&t->lock);
    return found;
}

/* ---------------------------------------------------------------- thread */

/* The worker needs the adapter list; keep a copy for the thread. */
static adapter *g_thread_ads;
static int g_thread_nad;

static DWORD WINAPI t2_worker(LPVOID param)
{
    tier2 *t = (tier2 *)param;
    for (;;) {
        t2dev fresh[GCM_MAX_ADAPTERS];
        int i, n;
        gcm_time now;

        memset(fresh, 0, sizeof(fresh));
        n = smi_poll(g_thread_ads, g_thread_nad, fresh);
        if (n > 0) smi_accounted(t);
        now = plat_now();
        EnterCriticalSection(&t->lock);
        if (n > 0) {
            for (i = 0; i < GCM_MAX_ADAPTERS; i++) {
                if (fresh[i].valid) {
                    fresh[i].t = now;
                    t->dev[i] = fresh[i];
                }
            }
            t->failures = 0;
        } else {
            t->failures++;
            if (t->failures >= 3 && !t->disabled) {
                t->disabled = true;
                t->have_msg = true;
                wcsncpy(t->msg, L"nvidia-smi unavailable - tier 2 disabled", 159);
                t->msg[159] = 0;
            }
        }
        LeaveCriticalSection(&t->lock);

        if (WaitForSingleObject(t->stop, T2_POLL_MS) == WAIT_OBJECT_0) break;
    }
    return 0;
}

/* ------------------------------------------------------------------ API */

tier2 *t2_create(int mode, adapter *ads, int nad)
{
    tier2 *t = (tier2 *)calloc(1, sizeof(tier2));
    int i;

    if (!t) return NULL;
    InitializeCriticalSection(&t->lock);
    t->mode = mode;
    for (i = 0; i < nad && i < GCM_MAX_ADAPTERS; i++)
        ads[i].fan_present = !ads[i].integrated;
    if (mode == 0) return t;

    if (mode != 2 && nvml_load()) {  /* mode 2 = force the nvidia-smi worker */
        t->active = 1;
        return t;
    }
    /* rank 2: subprocess on a worker thread */
    t->active = 2;
    g_thread_ads = ads;
    g_thread_nad = nad;
    t->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (t->stop)
        t->thread = CreateThread(NULL, 0, t2_worker, t, 0, NULL);
    return t;
}

void t2_destroy(tier2 *t)
{
    if (!t) return;
    if (t->stop) SetEvent(t->stop);
    if (t->thread) {
        WaitForSingleObject(t->thread, 2000);
        CloseHandle(t->thread);
    }
    if (t->stop) CloseHandle(t->stop);
    if (g_nvml.ok && g_nvml.shutdown) g_nvml.shutdown();
    if (g_nvml.lib) FreeLibrary(g_nvml.lib);
    memset(&g_nvml, 0, sizeof(g_nvml));
    DeleteCriticalSection(&t->lock);
    free(t);
}

bool t2_active(const tier2 *t)
{
    return t && t->active != 0 && !t->disabled;
}

int t2_mode(const tier2 *t)
{
    return t ? t->active : 0;
}

bool t2_take_message(tier2 *t, WCHAR *out, size_t n)
{
    bool have;
    if (!t) return false;
    EnterCriticalSection(&t->lock);
    have = t->have_msg;
    if (have) {
        wcsncpy(out, t->msg, n - 1);
        out[n - 1] = 0;
        t->have_msg = false;
    }
    LeaveCriticalSection(&t->lock);
    return have;
}

void t2_apply(tier2 *t, adapter *ads, int nad, gcm_time now)
{
    int i;

    if (!t || t->mode == 0) return;

    if (t->active == 1) {
        if (!t->disabled) nvml_poll(ads, nad);
        return;
    }
    if (t->active != 2 || t->disabled) return;

    EnterCriticalSection(&t->lock);
    for (i = 0; i < nad && i < GCM_MAX_ADAPTERS; i++) {
        t2dev *d = &t->dev[i];
        sample *s;
        if (!d->valid) continue;
        if (gcmt_diff_ns(now, d->t) > T2_STALE_NS) continue;
        s = &ads[i].s;
        /* compute kernels bypass the WDDM engine counters on some drivers, so
           the vendor number is a floor, never a replacement. The gap between
           the two is work no process can be charged for. */
        {
            mval pdh = s->gpu_util;
            mval merged = util_max(pdh, mv(d->util));
            if (pdh.valid && merged.valid && merged.v - pdh.v >= 20.0)
                s->unattributed = mv(merged.v - pdh.v);
            s->gpu_util = merged;
        }
        if (d->temp > 0.0) s->temp = mv(d->temp);
        if (d->tlimit > 0.0) s->slowdown_temp = mv(d->tlimit);
        if (d->mem_temp > 0.0) s->mem_temp = mv(d->mem_temp);
        if (d->fan > 0.0) s->fan = mv(d->fan);
        if (d->power > 0.0) s->power = mv(d->power);
        if (d->limit > 0.0) s->power_limit = mv(d->limit);
        if (d->clk_sm > 0.0) s->gpu_clock = mv(d->clk_sm);
        if (d->clk_mem > 0.0) s->mem_clock = mv(d->clk_mem);
        if (d->clk_max_sm > 0.0) s->max_sm_clock = mv(d->clk_max_sm);
        if (d->gen > 0) s->pcie_gen = mv(d->gen);
        if (d->width > 0) s->pcie_width = mv(d->width);
        if (d->mem_total > 0.0 && d->mem_total > (double)ads[i].vram_total) {
            ads[i].vram_total = (uint64_t)d->mem_total;
            s->vram_total = mv(d->mem_total);
            if (s->vram_used.valid) {
                s->vram_free = mv(s->vram_used.v < d->mem_total
                                      ? d->mem_total - s->vram_used.v
                                      : 0.0);
                s->mem_util = mv(clamp100(s->vram_used.v * 100.0 / d->mem_total));
            }
        }
        if (d->gen_max > 0) s->pcie_gen_max = mv(d->gen_max);
        if (d->width_max > 0) s->pcie_width_max = mv(d->width_max);
    }
    LeaveCriticalSection(&t->lock);
}
