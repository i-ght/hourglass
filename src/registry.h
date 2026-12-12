// The list of compiled-in savers. They add themselves; see saver_register().
#pragma once
#include "hourglass.h"

const SaverNode *registry_first(void);
const Saver *registry_find(const char *const name); // NULL if unknown
