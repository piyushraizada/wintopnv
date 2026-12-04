/* nvtop4win - platform/process.c : process metadata, CPU time, memory, terminate. */
#include "platform.h"

#include <psapi.h>
#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#pragma warning(disable : 4191) /* GetProcAddress cast is intentional */

#define META_SLOTS 512
#define META_TTL_NS (10LL * 1000000000LL)

static proc_meta g_meta[META_SLOTS];

typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} ustring;

typedef LONG(NTAPI *nt_query_info)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static nt_query_info g_ntqip;
static bool g_ntqip_tried;

static nt_query_info get_ntqip(void)
{
    if (!g_ntqip_tried) {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        g_ntqip_tried = true;
        if (nt)
            g_ntqip = (nt_query_info)GetProcAddress(nt, "NtQueryInformationProcess");
    }
    return g_ntqip;
}

void procmeta_reset(void)
{
    memset(g_meta, 0, sizeof(g_meta));
}

uint32_t plat_self_pid(void)
{
    return (uint32_t)GetCurrentProcessId();
}

uint32_t plat_cpu_count(void)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
}

/* Protected processes (System, csrss, ...) refuse OpenProcess, but the toolhelp
   snapshot lists their image names without touching them. */
static void toolhelp_name(uint32_t pid, WCHAR *out, size_t n)
{
    HANDLE snap;
    PROCESSENTRY32W pe;

    out[0] = 0;
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                wcsncpy(out, pe.szExeFile, n - 1);
                out[n - 1] = 0;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

static void meta_fill(proc_meta *m, uint32_t pid, gcm_time now);

proc_meta *procmeta_get(uint32_t pid, gcm_time now)
{
    int i, slot = -1, oldest_i = 0;
    int64_t oldest;

    for (i = 0; i < META_SLOTS; i++) {
        if (g_meta[i].pid == pid) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (i = 0; i < META_SLOTS; i++) {
            if (g_meta[i].pid == 0) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        oldest = gcmt_diff_ns(now, g_meta[0].last_use);
        for (i = 1; i < META_SLOTS; i++) {
            int64_t age = gcmt_diff_ns(now, g_meta[i].last_use);
            if (age > oldest) {
                oldest = age;
                oldest_i = i;
            }
        }
        slot = oldest_i;
    }
    if (g_meta[slot].pid != pid) {
        memset(&g_meta[slot], 0, sizeof(g_meta[slot]));
        g_meta[slot].pid = pid;
        g_meta[slot].expiry = now; /* forces the fill below */
    }
    g_meta[slot].last_use = now;
    if (gcmt_diff_ns(now, g_meta[slot].expiry) >= 0)
        meta_fill(&g_meta[slot], pid, now);
    return &g_meta[slot];
}

void proc_drop(uint32_t pid)
{
    int i;
    for (i = 0; i < META_SLOTS; i++) {
        if (g_meta[i].pid == pid)
            memset(&g_meta[i], 0, sizeof(g_meta[i]));
    }
}

static void meta_fill(proc_meta *m, uint32_t pid, gcm_time now)
{
    HANDLE h;
    WCHAR buf[GCM_CMD_MAX];
    DWORD len;
    FILETIME c, e, k, u;
    bool had_times = m->have_times; /* a TTL refresh must not drop the baseline */

    m->expiry = gcmt_add_ns(now, META_TTL_NS);
    m->valid = false;
    m->user_valid = false;
    m->image[0] = 0;
    m->cmdline[0] = 0;
    m->user[0] = 0;

    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        toolhelp_name(pid, m->image, GCM_NAME_MAX);
        if (!m->image[0]) wcscpy(m->image, L"?");
        wcscpy(m->cmdline, L"");
        wcscpy(m->user, L"N/A");
        return;
    }

    len = GCM_NAME_MAX;
    if (QueryFullProcessImageNameW(h, 0, buf, &len)) {
        const WCHAR *base = buf;
        const WCHAR *p;
        for (p = buf; *p; p++) {
            if (*p == L'\\' || *p == L'/') base = p + 1;
        }
        wcsncpy(m->image, base, GCM_NAME_MAX - 1);
        m->image[GCM_NAME_MAX - 1] = 0;
        m->valid = true;
    } else {
        wcscpy(m->image, L"?");
    }

    {
        nt_query_info fn = get_ntqip();
        if (fn) {
            ULONG need = 0;
            unsigned char *b;
            LONG st;
            fn(h, 60, NULL, 0, &need);
            if (need == 0) need = 4096;
            b = (unsigned char *)malloc((size_t)need + 16);
            if (b) {
                st = fn(h, 60, b, need, &need);
                if (st >= 0) {
                    ustring *us = (ustring *)b;
                    if (us->Buffer && us->Length > 0) {
                        int n = (int)(us->Length / sizeof(WCHAR));
                        if (n > GCM_CMD_MAX - 1) n = GCM_CMD_MAX - 1;
                        memcpy(m->cmdline, us->Buffer, (size_t)n * sizeof(WCHAR));
                        m->cmdline[n] = 0;
                    }
                }
                free(b);
            }
        }
    }
    if (!m->cmdline[0]) {
        wcsncpy(m->cmdline, m->image, GCM_CMD_MAX - 1);
        m->cmdline[GCM_CMD_MAX - 1] = 0;
    }

    {
        HANDLE tok = NULL;
        if (OpenProcessToken(h, TOKEN_QUERY, &tok)) {
            BYTE sidbuf[256];
            DWORD ret = 0;
            if (GetTokenInformation(tok, TokenUser, sidbuf, sizeof(sidbuf), &ret)) {
                TOKEN_USER *tu = (TOKEN_USER *)sidbuf;
                WCHAR name[128];
                WCHAR dom[128];
                DWORD nl = 128, dl = 128;
                SID_NAME_USE use;
                if (LookupAccountSidW(NULL, tu->User.Sid, name, &nl, dom, &dl, &use)) {
                    wcsncpy(m->user, name, GCM_USER_MAX - 1);
                    m->user[GCM_USER_MAX - 1] = 0;
                    m->user_valid = true;
                }
            }
            CloseHandle(tok);
        }
        if (!m->user_valid) wcscpy(m->user, L"N/A");
    }

    if (!had_times) {
        m->have_times = false;
        m->cpu_primed = false;
    }
    if (GetProcessTimes(h, &c, &e, &k, &u)) {
        if (!had_times) {
            m->ktime = ((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime;
            m->utime = ((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime;
            m->have_times = true;
            m->cpu_primed = false;
            m->t_times = now;
        }
    }
    CloseHandle(h);
}

mval procmeta_cpu(proc_meta *m, gcm_time now)
{
    HANDLE h;
    FILETIME c, e, k, u;
    uint64_t kt, ut;
    int64_t dwall;
    double delta_ns, pct;
    uint32_t ncpu;

    if (!m) return mv_bad();
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, m->pid);
    if (!h) return mv_bad();
    if (!GetProcessTimes(h, &c, &e, &k, &u)) {
        CloseHandle(h);
        return mv_bad();
    }
    CloseHandle(h);
    kt = ((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime;
    ut = ((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime;
    if (!m->have_times) {
        m->ktime = kt;
        m->utime = ut;
        m->have_times = true;
        m->cpu_primed = false;
        m->t_times = now;
        return mv_bad();
    }
    dwall = gcmt_diff_ns(now, m->t_times);
    if (dwall <= 0) return mv_bad();
    if (!m->cpu_primed) {
        m->ktime = kt;
        m->utime = ut;
        m->t_times = now;
        m->cpu_primed = true;
        return mv_bad(); /* first observation of a pid has no delta */
    }
    delta_ns = (double)((kt - m->ktime) + (ut - m->utime)) * 100.0;
    m->ktime = kt;
    m->utime = ut;
    m->t_times = now;
    ncpu = plat_cpu_count();
    pct = 100.0 * delta_ns / ((double)dwall * (double)ncpu);
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    return mv(pct);
}

bool proc_host_mem(uint32_t pid, uint64_t *out)
{
    HANDLE h;
    PROCESS_MEMORY_COUNTERS pmc;
    bool ok = false;

    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) return false;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(h, &pmc, sizeof(pmc))) {
        *out = (uint64_t)pmc.WorkingSetSize;
        ok = true;
    }
    CloseHandle(h);
    return ok;
}

/* ---------------------------------------------------------------- kill */

typedef struct {
    DWORD pid;
    int   posted;
} kill_ctx;

static BOOL CALLBACK kill_enum(HWND hwnd, LPARAM lp)
{
    kill_ctx *ctx = (kill_ctx *)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid) {
        if (PostMessageW(hwnd, WM_CLOSE, 0, 0)) ctx->posted++;
    }
    return TRUE;
}

bool proc_kill(uint32_t pid, bool graceful, DWORD *err)
{
    HANDLE h;
    DWORD start;

    if (err) *err = 0;
    if (pid == 0 || pid == 4 || pid == plat_self_pid()) {
        if (err) *err = ERROR_ACCESS_DENIED;
        return false;
    }

    if (graceful) {
        kill_ctx ctx;
        ctx.pid = pid;
        ctx.posted = 0;
        EnumWindows(kill_enum, (LPARAM)&ctx);
        start = GetTickCount();
        while (GetTickCount() - start < 5000) {
            h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!h) break; /* already gone */
            {
                DWORD w = WaitForSingleObject(h, 100);
                CloseHandle(h);
                if (w == WAIT_OBJECT_0) return true;
            }
        }
    }

    h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!h) {
        if (err) *err = GetLastError();
        return false;
    }
    if (!TerminateProcess(h, 1)) {
        if (err) *err = GetLastError();
        CloseHandle(h);
        return false;
    }
    WaitForSingleObject(h, 1000);
    CloseHandle(h);
    proc_drop(pid);
    return true;
}

void plat_sysmem(uint64_t *total, uint64_t *avail)
{
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    *total = 0;
    *avail = 0;
    if (GlobalMemoryStatusEx(&ms)) {
        *total = ms.ullTotalPhys;
        *avail = ms.ullAvailPhys;
    }
}
