#include "registry.h"
#include <string.h>

static const SaverNode *savers;

void saver_register(SaverNode *const node) {
    node->next = savers;
    savers = node;
}

const SaverNode *registry_first(void) { return savers; }

const Saver *registry_find(const char *const name) {
    for (const SaverNode *n = savers; n; n = n->next)
        if (!strcmp(n->saver->name, name)) return n->saver;
    return NULL;
}
