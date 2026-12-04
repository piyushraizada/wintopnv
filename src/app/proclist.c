/* wintopnv - process list implementation. */
#include "proclist.h"
#include "../platform/platform.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <commctrl.h>

#define PL_COL_NAME     0
#define PL_COL_GPU      1
#define PL_COL_GPUMEM   2
#define PL_COL_TYPE     3
#define PL_COL_PID      4
#define PL_COL_CPU      5
#define PL_COL_HOSTMEM  6
#define PL_COL_DEV      7
#define PL_COL_USER     8
#define PL_COL_CMD      9
#define PL_NCOLS        10

#define PL_IDM_ENDTASK  1

typedef struct {
    sampler    *sm;
    int         dev;          /* adapter filter, -1 = all adapters */
    int        *idx;          /* visible row -> table row */
    int         idx_n;
    int         idx_cap;
    int         sort_col;   /* GUI column */
    bool     sort_desc;
    bool     ascending_click_seen[PL_NCOLS];
} pl_inst;

static const struct { const wchar_t *title; int width; int align; }
pl_cols[PL_NCOLS] = {
    { L"Name",          200, LVCFMT_LEFT },
    { L"GPU",            60, LVCFMT_RIGHT },
    { L"GPU memory",    100, LVCFMT_RIGHT },
    { L"Type",          115, LVCFMT_LEFT },
    { L"PID",            70, LVCFMT_RIGHT },
    { L"CPU",            60, LVCFMT_RIGHT },
    { L"System memory", 120, LVCFMT_RIGHT },
    { L"GPU device",     90, LVCFMT_LEFT },
    { L"User name",     120, LVCFMT_LEFT },
    { L"Command line",  260, LVCFMT_LEFT },
};

/* GUI column -> model column; -1 means name sort (local comparator). */
static int pl_model_col(int guicol)
{
    switch (guicol) {
    case PL_COL_GPU:     return COL_GPU;
    case PL_COL_GPUMEM:  return COL_GPUMEM;
    case PL_COL_TYPE:    return COL_TYPE;
    case PL_COL_PID:     return COL_PID;
    case PL_COL_CPU:     return COL_CPU;
    case PL_COL_HOSTMEM: return COL_HOSTMEM;
    case PL_COL_DEV:     return COL_DEV;
    case PL_COL_USER:    return COL_USER;
    case PL_COL_CMD:     return COL_CMD;
    default:             return -1;
    }
}

static int cmp_image(const void *pa, const void *pb)
{
    const proc_row *a = (const proc_row *)pa;
    const proc_row *b = (const proc_row *)pb;
    int r = _wcsicmp(a->image, b->image);
    if (!r) r = (a->pid < b->pid) ? -1 : (a->pid > b->pid ? 1 : 0);
    return r;
}

static void pl_sort(pl_inst *g)
{
    int mc;
    if (!g->sm) return;
    sampler_lock(g->sm);
    mc = pl_model_col(g->sort_col);
    if (mc < 0) {
        qsort(g->sm->table.rows, (size_t)g->sm->table.count,
              sizeof(proc_row), cmp_image);
    } else {
        model_table_sort(&g->sm->table, (column_id)mc, g->sort_desc);
    }
    sampler_unlock(g->sm);
}

/* Rebuild the visible-row map after a sort; sampler lock must be held.
   Rows carry their adapter (one row per pid+dev), so the tab filter is a
   plain dev comparison — no membership guessing. */
static void pl_reindex(pl_inst *g)
{
    int i, n = 0;
    for (i = 0; i < g->sm->table.count; i++) {
        if (g->dev >= 0 && g->sm->table.rows[i].dev != g->dev)
            continue;
        if (n == g->idx_cap) {
            int cap = g->idx_cap ? g->idx_cap * 2 : 256;
            int *nx = (int *)realloc(g->idx, (size_t)cap * sizeof(int));
            if (!nx) break;
            g->idx = nx;
            g->idx_cap = cap;
        }
        g->idx[n++] = i;
    }
    g->idx_n = n;
}

/* Sort the shared table, re-map the visible rows, refresh the control. */
static void pl_reorder(pl_inst *g, HWND hwnd)
{
    if (!g->sm) return;
    pl_sort(g);
    sampler_lock(g->sm);
    pl_reindex(g);
    sampler_unlock(g->sm);
    if ((int)ListView_GetItemCount(hwnd) != g->idx_n)
        ListView_SetItemCountEx(hwnd, g->idx_n, LVSICF_NOINVALIDATEALL);
    InvalidateRect(hwnd, NULL, FALSE);
}

static void pl_set_text(LV_DISPINFOW *di, pl_inst *g)
{
    const proc_row *r;
    WCHAR b[300];
    size_t cap;
    b[0] = 0;
    if (!g || !g->sm) return;
    sampler_lock(g->sm);
    if ((int)di->item.iItem < 0 || di->item.iItem >= g->idx_n) {
        sampler_unlock(g->sm);
        return;
    }
    r = &g->sm->table.rows[g->idx[di->item.iItem]];
    cap = (size_t)di->item.cchTextMax;

    switch (di->item.iSubItem) {
    case PL_COL_NAME:
        wcsncpy(b, r->image, 199); b[199] = 0;
        break;
    case PL_COL_GPU:
        if (r->gpu.valid) {
            if (r->gpu_estimated) swprintf(b, 300, L"~%.0f%%", r->gpu.v);
            else fmt_pct(r->gpu.v, b, 300);
        } else fmt_na(b, 300);
        break;
    case PL_COL_GPUMEM:
        if (r->gpu_mem.valid) fmt_bytes(r->gpu_mem.v, false, b, 300);
        else fmt_na(b, 300);
        break;
    case PL_COL_TYPE:
        wcsncpy(b, kind_display(r->kind), 299); b[299] = 0;
        break;
    case PL_COL_PID:
        swprintf(b, 300, L"%lu", (unsigned long)r->pid);
        break;
    case PL_COL_CPU:
        if (r->cpu.valid) swprintf(b, 300, L"%.1f", r->cpu.v);
        else fmt_na(b, 300);
        break;
    case PL_COL_HOSTMEM:
        if (r->host_mem.valid) fmt_bytes(r->host_mem.v, false, b, 300);
        else fmt_na(b, 300);
        break;
    case PL_COL_DEV:
        swprintf(b, 300, L"GPU %d", r->dev);
        break;
    case PL_COL_USER:
        if (r->user_valid && r->user[0]) wcsncpy(b, r->user, 299);
        else fmt_na(b, 300);
        b[299] = 0;
        break;
    case PL_COL_CMD:
        wcsncpy(b, r->cmdline, 299); b[299] = 0;
        break;
    default:
        break;
    }
    sampler_unlock(g->sm);
    wcsncpy(di->item.pszText, b, cap - 1);
    di->item.pszText[cap - 1] = 0;
}

static void pl_show_context(HWND hwnd, pl_inst *g, POINT pt_screen)
{
    HMENU menu = CreatePopupMenu();
    UINT tracked;
    LVHITTESTINFO ht;
    int row;
    POINT cl = pt_screen;
    uint32_t pid = 0;

    ScreenToClient(hwnd, &cl);
    ht.pt = cl;
    row = (int)ListView_HitTest(hwnd, &ht);
    if (row >= 0) {
        ListView_SetItemState(hwnd, row, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
    }
    if (row >= 0 && g && g->sm) {
        sampler_lock(g->sm);
        if (row < g->idx_n) pid = g->sm->table.rows[g->idx[row]].pid;
        sampler_unlock(g->sm);
    }
    AppendMenuW(menu, MF_STRING, PL_IDM_ENDTASK, L"End task");
    if (row < 0 || pid == 0)
        EnableMenuItem(menu, PL_IDM_ENDTASK, MF_GRAYED);

    tracked = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                             pt_screen.x, pt_screen.y, 0, GetParent(hwnd), NULL);
    DestroyMenu(menu);
    if (tracked != PL_IDM_ENDTASK || pid == 0) return;

    {
        WCHAR name[GCM_NAME_MAX], q[320];
        sampler_lock(g->sm);
        if (row >= 0 && row < g->idx_n) {
            wcsncpy(name, g->sm->table.rows[g->idx[row]].image, GCM_NAME_MAX - 1);
            name[GCM_NAME_MAX - 1] = 0;
        } else {
            name[0] = 0;
        }
        sampler_unlock(g->sm);
        swprintf(q, 320,
                 L"End \x201c%s\x201d (PID %lu)?\n\nThe process will be terminated.",
                 name, (unsigned long)pid);
        if (MessageBoxW(GetParent(hwnd), q, L"wintopnv",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    }
    {
        DWORD err = 0;
        if (!proc_kill(pid, false, &err)) {
            WCHAR m[200];
            swprintf(m, 200, L"Could not end the process (error %lu).",
                     (unsigned long)err);
            MessageBoxW(GetParent(hwnd), m, L"wintopnv", MB_OK | MB_ICONERROR);
        }
    }
}

static LRESULT pl_notify(HWND hwnd, pl_inst *g, NMHDR *nh)
{
    switch (nh->code) {
    case LVN_GETDISPINFOW: {
        NMLVDISPINFOW *di = (NMLVDISPINFOW *)nh;
        if (di->item.mask & LVIF_TEXT) pl_set_text(di, g);
        return 0;
    }
    case LVN_COLUMNCLICK: {
        NMLISTVIEW *lv = (NMLISTVIEW *)nh;
        int col = lv->iSubItem;
        bool desc;
        HDITEMW hi;
        if (col < 0 || col >= PL_NCOLS) return 0;
        desc = g->ascending_click_seen[col];   /* first click ascending, next desc */
        g->ascending_click_seen[col] = !g->ascending_click_seen[col];
        g->sort_col = col;
        g->sort_desc = desc;
        memset(&hi, 0, sizeof(hi));
        hi.mask = HDI_FORMAT;
        if (Header_GetItem((HWND)nh->hwndFrom, col, &hi)) {
            hi.fmt = (hi.fmt & ~(HDF_SORTUP | HDF_SORTDOWN)) |
                     (desc ? HDF_SORTDOWN : HDF_SORTUP);
            Header_SetItem((HWND)nh->hwndFrom, col, &hi);
        }
        pl_reorder(g, hwnd);
        return 0;
    }
    case NM_RCLICK: {
        POINT pt;
        GetCursorPos(&pt);
        pl_show_context(hwnd, g, pt);
        return 0;
    }
    default:
        return 0;
    }
}

LRESULT proclist_notify(HWND lvhwnd, NMHDR *nh)
{
    pl_inst *g = (pl_inst *)GetWindowLongPtrW(lvhwnd, GWLP_USERDATA);
    if (!g) return 0;
    return pl_notify(lvhwnd, g, nh);
}

HWND proclist_create(HINSTANCE hinst, HWND parent, int id)
{
    INITCOMMONCONTROLSEX icc;
    HWND lv;
    pl_inst *g;
    int i;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES;
    InitCommonControlsEx(&icc);

    lv = CreateWindowExW(0, WC_LISTVIEWW, L"",
                         WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP |
                         LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL |
                         LVS_SHOWSELALWAYS,
                         0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, hinst, NULL);
    if (!lv) return NULL;

    g = (pl_inst *)calloc(1, sizeof(pl_inst));
    if (!g) { DestroyWindow(lv); return NULL; }
    g->dev = -1;
    g->sort_col = PL_COL_GPU;
    g->sort_desc = true;
    SetWindowLongPtrW(lv, GWLP_USERDATA, (LONG_PTR)g);

    /* columns are added by the caller through the macro to keep DPI in one
       place; here install defaults. NOTE: ListView_InsertColumn takes an
       LVCOLUMNW, not an LVITEMW — the macro is a bare SendMessage with no
       type check, and the wrong struct silently inserts textless columns. */
    for (i = 0; i < PL_NCOLS; i++) {
        LVCOLUMNW lc;
        memset(&lc, 0, sizeof(lc));
        lc.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
        lc.fmt = pl_cols[i].align;
        if (i == g->sort_col)
            lc.fmt |= g->sort_desc ? HDF_SORTDOWN : HDF_SORTUP;
        lc.cx = pl_cols[i].width;
        lc.pszText = (LPWSTR)pl_cols[i].title;
        lc.cchTextMax = (int)wcslen(pl_cols[i].title);
        lc.iSubItem = i;
        ListView_InsertColumn(lv, i, &lc);
    }
    return lv;
}

void proclist_attach(HWND hwnd, sampler *sm)
{
    pl_inst *g = (pl_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (g) g->sm = sm;
}

void proclist_refresh(HWND hwnd)
{
    pl_inst *g = (pl_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!g) return;
    pl_reorder(g, hwnd);
}

void proclist_set_dev(HWND hwnd, int dev)
{
    pl_inst *g = hwnd ? (pl_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA) : NULL;
    if (!g || g->dev == dev) return;
    g->dev = dev;
    pl_reorder(g, hwnd);
}

int proclist_sort_column(HWND hwnd, bool *desc)
{
    pl_inst *g = hwnd ? (pl_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA) : NULL;
    if (!g) return PL_COL_GPU;
    if (desc) *desc = g->sort_desc;
    return g->sort_col;
}

void proclist_set_sort(HWND hwnd, int guicol, bool desc)
{
    pl_inst *g = hwnd ? (pl_inst *)GetWindowLongPtrW(hwnd, GWLP_USERDATA) : NULL;
    if (!g) return;
    if (guicol < 0 || guicol >= PL_NCOLS) guicol = PL_COL_GPU;
    g->sort_col = guicol;
    g->sort_desc = desc;
    pl_sort(g);
}
