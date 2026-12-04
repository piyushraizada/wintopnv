/* wintopnv - process list: virtual (LVS_OWNERDATA) report view over the
   sampler's process table. Sort state lives here; the table itself is sorted
   under the sampler lock. */
#ifndef WTP_PROCLIST_H
#define WTP_PROCLIST_H

#include <windows.h>
#include "sampler.h"

HWND proclist_create(HINSTANCE hinst, HWND parent, int id);
void proclist_attach(HWND hwnd, sampler *sm);

/* Forward WM_NOTIFY messages whose hwndFrom is this list. */
LRESULT proclist_notify(HWND lvhwnd, NMHDR *nh);

/* Call on every new sample: keeps the item count fresh and re-applies the
   active sort. */
void proclist_refresh(HWND hwnd);

/* Show only rows whose adapter equals dev (-1 shows all). Takes effect on
   the next refresh; set it on tab change. */
void proclist_set_dev(HWND hwnd, int dev);

/* Column header geometry (px) for persistence, and default sort column. */
int  proclist_sort_column(HWND hwnd, bool *desc);
void proclist_set_sort(HWND hwnd, int guicol, bool desc);

#endif /* WTP_PROCLIST_H */
