/* wintopnv - NVIDIA GPU monitor for Windows, Task Manager style.
 *
 * A resizable modeless dialog: tabs per adapter, filled history graphs for
 * utilisation and dedicated GPU memory, a statistics panel and a process
 * list with per-process GPU usage. Data comes from the DXGI + PDH + NVML
 * layers shared with nvtop4win; the UI thread reads them under a lock while
 * the sampler thread refreshes them.
 */
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"
#include "sampler.h"
#include "graph.h"
#include "stats.h"
#include "proclist.h"

#define WTP_VERSION L"0.1.0"

typedef struct {
    HINSTANCE hinst;
    HWND      tab, list, status, graph1, graph2, statsp;
    sampler   sm;
    HFONT     font;
    UINT      dpi;
    int       dev;          /* active tab / adapter index */
    int       nad_shown;
    int       interval_ms;
    bool      ontop;
    bool      maximized;
    bool      sampler_up;
    int       selftest;        /* --selftest: drive tabs headless, then quit */
    int       selftest_done;
    WCHAR     selftest_path[MAX_PATH];
} app_t;

static app_t A;

static const int interval_choices[4] = { 250, 500, 1000, 2000 };

/* ------------------------------------------------------------- settings */

static void ini_path(WCHAR *out, size_t n)
{
    WCHAR dir[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH - 30) {
        GetTempPathW(MAX_PATH, dir);
    } else {
        wcscat(dir, L"\\wintopnv");
        CreateDirectoryW(dir, NULL);
    }
    swprintf(out, n, L"%ls\\settings.ini", dir);
}

static void settings_save(HWND hDlg)
{
    WCHAR path[MAX_PATH * 2], v[32];
    RECT rc;
    LONG style = (LONG)GetWindowLongPtrW(hDlg, GWL_STYLE);
    ini_path(path, sizeof(path) / sizeof(WCHAR));
    if (!(style & WS_MAXIMIZE)) GetWindowRect(hDlg, &rc);
    else rc = (RECT){ 0, 0, 0, 0 };
    swprintf(v, 32, L"%d", style & WS_MAXIMIZE ? 1 : 0);
    WritePrivateProfileStringW(L"window", L"maximized", v, path);
    if (!(style & WS_MAXIMIZE)) {
        swprintf(v, 32, L"%d", rc.left);  WritePrivateProfileStringW(L"window", L"left", v, path);
        swprintf(v, 32, L"%d", rc.top);   WritePrivateProfileStringW(L"window", L"top", v, path);
        swprintf(v, 32, L"%d", rc.right - rc.left);  WritePrivateProfileStringW(L"window", L"width", v, path);
        swprintf(v, 32, L"%d", rc.bottom - rc.top);  WritePrivateProfileStringW(L"window", L"height", v, path);
    }
    swprintf(v, 32, L"%d", A.interval_ms); WritePrivateProfileStringW(L"app", L"interval_ms", v, path);
    swprintf(v, 32, L"%d", A.ontop ? 1 : 0); WritePrivateProfileStringW(L"app", L"ontop", v, path);
}

static void settings_load(int *left, int *top, int *width, int *height,
                          bool *maximized)
{
    WCHAR path[MAX_PATH * 2];
    ini_path(path, sizeof(path) / sizeof(WCHAR));
    *maximized = GetPrivateProfileIntW(L"window", L"maximized", 0, path) != 0;
    *left   = GetPrivateProfileIntW(L"window", L"left",   CW_USEDEFAULT, path);
    *top    = GetPrivateProfileIntW(L"window", L"top",    CW_USEDEFAULT, path);
    *width  = GetPrivateProfileIntW(L"window", L"width",  CW_USEDEFAULT, path);
    *height = GetPrivateProfileIntW(L"window", L"height", CW_USEDEFAULT, path);
    A.interval_ms = GetPrivateProfileIntW(L"app", L"interval_ms", 1000, path);
    A.ontop = GetPrivateProfileIntW(L"app", L"ontop", 0, path) != 0;
    {
        int i;
        bool ok = false;
        for (i = 0; i < 4; i++)
            if (interval_choices[i] == A.interval_ms) ok = true;
        if (!ok) A.interval_ms = 1000;
    }
    if (*left != CW_USEDEFAULT) {
        RECT rc = { *left, *top, *left + *width, *top + *height };
        if (!MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) {
            *left = *top = *width = *height = CW_USEDEFAULT;
        }
    }
}

/* ---------------------------------------------------------------- fonts */

static HFONT make_font(UINT dpi)
{
    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    ncm.lfMessageFont.lfHeight = -MulDiv(9, (int)dpi, 72);
    wcscpy(ncm.lfMessageFont.lfFaceName, L"Segoe UI");
    return CreateFontIndirectW(&ncm.lfMessageFont);
}

static void apply_font(void)
{
    SendMessageW(A.tab,    WM_SETFONT, (WPARAM)A.font, TRUE);
    SendMessageW(A.list,   WM_SETFONT, (WPARAM)A.font, TRUE);
    SendMessageW(A.status, WM_SETFONT, (WPARAM)A.font, TRUE);
    SendMessageW(A.graph1, WM_SETFONT, (WPARAM)A.font, TRUE);
    SendMessageW(A.graph2, WM_SETFONT, (WPARAM)A.font, TRUE);
    SendMessageW(A.statsp, WM_SETFONT, (WPARAM)A.font, TRUE);
}

/* --------------------------------------------------------------- layout */

static void relayout(HWND hDlg)
{
    RECT rc, disp;
    RECT rs;
    int m, gap, sh, availh, tabh, dispw, disph, swp, gw, gh, y, lh;

    GetClientRect(hDlg, &rc);
    GetWindowRect(A.status, &rs);
    sh = rs.bottom - rs.top;
    m = MulDiv(6, (int)A.dpi, 96);
    gap = MulDiv(6, (int)A.dpi, 96);

    availh = rc.bottom - sh - 2 * m;
    tabh = availh * 55 / 100;
    if (tabh < MulDiv(150, (int)A.dpi, 96)) tabh = MulDiv(150, (int)A.dpi, 96);
    if (tabh > availh) tabh = availh;

    MoveWindow(A.tab, m, m, rc.right - 2 * m, tabh, TRUE);

    /* Display area inside the tab container, computed arithmetically from
       the container rect we just set. Reading live window rects here races
       WM_SIZE transitions (a maximise->restore once left the graphs 380 px
       above the container, covering the tab strip). Only the item-row
       height comes from the control, mapped in its own stable client space. */
    {
        RECT ir;
        int rowh = MulDiv(24, (int)A.dpi, 96);       /* empty: default row */
        if (TabCtrl_GetItemRect(A.tab, 0, &ir)) {
            MapWindowPoints(NULL, A.tab, (POINT *)&ir, 2);
            if (ir.bottom > 0) rowh = ir.bottom;
        }
        disp.left = m + MulDiv(2, (int)A.dpi, 96);
        disp.top = m + rowh + MulDiv(1, (int)A.dpi, 96);
        disp.right = m + (rc.right - 2 * m) - MulDiv(3, (int)A.dpi, 96);
        disp.bottom = m + tabh - MulDiv(3, (int)A.dpi, 96);
    }

    dispw = disp.right - disp.left;
    disph = disp.bottom - disp.top;
    swp = dispw * 30 / 100;
    if (swp < MulDiv(230, (int)A.dpi, 96)) swp = MulDiv(230, (int)A.dpi, 96);
    if (swp > dispw * 60 / 100) swp = dispw * 60 / 100;
    gw = dispw - swp - gap;
    if (gw < MulDiv(120, (int)A.dpi, 96)) gw = dispw * 50 / 100;
    gh = (disph - gap) / 2;

    MoveWindow(A.graph1, disp.left, disp.top, gw, gh, TRUE);
    MoveWindow(A.graph2, disp.left, disp.top + gh + gap, gw, disph - gh - gap, TRUE);
    MoveWindow(A.statsp, disp.left + gw + gap, disp.top, swp, disph, TRUE);

    y = m + tabh + gap;
    lh = rc.bottom - sh - gap - y;
    MoveWindow(A.list, m, y, rc.right - 2 * m, lh, TRUE);

    /* The dialog never forwards WM_SIZE to children, and relayout only
       measured the bar's height — a maximise left it stranded mid-window,
       buried under the list, with its words "gone". Dock it explicitly. */
    MoveWindow(A.status, 0, rc.bottom - sh, rc.right, sh, TRUE);

    {   /* status parts */
        int parts[3];
        parts[0] = rc.right * 28 / 100;
        parts[1] = rc.right * 63 / 100;
        parts[2] = -1;
        SendMessageW(A.status, SB_SETPARTS, 3, (LPARAM)parts);
    }

    InvalidateRect(A.graph1, NULL, FALSE);
    InvalidateRect(A.graph2, NULL, FALSE);
    InvalidateRect(A.statsp, NULL, FALSE);
    (void)hDlg;
}

/* ------------------------------------------------------------- tab sync */

static void sync_tabs(void)
{
    int n, i;
    WCHAR names[GCM_MAX_ADAPTERS][GCM_NAME_MAX];

    sampler_lock(&A.sm);
    n = A.sm.nad;
    for (i = 0; i < n; i++)
        wcsncpy(names[i], A.sm.ads[i].wname, GCM_NAME_MAX - 1);
    sampler_unlock(&A.sm);
    if (n <= 0 || n == A.nad_shown) return;

    TabCtrl_DeleteAllItems(A.tab);
    for (i = 0; i < n; i++) {
        TCITEMW ti;
        WCHAR label[GCM_NAME_MAX + 16];
        memset(&ti, 0, sizeof(ti));
        ti.mask = TCIF_TEXT;
        swprintf(label, sizeof(label) / sizeof(WCHAR), L"GPU %d (%s)", i, names[i]);
        ti.pszText = label;
        TabCtrl_InsertItem(A.tab, i, &ti);
    }
    if (A.dev >= n) A.dev = n - 1;
    TabCtrl_SetCurSel(A.tab, A.dev);
    A.nad_shown = n;

    graph_set_source(A.graph1, &A.sm, A.dev, GRAPH_PCT);
    graph_set_source(A.graph2, &A.sm, A.dev, GRAPH_BYTES);
    stats_set_source(A.statsp, &A.sm, A.dev);
}

/* -------------------------------------------------------------- refresh */

static void refresh_ui(void)
{
    WCHAR b[256];

    sync_tabs();
    proclist_refresh(A.list);

    sampler_lock(&A.sm);
    if (A.dev < A.sm.nad) {
        const sample *s = &A.sm.ads[A.dev].s;
        WCHAR pct[96];
        if (s->gpu_util.valid) {
            fmt_pct(s->gpu_util.v, pct, 96);
            swprintf(b, 256, L"GPU %d utilization: %s", A.dev, pct);
        } else {
            swprintf(b, 256, L"GPU %d utilization: N/A", A.dev);
        }
        SendMessageW(A.status, SB_SETTEXTW, 0, (LPARAM)b);
        if (s->vram_used.valid) {
            WCHAR u[96], t[96];
            fmt_bytes(s->vram_used.v, false, u, 96);
            if (s->vram_total.valid) fmt_bytes(s->vram_total.v, false, t, 96);
            else fmt_na(t, 96);
            swprintf(b, 256, L"Dedicated GPU memory: %s / %s", u, t);
        } else {
            swprintf(b, 256, L"Dedicated GPU memory: N/A");
        }
        SendMessageW(A.status, SB_SETTEXTW, 1, (LPARAM)b);
    }
    {
        int on_dev = 0, i;
        int mode = t2_mode(A.sm.t2);
        const WCHAR *src = mode == 1 ? L"NVML" : mode == 2 ? L"nvidia-smi" : L"WDDM counters only";
        for (i = 0; i < A.sm.table.count; i++)
            if (A.sm.table.rows[i].dev == A.dev) on_dev++;
        swprintf(b, 256, L"Processes on GPU %d: %d   (vendor: %s)", A.dev, on_dev, src);
        SendMessageW(A.status, SB_SETTEXTW, 2, (LPARAM)b);
    }
    sampler_unlock(&A.sm);

    InvalidateRect(A.graph1, NULL, FALSE);
    InvalidateRect(A.graph2, NULL, FALSE);
    InvalidateRect(A.statsp, NULL, FALSE);
}

/* -------------------------------------------------------- adapter switch */

/* One adapter switch: what TCN_SELCHANGE does, kept in one place so the
   headless selftest drives the identical code path as a user click. */
static void select_dev(int d)
{
    A.dev = d;
    graph_set_source(A.graph1, &A.sm, A.dev, GRAPH_PCT);
    graph_set_source(A.graph2, &A.sm, A.dev, GRAPH_BYTES);
    stats_set_source(A.statsp, &A.sm, A.dev);
    proclist_set_dev(A.list, A.dev);
    InvalidateRect(A.graph1, NULL, FALSE);
    InvalidateRect(A.graph2, NULL, FALSE);
    InvalidateRect(A.statsp, NULL, FALSE);
}

/*
 * --selftest <path>: the tab-filter contract, in-process and headless.
 * Switches through select_dev() for every adapter and dumps, per tab, what
 * the list control itself reports visible (read back through the very same
 * LVN_GETDISPINFO path the screen uses) beside the sampler's per-adapter
 * row count. Exit code 0 = file written.
 */
static void st_json_w(FILE *f, const WCHAR *s)
{
    for (; *s; s++) {
        WCHAR c = *s;
        if (c == L'"')  fputs("\\\"", f);
        else if (c == L'\\') fputs("\\\\", f);
        else if (c < 32 || c >= 0x80) fprintf(f, "\\u%04x", (unsigned)c);
        else fputc((int)c, f);
    }
}

#define ST_COL_NAME 0   /* column order fixed by proclist.c */
#define ST_COL_DEV  7

static void selftest_run(HWND hDlg)
{
    FILE *f = _wfopen(A.selftest_path, L"wb");
    int d, nad, i;
    if (!f) { PostQuitMessage(2); return; }
    sampler_lock(&A.sm);
    nad = A.sm.nad;
    sampler_unlock(&A.sm);

    fputs("{\"selftest\":\"tab_filter\",\"tabs\":[", f);
    for (d = 0; d < nad; d++) {
        int visible, tcount = 0;
        select_dev(d);
        visible = (int)SendMessageW(A.list, LVM_GETITEMCOUNT, 0, 0);
        sampler_lock(&A.sm);
        for (i = 0; i < A.sm.table.count; i++)
            if (A.sm.table.rows[i].dev == d) tcount++;
        sampler_unlock(&A.sm);

        fprintf(f, "%s{\"dev\":%d,\"visible\":%d,\"table_dev_count\":%d,\"rows\":[",
                d ? "," : "", d, visible, tcount);
        for (i = 0; i < visible; i++) {
            WCHAR name[260], devcell[40];
            LVITEMW it;
            name[0] = devcell[0] = 0;
            memset(&it, 0, sizeof(it));
            it.mask = LVIF_TEXT; it.iItem = i; it.iSubItem = ST_COL_NAME;
            it.pszText = name; it.cchTextMax = 260;
            SendMessageW(A.list, LVM_GETITEMTEXTW, i, (LPARAM)&it);
            memset(&it, 0, sizeof(it));
            it.mask = LVIF_TEXT; it.iItem = i; it.iSubItem = ST_COL_DEV;
            it.pszText = devcell; it.cchTextMax = 40;
            SendMessageW(A.list, LVM_GETITEMTEXTW, i, (LPARAM)&it);
            if (i) fputc(',', f);
            fputc('"', f); st_json_w(f, name);
            fputc('|', f); st_json_w(f, devcell);
            fputc('"', f);
        }
        fputs("]}", f);
    }
    fputs("]}\n", f);
    fclose(f);
    DestroyWindow(hDlg);
}

/* ------------------------------------------------------------ about box */

static INT_PTR CALLBACK about_dlgproc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG: {
        WCHAR v[128];
        swprintf(v, 128, L"wintopnv %s \x2014 NVIDIA GPU monitor", WTP_VERSION);
        SetDlgItemTextW(hDlg, IDC_VER, v);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            EndDialog(hDlg, 0);
            return TRUE;
        }
        break;
    default:
        break;
    }
    return FALSE;
}

/* ----------------------------------------------------------- main dialog */

static void menu_sync_checks(HWND hDlg)
{
    HMENU menu = GetMenu(hDlg);
    HMENU view;
    if (!menu) return;
    view = GetSubMenu(menu, 1);
    CheckMenuItem(view, IDM_VIEW_ONTOP,
                  MF_BYCOMMAND | (A.ontop ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuRadioItem(view, IDM_VIEW_INT_250, IDM_VIEW_INT_2000,
                       A.interval_ms == 250 ? IDM_VIEW_INT_250 :
                       A.interval_ms == 500 ? IDM_VIEW_INT_500 :
                       A.interval_ms == 1000 ? IDM_VIEW_INT_1000 : IDM_VIEW_INT_2000,
                       MF_BYCOMMAND);
}

static INT_PTR CALLBACK main_dlgproc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        INITCOMMONCONTROLSEX icc;
        int left, top, width, height;
        bool maximized;

        A.dpi = GetDpiForWindow(hDlg);
        A.font = make_font(A.dpi);
        A.dev = 0;

        /* The dialog manager normalizes frame styles out of templates: a
           template asking for caption/min/max can come back as a borderless
           overlapped window. Own the frame style in code. */
        SetWindowLongPtrW(hDlg, GWL_STYLE,
                          (GetWindowLongPtrW(hDlg, GWL_STYLE) & ~WS_POPUP) |
                          WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN);
        SetWindowPos(hDlg, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
        InitCommonControlsEx(&icc);

        A.tab = CreateWindowExW(0, WC_TABCONTROLW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | TCS_FOCUSONBUTTONDOWN,
                                0, 0, 10, 10, hDlg, (HMENU)(INT_PTR)IDC_TAB, A.hinst, NULL);
        A.graph1 = graph_create(A.hinst, hDlg, IDC_GRAPH1, GRAPH_PCT);
        A.graph2 = graph_create(A.hinst, hDlg, IDC_GRAPH2, GRAPH_BYTES);
        A.statsp = stats_create(A.hinst, hDlg, IDC_STATS);
        A.list = proclist_create(A.hinst, hDlg, IDC_LIST);
        A.status = CreateStatusWindowW(WS_CHILD | WS_VISIBLE, L"wintopnv",
                                       hDlg, IDC_STATUS);
        apply_font();

        SendMessageW(A.status, WM_SIZE, 0, 0);  /* park it, then measure */
        settings_load(&left, &top, &width, &height, &maximized);
        A.maximized = maximized;
        if (left != CW_USEDEFAULT)
            SetWindowPos(hDlg, NULL, left, top, width, height,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        if (maximized) ShowWindow(hDlg, SW_SHOWMAXIMIZED);

        if (A.ontop)
            SetWindowPos(hDlg, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        menu_sync_checks(hDlg);

        if (sampler_start(&A.sm, hDlg, A.interval_ms, true)) {
            A.sampler_up = true;
            proclist_attach(A.list, &A.sm);
            /* the list follows the selected tab from the first sample on */
            proclist_set_dev(A.list, A.dev);
        } else {
            SetWindowTextW(hDlg, L"wintopnv - GPU counters unavailable");
        }
        relayout(hDlg);
        SetForegroundWindow(hDlg);
        return TRUE;
    }
    case WM_SIZE:
        if (A.tab) relayout(hDlg);
        return TRUE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        mmi->ptMinTrackSize.x = MulDiv(560, (int)A.dpi, 96);
        mmi->ptMinTrackSize.y = MulDiv(400, (int)A.dpi, 96);
        return TRUE;
    }
    case WM_DPICHANGED: {
        HFONT old = A.font;
        A.dpi = HIWORD(wp);
        A.font = make_font(A.dpi);
        apply_font();
        if (old) DeleteObject(old);
        if (lp) {
            RECT *r = (RECT *)lp;
            SetWindowPos(hDlg, NULL, r->left, r->top,
                         r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        relayout(hDlg);
        return TRUE;
    }
    case WM_APP_SAMPLE:
        refresh_ui();
        if (A.selftest && !A.selftest_done) {
            A.selftest_done = 1;
            selftest_run(hDlg);
        }
        return TRUE;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->hwndFrom == A.tab && nh->code == TCN_SELCHANGE) {
            int sel = TabCtrl_GetCurSel(A.tab);
            if (sel >= 0)
                select_dev(sel);
            return TRUE;
        }
        if (A.list && nh->hwndFrom == A.list)
            return proclist_notify(A.list, nh);
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_FILE_EXIT:
            DestroyWindow(hDlg);
            return TRUE;
        case IDM_HELP_ABOUT:
            DialogBoxParamW(A.hinst, MAKEINTRESOURCEW(IDD_ABOUT), hDlg,
                            about_dlgproc, 0);
            return TRUE;
        case IDM_VIEW_ONTOP:
            A.ontop = !A.ontop;
            SetWindowPos(hDlg, A.ontop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            menu_sync_checks(hDlg);
            settings_save(hDlg);
            return TRUE;
        case IDM_VIEW_INT_250:
        case IDM_VIEW_INT_500:
        case IDM_VIEW_INT_1000:
        case IDM_VIEW_INT_2000: {
            int id = LOWORD(wp);
            A.interval_ms = id == IDM_VIEW_INT_250 ? 250 :
                            id == IDM_VIEW_INT_500 ? 500 :
                            id == IDM_VIEW_INT_1000 ? 1000 : 2000;
            sampler_set_interval(&A.sm, A.interval_ms);
            menu_sync_checks(hDlg);
            settings_save(hDlg);
            return TRUE;
        }
        case IDC_TAB:
            break;
        default:
            break;
        }
        break;
    case WM_CLOSE:
        settings_save(hDlg);
        DestroyWindow(hDlg);
        return TRUE;
    case WM_DESTROY:
        if (A.sampler_up) sampler_stop(&A.sm);
        A.sampler_up = false;
        if (A.font) { DeleteObject(A.font); A.font = NULL; }
        PostQuitMessage(0);
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

/* ---------------------------------------------------------------- entry */

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdline, int nCmdShow)
{
    HANDLE mutex;
    HWND hDlg;
    MSG msg;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    (void)hPrev; (void)cmdline;
    A.hinst = hInst;

    /* headless contract: wintopnv.exe --dump <path> */
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--dump") == 0) {
        int rc = sampler_dump(argv[2]);
        LocalFree(argv);
        return rc;
    }
    /* headless contract: wintopnv.exe --selftest <path> */
    if (argv && argc >= 3 && _wcsicmp(argv[1], L"--selftest") == 0) {
        wcsncpy(A.selftest_path, argv[2], MAX_PATH - 1);
        A.selftest = 1;
    }
    if (argv) LocalFree(argv);

    mutex = CreateMutexW(NULL, TRUE, L"Local\\wintopnv.single");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"wintopnv is already running.", L"wintopnv",
                    MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    {   /* v6 common controls for the tab/list/status widgets */
        INITCOMMONCONTROLSEX icc;
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_STANDARD_CLASSES;
        InitCommonControlsEx(&icc);
    }
    graph_register(hInst);
    stats_register(hInst);

    hDlg = CreateDialogParamW(hInst, MAKEINTRESOURCEW(IDD_MAIN), NULL,
                              main_dlgproc, 0);
    if (!hDlg) return 1;
    ShowWindow(hDlg, A.maximized ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hDlg);

    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
