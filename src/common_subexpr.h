#ifndef COMMON_SUBEXPR_H
#define COMMON_SUBEXPR_H

#include "slice.h"

struct CFG;

// Local common-subexpression elimination. Where a Binary computes a value
// that an earlier Binary on the same straight-line path already left in a
// variable, replace it with a Copy from that variable; copy propagation and
// dead-store elimination then remove the Copy. The typical case is address
// arithmetic: `a[i].x * a[i].y` computes `a + i * sizeof(*a)` twice.
// aliased_vars lists statics and address-taken locals, which stores and calls
// may modify; expressions that read or write one are left alone. The CFG's
// instructions are rewritten in place.
struct CFG* common_subexpr_elim(struct CFG* cfg, struct SliceList aliased_vars);

#endif // COMMON_SUBEXPR_H
