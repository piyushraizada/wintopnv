/* nvtop4win - model/process.c : process table merge and stable sort. */
#include "model.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

void model_table_free(proc_table *t)
{
    free(t->rows);
    t->rows = NULL;
    t->count = t->cap = 0;
}

static proc_row *row_find(proc_table *t, uint32_t pid, int dev)
{
    int i;
    for (i = 0; i < t->count; i++) {
        if (t->rows[i].pid == pid && t->rows[i].dev == dev) return &t->rows[i];
    }
    return NULL;
}

static bool table_reserve(proc_table *t, int want)
{
    proc_row *p;
    int cap;
    if (want <= t->cap) return true;
    cap = t->cap + 32;
    while (cap < want) cap += 32;
    p = (proc_row *)realloc(t->rows, (size_t)cap * sizeof(proc_row));
    if (!p) return false;
    t->rows = p;
    t->cap = cap;
    return true;
}

void model_table_update(proc_table *t, const adapter *ads, int nad,
                        const proc_rec *recs, int n, uint32_t self_pid,
                        bool hide_self)
{
    int i, out;

    for (i = 0; i < t->count; i++) t->rows[i].seen = false;

    for (i = 0; i < n; i++) {
        const proc_rec *r = &recs[i];
        proc_row *row;
        int dev = -1, k;

        for (k = 0; k < nad; k++) {
            if (luid_eq(ads[k].luid, r->luid)) {
                dev = k;
                break;
            }
        }
        if (dev < 0) continue;
        if (hide_self && self_pid != 0 && r->pid == self_pid) continue;

        row = row_find(t, r->pid, dev);
        if (!row) {
            if (!table_reserve(t, t->count + 1)) return;
            row = &t->rows[t->count++];
            memset(row, 0, sizeof(*row));
            row->pid = r->pid;
            row->dev = dev;
        }
        row->seen = true;
        row->gpu = r->gpu;
        row->enc = r->enc;
        row->dec = r->dec;
        row->gpu_mem = r->gpu_mem;
        row->cpu = r->cpu;
        row->host_mem = r->host_mem;
        row->kind = classify_kind(r->has3d, r->has_copy);
        row->gpu_estimated = r->gpu_estimated;
        row->user_valid = r->user_valid;
        wcsncpy(row->user, r->user, GCM_USER_MAX - 1);
        row->user[GCM_USER_MAX - 1] = 0;
        wcsncpy(row->image, r->image, GCM_NAME_MAX - 1);
        row->image[GCM_NAME_MAX - 1] = 0;
        wcsncpy(row->cmdline, r->cmdline, GCM_CMD_MAX - 1);
        row->cmdline[GCM_CMD_MAX - 1] = 0;
    }

    out = 0;
    for (i = 0; i < t->count; i++) {
        if (t->rows[i].seen) {
            if (out != i) t->rows[out] = t->rows[i];
            out++;
        }
    }
    t->count = out;
}

/* --------------------------------------------------------------- sorting */

static int cmp_mval(mval a, mval b)
{
    if (!a.valid && !b.valid) return 0;
    if (!a.valid) return 1; /* invalid always last */
    if (!b.valid) return -1;
    if (a.v < b.v) return -1;
    if (a.v > b.v) return 1;
    return 0;
}

static int row_cmp(const proc_row *a, const proc_row *b, column_id col)
{
    switch (col) {
    case COL_PID:
        if (a->pid < b->pid) return -1;
        if (a->pid > b->pid) return 1;
        return 0;
    case COL_USER:
        if (a->user_valid != b->user_valid) return a->user_valid ? -1 : 1;
        return _wcsicmp(a->user, b->user);
    case COL_DEV:
        if (a->dev < b->dev) return -1;
        if (a->dev > b->dev) return 1;
        return 0;
    case COL_TYPE:
        return _wcsicmp(kind_display(a->kind), kind_display(b->kind));
    case COL_GPU:     return cmp_mval(a->gpu, b->gpu);
    case COL_ENC:     return cmp_mval(a->enc, b->enc);
    case COL_DEC:     return cmp_mval(a->dec, b->dec);
    case COL_GPUMEM:  return cmp_mval(a->gpu_mem, b->gpu_mem);
    case COL_CPU:     return cmp_mval(a->cpu, b->cpu);
    case COL_HOSTMEM: return cmp_mval(a->host_mem, b->host_mem);
    case COL_CMD:     return _wcsicmp(a->cmdline, b->cmdline);
    default:          return 0;
    }
}

void model_table_sort(proc_table *t, column_id col, bool desc)
{
    int i, j;
    if (!t->rows || t->count < 2) return;
    for (i = 1; i < t->count; i++) {
        proc_row tmp = t->rows[i];
        j = i - 1;
        while (j >= 0) {
            int c = row_cmp(&t->rows[j], &tmp, col);
            bool move = desc ? (c < 0) : (c > 0);
            if (!move) break;
            t->rows[j + 1] = t->rows[j];
            j--;
        }
        t->rows[j + 1] = tmp;
    }
}
