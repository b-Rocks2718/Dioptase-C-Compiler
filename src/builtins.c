#include "builtins.h"

#include <string.h>

static const struct Builtin kBuiltins[] = {
  {"__builtin_mulh", ALU_MULH, 2, false, false},
  {"__builtin_mulhu", ALU_MULHU, 2, true, true},
  {"__builtin_clz", ALU_CLZ, 1, true, false},
  {"__builtin_ctz", ALU_CTZ, 1, true, false},
  {"__builtin_popcount", ALU_POPCOUNT, 1, true, false},
};

const struct Builtin* builtin_lookup(const struct Slice* name) {
  if (name == NULL) {
    return NULL;
  }
  for (size_t i = 0; i < sizeof(kBuiltins) / sizeof(kBuiltins[0]); i++) {
    if (strlen(kBuiltins[i].name) == name->len &&
        strncmp(kBuiltins[i].name, name->start, name->len) == 0) {
      return &kBuiltins[i];
    }
  }
  return NULL;
}
