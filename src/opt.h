#ifndef OPT_H
#define OPT_H

#include "ir.h"

/* Constant folding + copy propagation (local, per-block). */
void opt_fold_propagate(IRFunc *fn);

/* Dead code elimination (after-terminator + unused temps). */
void opt_dce(IRFunc *fn);

#endif
