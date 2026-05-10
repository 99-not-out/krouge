#include "item.h"

/* Defaults live in params.c (params_defaults). params_apply() copies the
 * active per-id table into this array at startup. */
ItemDef ITEM_DEFS[IT_DEF_COUNT];
