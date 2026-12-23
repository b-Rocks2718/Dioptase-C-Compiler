#include "builtins.h"

#include <string.h>

static const struct Builtin kBuiltins[] = {
  {.name = "__builtin_mulh", .num_args = 2, .kind = BUILTIN_ALU, .alu_op = ALU_MULH},
  {.name = "__builtin_mulhu", .num_args = 2, .kind = BUILTIN_ALU, .alu_op = ALU_MULHU,
   .unsigned_args = true, .unsigned_result = true},
  {.name = "__builtin_clz", .num_args = 1, .kind = BUILTIN_ALU, .alu_op = ALU_CLZ,
   .unsigned_args = true},
  {.name = "__builtin_ctz", .num_args = 1, .kind = BUILTIN_ALU, .alu_op = ALU_CTZ,
   .unsigned_args = true},
  {.name = "__builtin_popcount", .num_args = 1, .kind = BUILTIN_ALU, .alu_op = ALU_POPCOUNT,
   .unsigned_args = true},
  {.name = "__atomic_exchange_n", .num_args = 2, .kind = BUILTIN_ATOMIC,
   .op = TAC_ATOMIC_EXCHANGE},
  {.name = "__atomic_fetch_add", .num_args = 2, .kind = BUILTIN_ATOMIC,
   .op = TAC_ATOMIC_FETCH_ADD},
  {.name = "__atomic_load_n", .num_args = 1, .kind = BUILTIN_ATOMIC, .op = TAC_ATOMIC_LOAD},
  {.name = "__atomic_store_n", .num_args = 2, .kind = BUILTIN_ATOMIC, .op = TAC_ATOMIC_STORE},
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
