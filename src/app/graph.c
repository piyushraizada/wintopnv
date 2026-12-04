/* wintopnv - graph control implementation. Double-buffered GDI, no GDI+
   (the exe stays single-DLL-of-the-OS friendly). */
#include "graph.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define GRAPH_CLASS  L"WintopnvGraph"
#define GRAPH_PTS    512

typedef struct {
    sampler    *sm;
    int         dev;
    graph_kind  kind;
    HFONT       font;
    HFONT       axis_font;   /* smaller, for y-axis tick labels */
} graph_inst;

typedef struct {
    int      n;
    double   v[GRAPH_PTS];
    int64_t  t[GRAPH_PTS];   /* ns before newest sample */
} snap;

static void graph_snapshot(const graph_inst *g, snap *sn, double *scale,
                           WCHAR *caption, size_t cn, WCHAR *readout, size_t rn)
{
    const adapter *a;
    const history *h;
    gcm_time t_last;
    int i;

    caption[0] = 0;
    readout[0] = 0;
    scale[0] = 100.0;
    sn->n = 0;
    if (!g || !g->sm) return;

    sampler_lock(g->sm);
    if (g->dev < 0 || g->dev >= g->sm->nad) { sampler_unlock(g->sm); return; }
    a = &g->sm->ads[g->dev];

    if (g->kind == GRAPH_PCT) {
        mval v = model_metric_value((adapter *)a, MET_GPURATE);
        h = adapter_history((adapter *)a, MET_GPURATE);
        swprintf(caption, cn, L"%s Utilization", a->wname);
        if (v.valid) swprintf(readout, rn, L"%d%%", (int)(v.v + 0.5));
        else fmt_na(readout, rn);
        scale[0] = 100.0;
    } else {
        mval used = a->s.vram_used, total = a->s.vram_total;
        double mx = 0.0;
        h = &g->sm->vram_hist[g->dev];
        if (total.valid && total.v > 0) scale[0] = total.v;
        else {
            for (i = 0; i < h->count; i++) {
                const hist_pt *p = history_at(h, i);
                if (p && p->valid && p->v > mx) mx = p->v;
            }
            scale[0] = mx > 0 ? mx : 1.0;
        }
        swprintf(caption, cn, L"Dedicated GPU memory");
        if (used.valid) {
            WCHAR u[48], t[48];
            fmt_bytes(used.v, false, u, sizeof(u) / sizeof(WCHAR));
            if (total.valid) fmt_bytes(total.v, false, t, sizeof(t) / sizeof(WCHAR));
            else fmt_na(t, sizeof(t) / sizeof(WCHAR));
            swprintf(readout, rn, L"%s / %s", u, t);
        } else fmt_na(readout, rn);
    }

    /* newest timestamp anchors the x-axis so the trace does not drift */
    {
        const hist_pt *last = h && h->count ? history_at(h, h->count - 1) : NULL;
        if (!last) { sampler_unlock(g->sm); return; }
        t_last = last->t;
    }
    for (i = h->count - 1; i >= 0 && sn->n < GRAPH_PTS; i--) {
        const hist_pt *p = history_at(h, i);
        int64_t age;
        if (!p) continue;
        age = gcmt_diff_ns(t_last, p->t);
        if (age > GRAPH_WINDOW_NS) break;
        if (!p->valid) continue;
        sn->v[sn->n] = p->v;
        sn->t[sn->n] = age;      /* ns before newest */
        sn->n++;
    }
    /* reverse to left-to-right order */
    for (i = 0; i < sn->n / 2; i++) {
        double tvd = sn->v[i]; int64_t ttd = sn->t[i];
        sn->v[i] = sn->v[sn->n - 1 - i]; sn->t[i] = sn->t[sn->n - 1 - i];
        sn->v[sn->n - 1 - i] = tvd; sn->t[sn->n - 1 - i] = ttd;
    }
    sampler_unlock(g->sm);
}

static void graph_paint(HWND hwnd, HDC hdc)
{
    graph_inst *g = (graph_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    RECT rc;
    HDC mem;
    HBITMAP bmp, old;
    HBRUSH white, fillbr, gridbr;
    HPEN gridpen, linepen, borderpen, oldpen;
    snap sn;
    double scale;
    WCHAR caption[256], readout[96];
    int w, h, i;
    int inset = 1;
    int top = inset, plot_h;

    GetClientRect(hwnd, &rc);
    w = rc.right; h = rc.bottom;
    if (w < 8 || h < 8) return;

    mem = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, w, h);
    old = (HBITMAP)SelectObject(mem, bmp);

    white = (HBRUSH)GetStockObject(WHITE_BRUSH);
    FillRect(mem, &rc, white);

    graph_snapshot(g, &sn, &scale, caption,
                   sizeof(caption) / sizeof(WCHAR), readout,
                   sizeof(readout) / sizeof(WCHAR));

    /* Reserve a header band for the caption line (Task Manager style): the
       trace peaks at 100% inside the plot below it, so a busy GPU can never
       paint over the name. */
    if (g && g->font) {
        SIZE cap;
        SelectObject(mem, g->font);
        GetTextExtentPoint32W(mem, L"Apg", 3, &cap);
        top = inset + cap.cy + 5;
    }
    plot_h = h - top - inset - 1;
    if (plot_h < 4) {          /* degenerate: no room for header + plot */
        top = inset;
        plot_h = h - 2 * inset - 1;
    }

    /* grid: four bands */
    gridpen = CreatePen(PS_DOT, 1, RGB(180, 180, 180));
    oldpen = (HPEN)SelectObject(mem, gridpen);
    for (i = 1; i <= 3; i++) {
        int y = top + plot_h * i / 4;
        MoveToEx(mem, inset, y, NULL);
        LineTo(mem, w - inset, y);
    }
    SelectObject(mem, oldpen);
    DeleteObject(gridpen);

    if (g && sn.n > 0) {
        POINT pts[GRAPH_PTS];
        POINT poly[(GRAPH_PTS * 2) + 3];
        int np = 0;
        int base = h - inset - 1;
        COLORREF fillc = g->kind == GRAPH_PCT ? RGB(158, 202, 94)
                                              : RGB(110, 160, 214);
        COLORREF linec = g->kind == GRAPH_PCT ? RGB(96, 140, 40)
                                              : RGB(50, 100, 160);
        for (i = 0; i < sn.n; i++) {
            double frac = (double)sn.t[i] / (double)GRAPH_WINDOW_NS; /* 1..0 */
            int x = inset + (int)((1.0 - frac) * (w - 2 * inset - 1) + 0.5);
            double vv = sn.v[i] / scale;
            int y;
            if (vv > 1.0) vv = 1.0;
            if (vv < 0.0) vv = 0.0;
            y = base - (int)(vv * (plot_h - 2) + 0.5);
            pts[np].x = x; pts[np].y = y;
            np++;
        }
        /* polygon: baseline under first point, trace, baseline after last */
        {
            int k = 0;
            poly[k].x = pts[0].x;       poly[k].y = base; k++;
            for (i = 0; i < np; i++) { poly[k] = pts[i]; k++; }
            poly[k].x = pts[np - 1].x;  poly[k].y = base; k++;
            fillbr = CreateSolidBrush(fillc);
            /* flat top on a single point keeps it visible */
            if (np == 1) { poly[1].y = pts[0].y; poly[2].x = pts[0].x + 1; }
            Polygon(mem, poly, k);
            DeleteObject(fillbr);
        }
        linepen = CreatePen(PS_SOLID, 2, linec);
        oldpen = (HPEN)SelectObject(mem, linepen);
        if (np > 1) Polyline(mem, pts, np);
        else {
            MoveToEx(mem, pts[0].x, pts[0].y, NULL);
            LineTo(mem, pts[0].x + 1, pts[0].y);
        }
        SelectObject(mem, oldpen);
        DeleteObject(linepen);
    }

    /* y-axis tick labels, right edge: percent for utilisation, bytes for
       memory. Drawn over the trace so they stay readable when it climbs. */
    if (g && g->sm && g->axis_font && h >= 40 &&
        (g->kind == GRAPH_PCT || scale > 1.0)) {
        HFONT of = (HFONT)SelectObject(mem, g->axis_font);
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, RGB(90, 90, 90));
        for (i = 0; i <= 4; i++) {
            int y = top + plot_h * i / 4;
            WCHAR lab[48];
            RECT lr;
            SIZE ms;
            if (g->kind == GRAPH_PCT)
                swprintf(lab, sizeof(lab) / sizeof(WCHAR), L"%d%%",
                         100 - 25 * i);
            else
                fmt_bytes(scale * (1.0 - i / 4.0), false, lab,
                          sizeof(lab) / sizeof(WCHAR));
            GetTextExtentPoint32W(mem, lab, (int)wcslen(lab), &ms);
            lr.right = w - 6;
            lr.left = lr.right - ms.cx - 4;
            lr.top = (i == 0) ? y + 2 : y - ms.cy - 2;
            lr.bottom = lr.top + ms.cy;
            DrawTextW(mem, lab, -1, &lr, DT_RIGHT | DT_TOP | DT_SINGLELINE);
        }
        SelectObject(mem, of);
    }

    /* border */
    borderpen = CreatePen(PS_SOLID, 1, RGB(120, 120, 120));
    oldpen = (HPEN)SelectObject(mem, borderpen);
    gridbr = (HBRUSH)GetStockObject(NULL_BRUSH);
    SelectObject(mem, gridbr);
    Rectangle(mem, 0, 0, w, h);
    SelectObject(mem, oldpen);
    DeleteObject(borderpen);

    /* caption + readout */
    if (g && g->font) SelectObject(mem, g->font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(16, 16, 16));
    {
        RECT tr;
        WCHAR line[384];
        tr.left = 6; tr.top = 4; tr.right = w - 6; tr.bottom = h;
        if (g && g->sm)
            swprintf(line, sizeof(line) / sizeof(WCHAR), L"%s: %s", caption, readout);
        else
            swprintf(line, sizeof(line) / sizeof(WCHAR), L"wintopnv");
        DrawTextW(mem, line, -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static LRESULT CALLBACK graph_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCCREATE: {
        graph_inst *g = (graph_inst *)calloc(1, sizeof(graph_inst));
        if (!g) return FALSE;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)g);
        return TRUE;
    }
    case WM_NCDESTROY: {
        graph_inst *g = (graph_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (g && g->axis_font) DeleteObject(g->axis_font);
        free(g);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;   /* painted in full by WM_PAINT */
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        graph_paint(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETFONT:
        { graph_inst *g = (graph_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
          if (g) {
              LOGFONTW lf;
              if (g->axis_font) { DeleteObject(g->axis_font); g->axis_font = NULL; }
              g->font = (HFONT)wp;
              if (wp && GetObjectW((HFONT)wp, sizeof(lf), &lf)) {
                  lf.lfHeight = MulDiv(lf.lfHeight, 75, 100);
                  g->axis_font = CreateFontIndirectW(&lf);
              }
          } }
        return 0;
    case WM_GETDLGCODE:
        return DLGC_STATIC;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void graph_register(HINSTANCE hinst)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = graph_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = GRAPH_CLASS;
    RegisterClassW(&wc);
}

HWND graph_create(HINSTANCE hinst, HWND parent, int id, graph_kind kind)
{
    HWND hwnd = CreateWindowExW(0, GRAPH_CLASS, L"", WS_CHILD | WS_VISIBLE,
                                0, 0, 10, 10, parent, (HMENU)(INT_PTR)id,
                                hinst, NULL);
    if (hwnd) {
        graph_inst *g = (graph_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (g) g->kind = kind;
    }
    return hwnd;
}

void graph_set_source(HWND hwnd, sampler *sm, int dev_idx, graph_kind kind)
{
    graph_inst *g = hwnd ? (graph_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA) : NULL;
    if (!g) return;
    g->sm = sm;
    g->dev = dev_idx;
    g->kind = kind;
}
