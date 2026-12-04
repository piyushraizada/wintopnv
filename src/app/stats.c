/* wintopnv - stats panel implementation. */
#include "stats.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define STATS_CLASS L"WintopnvStats"
#define STATS_ROWS  12

typedef struct {
    sampler *sm;
    int      dev;
    HFONT    font;
} stats_inst;

typedef struct { WCHAR label[64], value[96]; } stat_row;

static void add_row(stat_row *rows, int *n, const WCHAR *label, const WCHAR *value)
{
    if (*n >= STATS_ROWS) return;
    wcsncpy(rows[*n].label, label, 63);
    rows[*n].label[63] = 0;
    wcsncpy(rows[*n].value, value, 95);
    rows[*n].value[95] = 0;
    (*n)++;
}

static int collect_rows(stats_inst *g, stat_row *rows)
{
    int n = 0;
    if (!g || !g->sm) return 0;
    sampler_lock(g->sm);
    if (g->dev >= 0 && g->dev < g->sm->nad) {
        const adapter *a = &g->sm->ads[g->dev];
        const sample *s = &a->s;
        WCHAR b[96], c[96];

        /* utilisation */
        if (s->gpu_util.valid) swprintf(b, 96, L"%d%%", (int)(s->gpu_util.v + 0.5));
        else fmt_na(b, 96);
        add_row(rows, &n, L"Utilization", b);

        /* dedicated memory */
        if (s->vram_used.valid) {
            WCHAR u[96], t[96];
            fmt_bytes(s->vram_used.v, false, u, 96);
            if (s->vram_total.valid) {
                fmt_bytes(s->vram_total.v, false, t, 96);
                swprintf(b, 96, L"%s / %s", u, t);
            } else {
                swprintf(b, 96, L"%s", u);
            }
            add_row(rows, &n, L"Dedicated memory", b);
        } else {
            fmt_na(b, 96);
            add_row(rows, &n, L"Dedicated memory", b);
        }

        /* temperature */
        if (s->temp.valid) fmt_temp(s->temp.v, false, b, 96);
        else fmt_na(b, 96);
        add_row(rows, &n, L"Temperature", b);

        /* fan */
        if (a->fan_present && s->fan.valid) swprintf(b, 96, L"%d%%", (int)(s->fan.v + 0.5));
        else if (!a->fan_present) swprintf(b, 96, L"N/A");
        else fmt_na(b, 96);
        add_row(rows, &n, L"Fan speed", b);

        /* power draw / limit */
        if (s->power.valid) {
            WCHAR p[96];
            fmt_power(s->power.v, p, 96);
            if (s->power_limit.valid) {
                fmt_power(s->power_limit.v, c, 96);
                swprintf(b, 96, L"%s / %s", p, c);
            } else {
                swprintf(b, 96, L"%s", p);
            }
        } else fmt_na(b, 96);
        add_row(rows, &n, L"Power (draw/limit)", b);

        /* clocks */
        if (s->gpu_clock.valid) fmt_clock(s->gpu_clock.v, b, 96);
        else fmt_na(b, 96);
        add_row(rows, &n, L"GPU core clock", b);

        if (s->mem_clock.valid) fmt_clock(s->mem_clock.v, b, 96);
        else fmt_na(b, 96);
        add_row(rows, &n, L"Memory clock", b);

        /* bus */
        if (s->pcie_gen.valid && s->pcie_width.valid) {
            WCHAR gmax[32], wmax[32], gc[32], wc[32];
            swprintf(gc, 32, L"%.0f", s->pcie_gen.v);
            swprintf(wc, 32, L"%.0f", s->pcie_width.v);
            if (s->pcie_gen_max.valid && s->pcie_width_max.valid) {
                swprintf(gmax, 32, L"%.0f", s->pcie_gen_max.v);
                swprintf(wmax, 32, L"%.0f", s->pcie_width_max.v);
                swprintf(b, 96, L"PCIe %s x%s (max %s x%s)", gc, wc, gmax, wmax);
            } else {
                swprintf(b, 96, L"PCIe %s x%s", gc, wc);
            }
        } else fmt_na(b, 96);
        add_row(rows, &n, L"Bus", b);

        /* driver */
        swprintf(b, 96, L"%u.%u.%u.%u", a->driver[0], a->driver[1],
                 a->driver[2], a->driver[3]);
        add_row(rows, &n, L"Driver version", b);

        /* device id */
        swprintf(b, 96, L"0x%04X:0x%04X", a->vendor_id, a->device_id);
        add_row(rows, &n, L"Device id", b);
    }
    sampler_unlock(g->sm);
    return n;
}

static void stats_paint(HWND hwnd, HDC hdc)
{
    stats_inst *g = (stats_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    RECT rc;
    HDC mem;
    HBITMAP bmp, old;
    stat_row rows[STATS_ROWS];
    int n, i, y, line_h, label_x, value_x;

    GetClientRect(hwnd, &rc);
    if (rc.right < 8 || rc.bottom < 8) return;
    mem = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    old = (HBITMAP)SelectObject(mem, bmp);
    FillRect(mem, &rc, (HBRUSH)(COLOR_3DFACE + 1));

    n = collect_rows(g, rows);
    if (g && g->font) SelectObject(mem, g->font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, GetSysColor(COLOR_WINDOWTEXT));

    {
        TEXTMETRICW tm;
        line_h = (g && g->font && GetTextMetricsW(mem, &tm)) ? tm.tmHeight + 4 : 19;
    }
    /* one line per row, label left, value at 45 % */
    label_x = 2;
    value_x = rc.right * 45 / 100;
    y = 2;
    for (i = 0; i < n; i++) {
        RECT r1 = { label_x, y, value_x - 4, y + line_h };
        RECT r2 = { value_x, y, rc.right - 2, y + line_h };
        if (y > rc.bottom - 2) break;
        DrawTextW(mem, rows[i].label, -1, &r1,
                  DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextW(mem, rows[i].value, -1, &r2,
                  DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        y += line_h + 3;
    }
    if (n == 0) {
        RECT r = { label_x, 2, rc.right - 2, 2 + line_h };
        DrawTextW(mem, L"Collecting data...", -1, &r, DT_LEFT | DT_SINGLELINE);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK stats_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCCREATE: {
        stats_inst *g = (stats_inst *)calloc(1, sizeof(stats_inst));
        if (!g) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)g);
        return TRUE;
    }
    case WM_NCDESTROY:
        free((void *)GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        stats_paint(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETFONT: {
        stats_inst *g = (stats_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (g) g->font = (HFONT)wp;
        return 0;
    }
    case WM_GETDLGCODE:
        return DLGC_STATIC;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void stats_register(HINSTANCE hinst)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = stats_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = STATS_CLASS;
    RegisterClassW(&wc);
}

HWND stats_create(HINSTANCE hinst, HWND parent, int id)
{
    return CreateWindowExW(0, STATS_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, hinst, NULL);
}

void stats_set_source(HWND hwnd, sampler *sm, int dev_idx)
{
    stats_inst *g = hwnd ? (stats_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA) : NULL;
    if (g) { g->sm = sm; g->dev = dev_idx; }
}
