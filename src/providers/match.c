/* nvtop4win - providers/match.c : pair vendor rows with adapters by ordinal.

   Vendor tools identify cards by name only, and identical cards share a name,
   so a plain "first adapter whose name matches" lookup sends every row to the
   same card: with four RTX 4090s the first one is overwritten four times and
   the other three get no vendor data at all.

   Pair the k-th adapter carrying a name with the k-th vendor row carrying that
   name instead. Order within a name group is preserved, so index order does
   not matter and duplicates resolve correctly. Pure C, no Win32, so the
   mapping is unit-testable with synthetic data. */
#include "providers.h"

#include <string.h>

static int name_eq(const char *a, const char *b)
{
    return _stricmp(a, b) == 0;
}

void gcm_match_rows(const char *const *ad_names, int nad,
                    const char *const *row_names, int nrows, int *map)
{
    int r, a, k;

    for (r = 0; r < nrows; r++) {
        int ordinal = 0;
        map[r] = -1;
        /* how many earlier rows carried this same name */
        for (k = 0; k < r; k++)
            if (name_eq(row_names[k], row_names[r])) ordinal++;
        k = 0;
        for (a = 0; a < nad; a++) {
            if (!name_eq(ad_names[a], row_names[r])) continue;
            if (k == ordinal) {
                map[r] = a;
                break;
            }
            k++;
        }
    }
}
