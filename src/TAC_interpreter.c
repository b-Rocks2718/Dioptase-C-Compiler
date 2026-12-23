#include "TAC.h"
#include "const_eval.h"
#include "analysis.h"
#include "slice.h"
#include "typechecking.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

// Provide a small TAC interpreter for validating TAC lowering output.
// Returns the integer result of main() or exits on interpreter errors.
//
// Memory is a sparse map from byte address to the scalar stored there, so an
// aggregate occupies one cell per member start. A struct or union *value*
// (a Copy source, call argument, return value, or Load result) is carried as
// the address of a snapshot: a fresh range holding a copy of the object's
// cells. Writing an aggregate value copies the snapshot's cells into the
// destination, which gives C's by-value semantics.

// Centralize interpreter allocation granularity and dynamic-array growth policy.
static const int kTacInterpWordBytes = 4;
// The bits of one word of target memory within a 64-bit interpreter value.
static const uint64_t kTacInterpWordMask = UINT64_C(0xFFFFFFFF);
// ISA bytes have eight bits; TAC scalar destinations use the target type width.
static const size_t kTacInterpTargetByteBits = 8;
static const size_t kTacInterpInitialMemoryCapacity = 8;
static const size_t kTacInterpInitialBindingCapacity = 8;
static const size_t kTacInterpInitialLabelCapacity = 8;
static const size_t kTacInterpGrowthFactor = 2;
static const size_t kTacInterpSingleSlot = 1;
static const size_t kTacInterpMainNameLen = sizeof("main") - 1;
static const int kTacInterpFunctionAddrBase = 0x10000000;
// Describe host builtins implemented directly by the interpreter.
static const char* kTacBuiltinPutcharName = "putchar";
static const size_t kTacBuiltinPutcharArgCount = 1;

// Associate one interpreter byte address with a typed scalar value.
// initialized indicates whether the cell has a defined value.
struct TacMemoryCell {
  int address;
  uint64_t value;
  bool initialized;
};

// Maintain the interpreter's memory space.
struct TacMemory {
  struct TacMemoryCell* cells;
  size_t count;
  size_t capacity;
  int next_address;
};

// Map an identifier name to a memory address.
// Used for variable lookup and address-of operations.
// name pointers remain valid for the interpreter lifetime.
struct TacBinding {
  struct Slice* name;
  int address;
};

// Maintain name-to-address bindings for a scope.
// Provides lookup for globals and locals.
// Names are unique within a binding set.
struct TacBindings {
  struct TacBinding* bindings;
  size_t count;
  size_t capacity;
};

// Record the storage span required by one CopyTo/FromOffset base variable.
// Used to pre-allocate local storage before executing a function.
struct TacCopyOffsetRequirement {
  struct Slice* name;
  size_t bytes;
};

// Collect one maximum required storage span per CopyTo/FromOffset base.
// Names are unique within the map.
struct TacCopyOffsetMap {
  struct TacCopyOffsetRequirement* entries;
  size_t count;
  size_t capacity;
};

// Map a function name to a synthetic address for function pointers.
// Used to resolve function-pointer calls and address-of operations.
struct TacFunctionEntry {
  struct Slice* name;
  const struct TopLevel* func;
  int address;
};

// Map synthetic function-pointer addresses to TAC function definitions.
struct TacFunctionTable {
  struct TacFunctionEntry* entries;
  size_t count;
  size_t capacity;
  int next_address;
};

// Associate a label name with its instruction node.
// Supports TACJUMP and TACCOND_JUMP dispatch.
// Label names are unique within a function body.
struct TacLabelEntry {
  struct Slice* label;
  struct TACInstr* instr;
};

// Hold local bindings, jump targets, and comparison state for one call.
// Tracks local values and control-flow targets during one call.
struct TacFrame {
  struct TacBindings locals;
  struct TacLabelEntry* labels;
  size_t label_count;
  size_t label_capacity;
};

// Own program-wide globals, memory, and callable-function metadata.
// Provides global storage and shared memory space.
// Globals are initialized before executing main.
struct TacInterpreter {
  const struct TACProg* prog;
  struct TacMemory memory;
  struct TacBindings globals;
  struct TacFunctionTable functions;
};

// Emit a TAC interpreter error and terminate execution.
// Writes to stderr and exits with non-zero status.
ANALYSIS_NORETURN static void tac_interp_error(const char* fmt, ...) {
  va_list args;
  fprintf(stderr, "TAC Interpreter Error: ");
  va_start(args, fmt);
  vfprintf(stderr, fmt, args);
  va_end(args);
  fprintf(stderr, "\n");
  exit(EXIT_FAILURE);
}

// Initialize empty interpreter memory at the first allocatable address.
static void tac_memory_init(struct TacMemory* mem) {
  mem->cells = NULL;
  mem->count = 0;
  mem->capacity = 0;
  // Reserve address 0 to represent the null pointer.
  mem->next_address = kTacInterpWordBytes;
}

// Release a TacMemory's allocated resources.
// Frees allocated memory slots.
static void tac_memory_destroy(struct TacMemory* mem) {
  free(mem->cells);
  mem->cells = NULL;
  mem->count = 0;
  mem->capacity = 0;
  mem->next_address = 0;
}

// Grow the TacMemory cell array if needed.
// Ensures capacity for at least one more cell.
static void tac_memory_reserve(struct TacMemory* mem) {
  if (mem->count < mem->capacity) {
    return;
  }
  size_t new_capacity = (mem->capacity == 0)
                            ? kTacInterpInitialMemoryCapacity
                            : mem->capacity * kTacInterpGrowthFactor;
  struct TacMemoryCell* next_cells =
      (struct TacMemoryCell*)realloc(mem->cells, new_capacity * sizeof(struct TacMemoryCell));
  if (next_cells == NULL) {
    tac_interp_error("memory allocation failed while growing TAC memory");
  }
  mem->cells = next_cells;
  mem->capacity = new_capacity;
}

// Find an existing memory cell by address.
// Returns the cell pointer or NULL if not found.
static struct TacMemoryCell* tac_memory_find_cell(struct TacMemory* mem, int address) {
  for (size_t i = 0; i < mem->count; i++) {
    if (mem->cells[i].address == address) {
      return &mem->cells[i];
    }
  }
  return NULL;
}

// Ensure a memory cell exists for a given address.
// Returns a pointer to the memory cell, creating it if missing.
static struct TacMemoryCell* tac_memory_get_cell(struct TacMemory* mem, int address) {
  struct TacMemoryCell* cell = tac_memory_find_cell(mem, address);
  if (cell != NULL) {
    return cell;
  }
  tac_memory_reserve(mem);
  cell = &mem->cells[mem->count++];
  cell->address = address;
  cell->value = 0;
  cell->initialized = false;
  return cell;
}

// Allocate a contiguous range of memory slots.
// Returns the base byte address for the allocated range.
// slots must be non-zero.
static int tac_memory_alloc_range(struct TacMemory* mem, size_t slots) {
  if (slots == 0) {
    tac_interp_error("attempted to allocate zero TAC memory slots");
  }
  int base = mem->next_address;
  for (size_t i = 0; i < slots; i++) {
    int address = base + (int)(i * kTacInterpWordBytes);
    (void)tac_memory_get_cell(mem, address);
  }
  mem->next_address += (int)(slots * kTacInterpWordBytes);
  return base;
}

// Store a value into a memory cell.
static void tac_memory_store(struct TacMemory* mem, int address, uint64_t value) {
  struct TacMemoryCell* cell = tac_memory_get_cell(mem, address);
  cell->value = value;
  cell->initialized = true;
}

// Load a value from a memory cell.
// Returns the stored value.
static uint64_t tac_memory_load(struct TacMemory* mem, int address) {
  struct TacMemoryCell* cell = tac_memory_find_cell(mem, address);
  if (cell == NULL || !cell->initialized) {
    tac_interp_error("load from uninitialized address %d", address);
  }
  return cell->value;
}

// One initialized cell captured by tac_memory_copy, relative to the source base.
struct TacCellCopy {
  int offset;
  uint64_t value;
};

// Copy the cells of [src, src + size) onto [dst, dst + size). Source bytes
// that were never written (padding, unset members) leave the matching
// destination cells uninitialized, so a later read still reports the bug.
// The source is captured before any write, so overlapping ranges are safe.
static void tac_memory_copy(struct TacMemory* mem, int dst, int src, size_t size) {
  struct TacCellCopy* captured = NULL;
  size_t captured_count = 0;
  for (size_t i = 0; i < mem->count; i++) {
    const struct TacMemoryCell* cell = &mem->cells[i];
    if (!cell->initialized || cell->address < src || (size_t)(cell->address - src) >= size) {
      continue;
    }
    struct TacCellCopy* next =
        (struct TacCellCopy*)realloc(captured, (captured_count + 1) * sizeof(*captured));
    if (next == NULL) {
      free(captured);
      tac_interp_error("memory allocation failed while copying %zu bytes from %d to %d",
                       size, src, dst);
    }
    captured = next;
    captured[captured_count].offset = cell->address - src;
    captured[captured_count].value = cell->value;
    captured_count++;
  }

  for (size_t i = 0; i < mem->count; i++) {
    struct TacMemoryCell* cell = &mem->cells[i];
    if (cell->address >= dst && (size_t)(cell->address - dst) < size) {
      cell->initialized = false;
    }
  }
  for (size_t i = 0; i < captured_count; i++) {
    tac_memory_store(mem, dst + captured[i].offset, captured[i].value);
  }
  free(captured);
}

// Initialize an empty variable-binding table.
static void tac_bindings_init(struct TacBindings* bindings) {
  bindings->bindings = NULL;
  bindings->count = 0;
  bindings->capacity = 0;
}

// Release memory held by a TacBindings structure.
static void tac_bindings_destroy(struct TacBindings* bindings) {
  free(bindings->bindings);
  bindings->bindings = NULL;
  bindings->count = 0;
  bindings->capacity = 0;
}

// Grow a binding list if needed.
// Ensures capacity for at least one more binding.
static void tac_bindings_reserve(struct TacBindings* bindings) {
  if (bindings->count < bindings->capacity) {
    return;
  }
  size_t new_capacity = (bindings->capacity == 0)
                            ? kTacInterpInitialBindingCapacity
                            : bindings->capacity * kTacInterpGrowthFactor;
  struct TacBinding* next =
      (struct TacBinding*)realloc(bindings->bindings, new_capacity * sizeof(struct TacBinding));
  if (next == NULL) {
    tac_interp_error("memory allocation failed while growing TAC bindings");
  }
  bindings->bindings = next;
  bindings->capacity = new_capacity;
}

// Find an existing binding by name.
// Returns the binding pointer or NULL if not found.
static struct TacBinding* tac_bindings_find(struct TacBindings* bindings, const struct Slice* name) {
  for (size_t i = 0; i < bindings->count; i++) {
    if (compare_slice_to_slice(bindings->bindings[i].name, name)) {
      return &bindings->bindings[i];
    }
  }
  return NULL;
}

// Create or return a binding with a specific slot allocation.
// Returns the binding for the identifier, allocating storage if missing.
// slots must be non-zero.
static struct TacBinding* tac_bindings_get_or_add_range(struct TacBindings* bindings,
                                                        struct TacMemory* mem,
                                                        struct Slice* name,
                                                        size_t slots) {
  struct TacBinding* found = tac_bindings_find(bindings, name);
  if (found != NULL) {
    return found;
  }
  tac_bindings_reserve(bindings);
  struct TacBinding* binding = &bindings->bindings[bindings->count++];
  binding->name = name;
  binding->address = tac_memory_alloc_range(mem, slots);
  return binding;
}

// Create or return a binding for a name.
// Returns the binding for the identifier, allocating storage if missing.
static struct TacBinding* tac_bindings_get_or_add(struct TacBindings* bindings,
                                                  struct TacMemory* mem,
                                                  struct Slice* name) {
  return tac_bindings_get_or_add_range(bindings, mem, name, kTacInterpSingleSlot);
}

// Convert a byte span into the number of word slots required.
// Returns the number of word slots to reserve.
static size_t tac_slots_for_bytes(size_t bytes) {
  if (bytes == 0) {
    tac_interp_error("zero-sized copy offset allocation");
  }
  size_t slots = (bytes + (size_t)kTacInterpWordBytes - 1) / (size_t)kTacInterpWordBytes;
  return (slots > 0) ? slots : kTacInterpSingleSlot;
}

// Initialize an empty aggregate-storage requirement map.
static void tac_copy_offset_map_init(struct TacCopyOffsetMap* map) {
  map->entries = NULL;
  map->count = 0;
  map->capacity = 0;
}

// Release resources held by a CopyTo/FromOffset requirement map.
// Frees map storage and resets metadata.
static void tac_copy_offset_map_destroy(struct TacCopyOffsetMap* map) {
  free(map->entries);
  map->entries = NULL;
  map->count = 0;
  map->capacity = 0;
}

// Grow the CopyTo/FromOffset requirement map if needed.
// Ensures capacity for one additional entry.
static void tac_copy_offset_map_reserve(struct TacCopyOffsetMap* map) {
  if (map->count < map->capacity) {
    return;
  }
  size_t new_capacity = (map->capacity == 0)
                            ? kTacInterpInitialBindingCapacity
                            : map->capacity * kTacInterpGrowthFactor;
  struct TacCopyOffsetRequirement* next =
      (struct TacCopyOffsetRequirement*)realloc(map->entries,
                                                new_capacity * sizeof(struct TacCopyOffsetRequirement));
  if (next == NULL) {
    tac_interp_error("memory allocation failed while growing copy offset map");
  }
  map->entries = next;
  map->capacity = new_capacity;
}

// Find an existing CopyTo/FromOffset requirement by name.
// Returns the entry pointer or NULL if not found.
static struct TacCopyOffsetRequirement* tac_copy_offset_map_find(struct TacCopyOffsetMap* map,
                                                                 const struct Slice* name) {
  for (size_t i = 0; i < map->count; i++) {
    if (compare_slice_to_slice(map->entries[i].name, name)) {
      return &map->entries[i];
    }
  }
  return NULL;
}

// Record the maximum byte span required for a CopyTo/FromOffset base.
// map is the requirement map; name is the variable name; bytes is required span.
static void tac_copy_offset_map_update(struct TacCopyOffsetMap* map,
                                       struct Slice* name,
                                       size_t bytes) {
  if (name == NULL) {
    tac_interp_error("copy offset requirement missing base name");
  }
  struct TacCopyOffsetRequirement* entry = tac_copy_offset_map_find(map, name);
  if (entry != NULL) {
    if (bytes > entry->bytes) {
      entry->bytes = bytes;
    }
    return;
  }
  tac_copy_offset_map_reserve(map);
  map->entries[map->count].name = name;
  map->entries[map->count].bytes = bytes;
  map->count++;
}

// Compute the byte span required for a CopyTo/FromOffset access.
// Returns the byte span needed to cover the access.
static size_t tac_copy_offset_required_bytes(const char* op_name,
                                             int offset,
                                             const struct Type* type,
                                             const struct Slice* base_name) {
  if (offset < 0) {
    tac_interp_error("%s uses negative offset %d", op_name, offset);
  }
  if (type == NULL) {
    tac_interp_error("%s missing type information", op_name);
  }
  size_t size = get_type_size((struct Type*)type);
  if (size == 0) {
    tac_interp_error("%s has zero-sized type", op_name);
  }
  size_t base = (size_t)offset;
  if (size > SIZE_MAX - base) {
    tac_interp_error("%s size overflow for %.*s",
                     op_name,
                     base_name ? (int)base_name->len : 0,
                     base_name ? base_name->start : "<unknown>");
  }
  return base + size;
}

// Collect CopyTo/FromOffset storage requirements for a TAC function body.
// Populates map with max byte spans for each base variable.
static void tac_collect_copy_offset_requirements(struct TacCopyOffsetMap* map,
                                                 const struct TACInstr* body) {
  for (const struct TACInstr* cur = body; cur != NULL; cur = cur->next) {
    switch (cur->type) {
      case TACVOLATILE_COPY_TO_OFFSET:
      case TACCOPY_TO_OFFSET: {
        struct Slice* base = cur->instr.tac_copy_to_offset.dst;
        struct Val* src = cur->instr.tac_copy_to_offset.src;
        struct Type* dst_type = cur->instr.tac_copy_to_offset.dst_type;
        size_t bytes = tac_copy_offset_required_bytes("copy-to-offset",
                                                      cur->instr.tac_copy_to_offset.offset,
                                                      dst_type != NULL ? dst_type : (src ? src->type : NULL),
                                                      base);
        tac_copy_offset_map_update(map, base, bytes);
        break;
      }
      case TACVOLATILE_COPY_FROM_OFFSET:
      case TACCOPY_FROM_OFFSET: {
        struct Slice* base = cur->instr.tac_copy_from_offset.src;
        struct Val* dst = cur->instr.tac_copy_from_offset.dst;
        size_t bytes = tac_copy_offset_required_bytes("copy-from-offset",
                                                      cur->instr.tac_copy_from_offset.offset,
                                                      dst ? dst->type : NULL,
                                                      base);
        tac_copy_offset_map_update(map, base, bytes);
        break;
      }
      default:
        break;
    }
  }
}

// Pre-allocate local storage for CopyTo/FromOffset base variables.
// Ensures local bindings exist for each CopyTo/FromOffset base variable.
static void tac_preallocate_copy_offsets(struct TacFrame* frame,
                                         struct TacInterpreter* interp,
                                         const struct TACInstr* body) {
  struct TacCopyOffsetMap map;
  tac_copy_offset_map_init(&map);
  tac_collect_copy_offset_requirements(&map, body);

  for (size_t i = 0; i < map.count; i++) {
    struct Slice* name = map.entries[i].name;
    if (name == NULL) {
      continue;
    }
    if (tac_bindings_find(&interp->globals, name) != NULL) {
      continue;
    }
    // Reserve the whole object, not just the bytes these offset copies touch:
    // a later GetAddress reuses this binding, and pointer accesses through
    // it may reach any element (e.g. `arr[0] = 0; f(arr);`).
    size_t bytes = map.entries[i].bytes;
    struct SymbolEntry* entry = global_symbol_table != NULL
        ? symbol_table_get(global_symbol_table, name)
        : NULL;
    if (entry != NULL && entry->type != NULL) {
      size_t object_bytes = get_type_size(entry->type);
      if (object_bytes != (size_t)-1 && object_bytes > bytes) {
        bytes = object_bytes;
      }
    }
    size_t slots = tac_slots_for_bytes(bytes);
    (void)tac_bindings_get_or_add_range(&frame->locals, &interp->memory, name, slots);
  }

  tac_copy_offset_map_destroy(&map);
}

// Initialize an empty function table and its first synthetic address.
static void tac_function_table_init(struct TacFunctionTable* table) {
  table->entries = NULL;
  table->count = 0;
  table->capacity = 0;
  table->next_address = kTacInterpFunctionAddrBase;
}

// Release memory held by a TacFunctionTable.
// Frees the entries array and resets metadata.
static void tac_function_table_destroy(struct TacFunctionTable* table) {
  free(table->entries);
  table->entries = NULL;
  table->count = 0;
  table->capacity = 0;
  table->next_address = 0;
}

// Grow the function table if needed.
// Ensures capacity for at least one more entry.
static void tac_function_table_reserve(struct TacFunctionTable* table) {
  if (table->count < table->capacity) {
    return;
  }
  size_t new_capacity = (table->capacity == 0)
                            ? kTacInterpInitialBindingCapacity
                            : table->capacity * kTacInterpGrowthFactor;
  struct TacFunctionEntry* next =
      (struct TacFunctionEntry*)realloc(table->entries, new_capacity * sizeof(*next));
  if (next == NULL) {
    tac_interp_error("memory allocation failed while growing TAC function table");
  }
  table->entries = next;
  table->capacity = new_capacity;
}

// Find a function table entry by name.
// Returns the entry pointer or NULL if not found.
static struct TacFunctionEntry* tac_function_table_find_name(struct TacFunctionTable* table,
                                                             const struct Slice* name) {
  for (size_t i = 0; i < table->count; i++) {
    if (compare_slice_to_slice(table->entries[i].name, name)) {
      return &table->entries[i];
    }
  }
  return NULL;
}

// Find a function table entry by address.
// Returns the entry pointer or NULL if not found.
static struct TacFunctionEntry* tac_function_table_find_address(struct TacFunctionTable* table,
                                                                int address) {
  for (size_t i = 0; i < table->count; i++) {
    if (table->entries[i].address == address) {
      return &table->entries[i];
    }
  }
  return NULL;
}

// Return the name stored in a TAC top-level variant.
// Returns NULL if top is NULL or the type is unrecognized.
static struct Slice* tac_top_name(const struct TopLevel* top) {
  if (top == NULL) {
    return NULL;
  }
  switch (top->type) {
    case FUNC:
      return top->top.tac_func.name;
    case STATIC_VAR:
      return top->top.tac_static_var.name;
    case STATIC_CONST:
      return top->top.tac_static_const.name;
  }
  return NULL;
}

// Return static-variable or static-constant payload fields.
// Returns true if top is a static item and fills the out parameters.
static bool tac_top_static_fields(const struct TopLevel* top,
                                  struct Slice** name,
                                  struct Type** var_type,
                                  struct InitList** init_values) {
  if (top == NULL) {
    return false;
  }
  if (top->type == STATIC_VAR) {
    *name = top->top.tac_static_var.name;
    *var_type = top->top.tac_static_var.var_type;
    *init_values = top->top.tac_static_var.init_values;
    return true;
  }
  if (top->type == STATIC_CONST) {
    *name = top->top.tac_static_const.name;
    *var_type = top->top.tac_static_const.var_type;
    *init_values = top->top.tac_static_const.init_values;
    return true;
  }
  return false;
}

// Register a function in the table and return its synthetic address.
// Returns the assigned synthetic address for func.
// Each function name is registered at most once.
static int tac_function_table_register(struct TacFunctionTable* table,
                                       const struct TopLevel* func) {
  if (func == NULL || func->type != FUNC || func->top.tac_func.name == NULL) {
    tac_interp_error("attempted to register a null function in TAC function table");
  }
  struct Slice* func_name = func->top.tac_func.name;
  struct TacFunctionEntry* existing = tac_function_table_find_name(table, func_name);
  if (existing != NULL) {
    return existing->address;
  }
  if (table->next_address > INT_MAX - kTacInterpWordBytes) {
    tac_interp_error("function address space exhausted in TAC interpreter");
  }
  tac_function_table_reserve(table);
  struct TacFunctionEntry* entry = &table->entries[table->count++];
  entry->name = func_name;
  entry->func = func;
  entry->address = table->next_address;
  table->next_address += kTacInterpWordBytes;
  return entry->address;
}

// Populate the function table from a TAC program.
// Registers all top-level functions for pointer resolution.
static void tac_function_table_populate(struct TacFunctionTable* table,
                                        const struct TACProg* prog) {
  for (const struct TopLevel* cur = prog->head; cur != NULL; cur = cur->next) {
    if (cur->type == FUNC) {
      (void)tac_function_table_register(table, cur);
    }
  }
}

// Select the binding list that should store a variable.
// Returns the bindings list to use for the identifier.
static struct TacBindings* tac_select_bindings(struct TacInterpreter* interp,
                                               struct TacFrame* frame,
                                               struct Slice* name) {
  if (tac_bindings_find(&interp->globals, name) != NULL) {
    return &interp->globals;
  }
  return &frame->locals;
}

// Read a variable value by name.
// Returns the stored integer value.
static uint64_t tac_read_var(struct TacInterpreter* interp,
                             struct TacFrame* frame,
                             struct Slice* name) {
  struct TacBinding* binding = tac_bindings_find(&interp->globals, name);
  if (binding == NULL) {
    binding = tac_bindings_find(&frame->locals, name);
  }
  if (binding == NULL) {
    tac_interp_error("read from unknown variable %.*s", (int)name->len, name->start);
  }
  return tac_memory_load(&interp->memory, binding->address);
}

// Write a variable value by name, creating storage if needed.
static void tac_write_var(struct TacInterpreter* interp,
                          struct TacFrame* frame,
                          struct Slice* name,
                          uint64_t value) {
  struct TacBindings* bindings = tac_select_bindings(interp, frame, name);
  struct TacBinding* binding = tac_bindings_get_or_add(bindings, &interp->memory, name);
  tac_memory_store(&interp->memory, binding->address, value);
}

// Determine the base element size for a type (flattening arrays).
// Returns the size in bytes of the innermost element type.
static size_t tac_base_element_size(const struct Type* type) {
  const struct Type* cur = type;
  while (cur != NULL && cur->type == ARRAY_TYPE) {
    cur = cur->type_data.array_type.element_type;
  }
  if (cur == NULL) {
    return 0;
  }
  return get_type_size((struct Type*)cur);
}

// Map a static initializer kind to its byte size.
// Returns the size in bytes for one initializer entry.
static size_t tac_static_init_size(enum StaticInitType init_type) {
  switch (init_type) {
    case CHAR_INIT:
    case UCHAR_INIT:
      return 1;
    case SHORT_INIT:
    case USHORT_INIT:
      return 2;
    case INT_INIT:
    case UINT_INIT:
      return 4;
    case LONG_INIT:
    case ULONG_INIT:
      return 8;
    case POINTER_INIT:
      return (size_t)kTacInterpWordBytes;
    case ZERO_INIT:
      return 0;
    default:
      return 0;
  }
}

// Determine the slot count needed for an addressable type.
// Returns the number of word slots to reserve.
static size_t tac_slots_for_type(const struct Type* type) {
  if (type == NULL) {
    return kTacInterpSingleSlot;
  }
  size_t bytes = get_type_size((struct Type*)type);
  if (bytes == 0 || bytes == (size_t)-1) {
    tac_interp_error("invalid type size %zu for slot allocation", bytes);
  }
  return tac_slots_for_bytes(bytes);
}

// Resolve the address associated with a variable name.
// Returns the address for the variable, allocating if needed.
static int tac_address_of(struct TacInterpreter* interp,
                          struct TacFrame* frame,
                          struct Slice* name,
                          size_t slots) {
  struct TacBindings* bindings = tac_select_bindings(interp, frame, name);
  struct TacBinding* binding =
      tac_bindings_get_or_add_range(bindings, &interp->memory, name, slots);
  return binding->address;
}

// Return true for struct and union types, whose TAC values are whole objects
// carried as snapshot addresses (see the file comment).
static bool tac_is_aggregate_type(const struct Type* type) {
  return type != NULL && (type->type == STRUCT_TYPE || type->type == UNION_TYPE);
}

// Copy the aggregate at addr into fresh storage and return the new address,
// so the value is unaffected by later writes to the original object.
static uint64_t tac_snapshot_aggregate(struct TacInterpreter* interp, int addr,
                                       const struct Type* type) {
  size_t size = get_type_size((struct Type*)type);
  int snapshot = tac_memory_alloc_range(&interp->memory, tac_slots_for_bytes(size));
  tac_memory_copy(&interp->memory, snapshot, addr, size);
  return (uint64_t)snapshot;
}

// Write the aggregate value `value` (a snapshot address) into the object at addr.
static void tac_store_aggregate(struct TacInterpreter* interp, int addr,
                                const struct Type* type, uint64_t value) {
  tac_memory_copy(&interp->memory, addr, (int)value, get_type_size((struct Type*)type));
}

// Return the storage address of an aggregate variable, allocating it if needed.
static int tac_aggregate_address(struct TacInterpreter* interp, struct TacFrame* frame,
                                 struct Slice* name, const struct Type* type) {
  return tac_address_of(interp, frame, name, tac_slots_for_type(type));
}

// Evaluate a TAC value to its integer representation.
// Returns the integer representation of the value.
// Variable values must be initialized before use.
static uint64_t tac_eval_val(struct TacInterpreter* interp,
                             struct TacFrame* frame,
                             const struct Val* val) {
  if (val == NULL) {
    tac_interp_error("attempted to evaluate a NULL TAC value");
  }
  switch (val->val_type) {
    case CONSTANT:
      return val->val.const_value;
    case VARIABLE:
      if (val->type != NULL && val->type->type == ARRAY_TYPE) {
        size_t slots = tac_slots_for_type(val->type);
        int addr = tac_address_of(interp, frame, val->val.var_name, slots);
        return (uint64_t)addr;
      }
      if (tac_is_aggregate_type(val->type)) {
        int addr = tac_aggregate_address(interp, frame, val->val.var_name, val->type);
        return tac_snapshot_aggregate(interp, addr, val->type);
      }
      return tac_read_var(interp, frame, val->val.var_name);
    default:
      tac_interp_error("unknown TAC value type %d", (int)val->val_type);
      return 0;
  }
}

// Match the target machine's scalar write width before storing a TAC value.
// Narrow unsigned results are masked, while narrow signed results are extended
// after truncation so later arithmetic sees the same mathematical value.
static uint64_t tac_normalize_scalar(uint64_t value, const struct Type* type) {
  if (type == NULL || (!is_arithmetic_type((struct Type*)type) &&
                       !is_pointer_type((struct Type*)type))) {
    return value;
  }
  size_t bits = get_type_size((struct Type*)type) * kTacInterpTargetByteBits;
  size_t raw_bits = sizeof(value) * CHAR_BIT;
  if (bits == 0 || bits >= raw_bits) {
    return value;
  }
  uint64_t mask = (UINT64_C(1) << bits) - UINT64_C(1);
  value &= mask;
  if (is_signed_type((struct Type*)type) &&
      (value & (UINT64_C(1) << (bits - 1))) != 0) {
    value |= ~mask;
  }
  return value;
}

// Assign a TAC value to a destination variable.
// dst must be a VARIABLE value. For an aggregate dst, value is the address of
// the source object, whose cells are copied into dst's storage.
static void tac_assign_val(struct TacInterpreter* interp,
                           struct TacFrame* frame,
                           const struct Val* dst,
                           uint64_t value) {
  if (dst == NULL || dst->val_type != VARIABLE) {
    tac_interp_error("assignment target is not a variable");
  }
  if (tac_is_aggregate_type(dst->type)) {
    int addr = tac_aggregate_address(interp, frame, dst->val.var_name, dst->type);
    tac_store_aggregate(interp, addr, dst->type, value);
    return;
  }
  tac_write_var(interp, frame, dst->val.var_name,
                tac_normalize_scalar(value, dst->type));
}

// Report an arithmetic result C leaves undefined; the interpreted program has
// undefined behavior, so execution cannot continue.
ANALYSIS_NORETURN static void tac_arith_error(enum ConstEvalStatus status,
                                              const char* what, bool remainder) {
  switch (status) {
    case CONST_EVAL_DIV_BY_ZERO:
      tac_interp_error("%s by zero in %s", remainder ? "modulo" : "division", what);
    case CONST_EVAL_SIGNED_OVERFLOW:
      tac_interp_error("signed %s overflow (minimum value by -1) in %s",
                       remainder ? "remainder" : "division", what);
    case CONST_EVAL_BAD_SHIFT:
      tac_interp_error("shift count is negative or not less than the operand width in %s", what);
    default:
      tac_interp_error("operand type has no integer width in %s", what);
  }
}

// Determine the result of a TAC conditional jump.
// Returns true if the condition is satisfied.
static bool tac_condition_true(enum TACCondition cond, uint64_t left,
                               const struct Type* left_type, uint64_t right,
                               const struct Type* right_type) {
  bool taken;
  enum ConstEvalStatus status =
      const_eval_condition(cond, left, left_type, right, right_type, &taken);
  if (status != CONST_EVAL_OK) {
    tac_interp_error("cannot evaluate TAC condition %d on operand type kinds %d and %d",
                     (int)cond, left_type == NULL ? -1 : (int)left_type->type,
                     right_type == NULL ? -1 : (int)right_type->type);
  }
  return taken;
}

// Apply a unary operator to a value of `type` (the source type for `!`, whose
// result is always 0 or 1; otherwise the destination type).
static uint64_t tac_apply_unary(enum UnOp op, uint64_t value, const struct Type* type) {
  uint64_t result;
  enum ConstEvalStatus status = const_eval_unary(op, value, type, &result);
  if (status != CONST_EVAL_OK) {
    tac_interp_error("unsupported unary operator %d or operand type", (int)op);
  }
  return result;
}

// Apply a binary operator to typed operands, producing a value of result_type.
static uint64_t tac_apply_binary(enum ALUOp op,
                                 uint64_t left, const struct Type* left_type,
                                 uint64_t right, const struct Type* right_type,
                                 const struct Type* result_type) {
  uint64_t result;
  enum ConstEvalStatus status =
      const_eval_alu(op, left, left_type, right, right_type, result_type, &result);
  if (status != CONST_EVAL_OK) {
    tac_arith_error(status, "TACBINARY", op == ALU_SMOD || op == ALU_UMOD);
  }
  return result;
}

// Index every TAC label in a function body for constant-time jump lookup.
static void tac_collect_labels(struct TacFrame* frame, struct TACInstr* body) {
  for (struct TACInstr* cur = body; cur != NULL; cur = cur->next) {
    if (cur->type != TACLABEL) {
      continue;
    }
    struct Slice* label = cur->instr.tac_label.label;
    for (size_t i = 0; i < frame->label_count; i++) {
      if (compare_slice_to_slice(frame->labels[i].label, label)) {
        tac_interp_error("duplicate label %.*s in TAC function",
                         (int)label->len, label->start);
      }
    }
    if (frame->label_count == frame->label_capacity) {
      size_t new_capacity = (frame->label_capacity == 0)
                                ? kTacInterpInitialLabelCapacity
                                : frame->label_capacity * kTacInterpGrowthFactor;
      struct TacLabelEntry* next =
          (struct TacLabelEntry*)realloc(frame->labels, new_capacity * sizeof(struct TacLabelEntry));
      if (next == NULL) {
        tac_interp_error("memory allocation failed while building label table");
      }
      frame->labels = next;
      frame->label_capacity = new_capacity;
    }
    frame->labels[frame->label_count].label = label;
    frame->labels[frame->label_count].instr = cur;
    frame->label_count++;
  }
}

// Look up a label instruction in the current frame.
// Returns the instruction pointer for the label.
static struct TACInstr* tac_find_label(struct TacFrame* frame, struct Slice* label) {
  for (size_t i = 0; i < frame->label_count; i++) {
    if (compare_slice_to_slice(frame->labels[i].label, label)) {
      return frame->labels[i].instr;
    }
  }
  tac_interp_error("unknown label %.*s in TAC jump", (int)label->len, label->start);
  return NULL;
}

// Initialize one call frame with empty locals and indexed jump labels.
static void tac_frame_init(struct TacFrame* frame, struct TacInterpreter* interp, struct TACInstr* body) {
  tac_bindings_init(&frame->locals);
  frame->labels = NULL;
  frame->label_count = 0;
  frame->label_capacity = 0;
  tac_collect_labels(frame, body);
  tac_preallocate_copy_offsets(frame, interp, body);
}

// Release resources associated with a function frame.
static void tac_frame_destroy(struct TacFrame* frame) {
  tac_bindings_destroy(&frame->locals);
  free(frame->labels);
  frame->labels = NULL;
  frame->label_count = 0;
  frame->label_capacity = 0;
}

// Execute supported built-in calls that have no TAC definition.
// Returns true if a builtin was handled and writes its result to out_result.
static bool tac_try_builtin_call(const struct TACCall* call,
                                 const uint64_t* args,
                                 uint64_t* out_result) {
  if (compare_slice_to_pointer(call->func_name, kTacBuiltinPutcharName)) {
    if (call->num_args != kTacBuiltinPutcharArgCount) {
      tac_interp_error("putchar expects %zu argument, got %zu",
                       kTacBuiltinPutcharArgCount,
                       call->num_args);
    }
    int result = fputc((unsigned char)args[0], stdout);
    if (result == EOF) {
      tac_interp_error("putchar failed while writing output");
    }
    *out_result = (uint64_t)result;
    return true;
  }
  return false;
}

// Execute a TAC function.
// Returns the value produced by a return, tail-called function, or tail-called builtin.
// Tail calls are executed as an ordinary call followed by a return: the
// caller's frame stays alive while the callee runs, so pointers into it remain
// valid. Whether a tail call may actually release the frame early is decided
// during asm generation, not here.
static uint64_t tac_execute_function(struct TacInterpreter* interp,
                                     const struct TopLevel* func,
                                     const uint64_t* args,
                                     size_t num_args) {
  if (func == NULL || func->type != FUNC) {
    tac_interp_error("attempted to call a non-function top-level entry");
  }
  const struct TACFunc* fn = &func->top.tac_func;
  if (fn->num_params != num_args) {
    tac_interp_error("argument count mismatch calling %.*s (expected %zu, got %zu)",
                     (int)fn->name->len, fn->name->start,
                     fn->num_params, num_args);
  }

  struct TacFrame frame;
  tac_frame_init(&frame, interp, fn->body.head);

  for (size_t i = 0; i < num_args; i++) {
    // TACFunc records only parameter names; their types live in the global
    // symbol table, which typechecking fills for every (uniquified) identifier.
    struct SymbolEntry* param = global_symbol_table != NULL
        ? symbol_table_get(global_symbol_table, fn->params[i])
        : NULL;
    if (param != NULL && tac_is_aggregate_type(param->type)) {
      int addr = tac_aggregate_address(interp, &frame, fn->params[i], param->type);
      tac_store_aggregate(interp, addr, param->type, args[i]);
    } else {
      tac_write_var(interp, &frame, fn->params[i], args[i]);
    }
  }

  struct TACInstr* pc = fn->body.head;
  while (pc != NULL) {
    switch (pc->type) {
      case TACRETURN: {
        uint64_t value = pc->instr.tac_return.src
                             ? tac_eval_val(interp, &frame, pc->instr.tac_return.src)
                             : 0;
        tac_frame_destroy(&frame);
        return value;
      }
      case TACUNARY: {
        uint64_t src = tac_eval_val(interp, &frame, pc->instr.tac_unary.src);
        const struct Type* un_type =
            (pc->instr.tac_unary.dst != NULL) ? pc->instr.tac_unary.dst->type : NULL;
        if ((un_type == NULL || pc->instr.tac_unary.op == BOOL_NOT) &&
            pc->instr.tac_unary.src != NULL) {
          un_type = pc->instr.tac_unary.src->type;
        }
        uint64_t result = tac_apply_unary(pc->instr.tac_unary.op, src, un_type);
        tac_assign_val(interp, &frame, pc->instr.tac_unary.dst, result);
        break;
      }
      case TACBINARY: {
        uint64_t left = tac_eval_val(interp, &frame, pc->instr.tac_binary.src1);
        uint64_t right = tac_eval_val(interp, &frame, pc->instr.tac_binary.src2);
        uint64_t result = tac_apply_binary(pc->instr.tac_binary.alu_op,
                                           left, pc->instr.tac_binary.src1->type,
                                           right, pc->instr.tac_binary.src2->type,
                                           pc->instr.tac_binary.dst->type);
        tac_assign_val(interp, &frame, pc->instr.tac_binary.dst, result);
        break;
      }
      case TACVOLATILE_READ:
      case TACVOLATILE_WRITE:
      case TACCOPY: {
        uint64_t value = tac_eval_val(interp, &frame, pc->instr.tac_copy.src);
        tac_assign_val(interp, &frame, pc->instr.tac_copy.dst, value);
        break;
      }
      case TACCOND_JUMP: {
        uint64_t left = tac_eval_val(interp, &frame, pc->instr.tac_cond_jump.src1);
        uint64_t right = tac_eval_val(interp, &frame, pc->instr.tac_cond_jump.src2);
        if (tac_condition_true(pc->instr.tac_cond_jump.condition,
                               left, pc->instr.tac_cond_jump.src1->type,
                               right, pc->instr.tac_cond_jump.src2->type)) {
          pc = tac_find_label(&frame, pc->instr.tac_cond_jump.label);
          continue;
        }
        break;
      }
      case TACJUMP: {
        pc = tac_find_label(&frame, pc->instr.tac_jump.label);
        continue;
      }
      case TACLABEL:
        break;
      case TACCALL:
      case TACTAIL_CALL: {
        bool is_tail = pc->type == TACTAIL_CALL;
        struct TACCall call = is_tail
            ? (struct TACCall) {
                .func_name = pc->instr.tac_tail_call.func_name,
                .dst = pc->instr.tac_tail_call.dst,
                .args = pc->instr.tac_tail_call.args,
                .num_args = pc->instr.tac_tail_call.num_args,
              }
            : pc->instr.tac_call;
        uint64_t* call_args = NULL;
        if (call.num_args > 0) {
          call_args = (uint64_t*)malloc(sizeof(uint64_t) * call.num_args);
          if (call_args == NULL) {
            tac_interp_error("memory allocation failed while preparing call arguments");
          }
          for (size_t i = 0; i < call.num_args; i++) {
            call_args[i] = tac_eval_val(interp, &frame, &call.args[i]);
          }
        }
        const struct TopLevel* callee = NULL;
        for (const struct TopLevel* cur = interp->prog->head; cur != NULL; cur = cur->next) {
          if (cur->type == FUNC && compare_slice_to_slice(cur->top.tac_func.name, call.func_name)) {
            callee = cur;
            break;
          }
        }
        if (callee == NULL) {
          uint64_t builtin_result = 0;
          if (tac_try_builtin_call(&call, call_args, &builtin_result)) {
            free(call_args);
            if (is_tail) {
              tac_frame_destroy(&frame);
              return builtin_result;
            }
            if (call.dst != NULL) {
              tac_assign_val(interp, &frame, call.dst, builtin_result);
            }
            break;
          }
          tac_interp_error("%s to unknown function %.*s",
                           is_tail ? "tail call" : "call",
                           (int)call.func_name->len, call.func_name->start);
        }
        uint64_t result = tac_execute_function(interp, callee, call_args, call.num_args);
        free(call_args);
        if (is_tail) {
          tac_frame_destroy(&frame);
          return result;
        }
        if (call.dst != NULL) {
          tac_assign_val(interp, &frame, call.dst, result);
        }
        break;
      }
      case TACCALL_INDIRECT:
      case TACTAIL_CALL_INDIRECT: {
        bool is_tail = pc->type == TACTAIL_CALL_INDIRECT;
        struct TACCallIndirect call = is_tail
            ? (struct TACCallIndirect) {
                .func = pc->instr.tac_tail_call_indirect.func,
                .dst = pc->instr.tac_tail_call_indirect.dst,
                .args = pc->instr.tac_tail_call_indirect.args,
                .num_args = pc->instr.tac_tail_call_indirect.num_args,
              }
            : pc->instr.tac_call_indirect;
        uint64_t* call_args = NULL;
        if (call.num_args > 0) {
          call_args = (uint64_t*)malloc(sizeof(uint64_t) * call.num_args);
          if (call_args == NULL) {
            tac_interp_error("memory allocation failed while preparing indirect call arguments");
          }
          for (size_t i = 0; i < call.num_args; i++) {
            call_args[i] = tac_eval_val(interp, &frame, &call.args[i]);
          }
        }
        if (call.func == NULL) {
          free(call_args);
          tac_interp_error("indirect %s missing function operand", is_tail ? "tail call" : "call");
        }
        uint64_t callee_addr_val = tac_eval_val(interp, &frame, call.func);
        if (callee_addr_val == 0) {
          free(call_args);
          tac_interp_error("%s through null function pointer", is_tail ? "tail call" : "call");
        }
        if (callee_addr_val > (uint64_t)INT_MAX) {
          free(call_args);
          tac_interp_error("function pointer address out of range: %llu",
                           (unsigned long long)callee_addr_val);
        }
        struct TacFunctionEntry* callee_entry =
            tac_function_table_find_address(&interp->functions, (int)callee_addr_val);
        if (callee_entry == NULL || callee_entry->func == NULL) {
          free(call_args);
          tac_interp_error("%s through unknown function pointer address %d",
                           is_tail ? "tail call" : "call", (int)callee_addr_val);
        }
        uint64_t result = tac_execute_function(interp,
                                               callee_entry->func,
                                               call_args,
                                               call.num_args);
        free(call_args);
        if (is_tail) {
          tac_frame_destroy(&frame);
          return result;
        }
        if (call.dst != NULL) {
          tac_assign_val(interp, &frame, call.dst, result);
        }
        break;
      }
      case TACGET_ADDRESS: {
        struct Val* src = pc->instr.tac_get_address.src;
        if (src == NULL || src->val_type != VARIABLE) {
          tac_interp_error("get-address requires a variable source");
        }
        if (src->type != NULL && src->type->type == FUN_TYPE) {
          struct TacFunctionEntry* entry =
              tac_function_table_find_name(&interp->functions, src->val.var_name);
          if (entry == NULL) {
            tac_interp_error("unknown function in get-address %.*s",
                             (int)src->val.var_name->len,
                             src->val.var_name->start);
          }
          tac_assign_val(interp, &frame, pc->instr.tac_get_address.dst,
                         (uint64_t)entry->address);
          break;
        }
        size_t slots = tac_slots_for_type(src->type);
        int addr = tac_address_of(interp, &frame, src->val.var_name, slots);
        tac_assign_val(interp, &frame, pc->instr.tac_get_address.dst, (uint64_t)addr);
        break;
      }
      case TACVOLATILE_LOAD:
      case TACLOAD: {
        int addr = (int)tac_eval_val(interp, &frame, pc->instr.tac_load.src_ptr) +
                   pc->instr.tac_load.offset;
        // An aggregate load passes the object's address; tac_assign_val copies it.
        uint64_t value = tac_is_aggregate_type(pc->instr.tac_load.dst->type)
            ? (uint64_t)addr
            : tac_memory_load(&interp->memory, addr);
        tac_assign_val(interp, &frame, pc->instr.tac_load.dst, value);
        break;
      }
      case TACVOLATILE_STORE:
      case TACSTORE: {
        int addr = (int)tac_eval_val(interp, &frame, pc->instr.tac_store.dst_ptr) +
                   pc->instr.tac_store.offset;
        const struct Val* src = pc->instr.tac_store.src;
        uint64_t value = tac_eval_val(interp, &frame, src);
        if (tac_is_aggregate_type(src->type)) {
          tac_store_aggregate(interp, addr, src->type, value);
        } else {
          tac_memory_store(&interp->memory, addr, value);
        }
        break;
      }
      case TACVOLATILE_COPY_TO_OFFSET:
      case TACCOPY_TO_OFFSET: {
        struct Slice* dst = pc->instr.tac_copy_to_offset.dst;
        if (dst == NULL) {
          tac_interp_error("copy-to-offset missing destination");
        }
        struct TacBinding* binding = tac_bindings_find(&interp->globals, dst);
        if (binding == NULL) {
          binding = tac_bindings_find(&frame.locals, dst);
        }
        if (binding == NULL) {
          tac_interp_error("copy-to-offset unknown base %.*s",
                           (int)dst->len, dst->start);
        }
        if (pc->instr.tac_copy_to_offset.offset < 0) {
          tac_interp_error("copy-to-offset negative offset %d",
                           pc->instr.tac_copy_to_offset.offset);
        }
        const struct Val* src = pc->instr.tac_copy_to_offset.src;
        uint64_t value = tac_eval_val(interp, &frame, src);
        int addr = binding->address + pc->instr.tac_copy_to_offset.offset;
        if (tac_is_aggregate_type(src->type)) {
          tac_store_aggregate(interp, addr, src->type, value);
        } else {
          tac_memory_store(&interp->memory, addr, value);
        }
        break;
      }
      case TACVOLATILE_COPY_FROM_OFFSET:
      case TACCOPY_FROM_OFFSET: {
        struct Slice* src = pc->instr.tac_copy_from_offset.src;
        struct Val* dst = pc->instr.tac_copy_from_offset.dst;
        if (src == NULL || dst == NULL) {
          tac_interp_error("copy-from-offset missing source or destination");
        }
        struct TacBinding* binding = tac_bindings_find(&interp->globals, src);
        if (binding == NULL) {
          binding = tac_bindings_find(&frame.locals, src);
        }
        if (binding == NULL) {
          tac_interp_error("copy-from-offset unknown base %.*s",
                           (int)src->len, src->start);
        }
        if (pc->instr.tac_copy_from_offset.offset < 0) {
          tac_interp_error("copy-from-offset negative offset %d",
                           pc->instr.tac_copy_from_offset.offset);
        }
        int addr = binding->address + pc->instr.tac_copy_from_offset.offset;
        // An aggregate member passes its address; tac_assign_val copies it.
        uint64_t value = tac_is_aggregate_type(dst->type)
            ? (uint64_t)addr
            : tac_memory_load(&interp->memory, addr);
        tac_assign_val(interp, &frame, dst, value);
        break;
      }
      case TACBOUNDARY:
        // No operation needed for boundary markers in the interpreter.
        break;
      case TACTRUNC: {
        uint64_t value = tac_eval_val(interp, &frame, pc->instr.tac_trunc.src);
        size_t target_bits = pc->instr.tac_trunc.target_size * 8;
        // Truncate by masking, guarding against shifts of 64 bits.
        uint64_t mask = target_bits >= 64 ? ~0ull : ((1ull << target_bits) - 1ull);
        tac_assign_val(interp, &frame, pc->instr.tac_trunc.dst, value & mask);
        break;
      }
      case TACEXTEND: {
        uint64_t value = tac_eval_val(interp, &frame, pc->instr.tac_extend.src);
        size_t src_bits = pc->instr.tac_extend.src_size * 8;
        // Sign-extend when the source width is narrower than 64 bits.
        if (src_bits < 64) {
          uint64_t sign_bit = 1ull << (src_bits - 1);
          if ((value & sign_bit) != 0) {
            uint64_t extend_mask = ~0ull << src_bits;
            value |= extend_mask;
          }
        }
        tac_assign_val(interp, &frame, pc->instr.tac_extend.dst, value);
        break;
      }
      case TACBUILTIN: {
        // The interpreter runs one thread, so an atomic operation is the
        // load and the store it stands for. The value operand is read before
        // the destination is written, as the machine does: both can be the
        // same variable.
        //
        // The sum of a fetch-add is cut to the 32 bits of the word, not to
        // the type of the value operand: TAC passes an unsigned char or short
        // where a word is expected without converting it (lower_cast_expr in
        // TAC.c), so that type can be narrower than the word.
        const struct TACBuiltin* builtin = &pc->instr.tac_builtin;
        // typecheck_program() refuses a privileged builtin in a program that
        // is going to be interpreted, so this stops only TAC that did not
        // come through it, such as a program a test builds by hand.
        if (builtin->op != TAC_ATOMIC_EXCHANGE && builtin->op != TAC_ATOMIC_FETCH_ADD &&
            builtin->op != TAC_ATOMIC_LOAD && builtin->op != TAC_ATOMIC_STORE) {
          tac_interp_error("%s is a privileged instruction; the interpreter runs TAC "
                           "without control registers, a TLB or other cores, so it "
                           "can only be run on an emulator",
                           tac_builtin_op_name(builtin->op));
        }
        int addr = (int)tac_eval_val(interp, &frame, builtin->addr) + builtin->offset;
        uint64_t value =
            builtin->value != NULL ? tac_eval_val(interp, &frame, builtin->value) : 0;
        uint64_t old = 0;
        switch (builtin->op) {
          case TAC_ATOMIC_EXCHANGE:
            old = tac_memory_load(&interp->memory, addr);
            tac_memory_store(&interp->memory, addr, value);
            break;
          case TAC_ATOMIC_FETCH_ADD:
            old = tac_memory_load(&interp->memory, addr);
            tac_memory_store(&interp->memory, addr, (old + value) & kTacInterpWordMask);
            break;
          case TAC_ATOMIC_LOAD:
            old = tac_memory_load(&interp->memory, addr);
            break;
          case TAC_ATOMIC_STORE:
            tac_memory_store(&interp->memory, addr, value);
            break;
          default:
            // The checks above this switch keep every other operation out.
            break;
        }
        if (builtin->dst != NULL) {
          tac_assign_val(interp, &frame, builtin->dst, old);
        }
        break;
      }
      default:
        tac_interp_error("unsupported TAC instruction %d in interpreter", (int)pc->type);
    }
    pc = pc->next;
  }

  tac_frame_destroy(&frame);
  tac_interp_error("function %.*s terminated without TACRETURN or tail call",
                   (int)fn->name->len, fn->name->start);
  return 0;
}

// Allocate and initialize global/static objects from TAC top-level entries.
static void tac_init_globals(struct TacInterpreter* interp, const struct TACProg* prog) {
  const struct TopLevel* cur = (prog->statics != NULL) ? prog->statics : prog->head;
  for (; cur != NULL; cur = cur->next) {
    struct Slice* name = NULL;
    struct Type* var_type = NULL;
    struct InitList* init_values = NULL;
    if (!tac_top_static_fields(cur, &name, &var_type, &init_values)) {
      continue;
    }
    size_t slots = tac_slots_for_type(var_type);
    (void)tac_bindings_get_or_add_range(&interp->globals, &interp->memory, name, slots);
  }

  for (cur = (prog->statics != NULL) ? prog->statics : prog->head; cur != NULL; cur = cur->next) {
    struct Slice* name = NULL;
    struct Type* var_type = NULL;
    struct InitList* init_values = NULL;
    if (!tac_top_static_fields(cur, &name, &var_type, &init_values)) {
      continue;
    }
    struct TacBinding* binding = tac_bindings_find(&interp->globals, name);
    if (binding == NULL) {
      tac_interp_error("missing static binding for %.*s",
                       (int)name->len, name->start);
    }
    int base_addr = binding->address;
    size_t total_bytes = get_type_size(var_type);
    if (total_bytes == 0) {
      tac_interp_error("zero-sized static allocation for %.*s",
                       (int)name->len, name->start);
    }
    size_t elem_size = tac_base_element_size(var_type);
    if (elem_size == 0) {
      tac_interp_error("unknown static element size for %.*s",
                       (int)name->len, name->start);
    }

    // Members of an aggregate may begin at any byte offset, even when the
    // aggregate's base type is larger than a scalar memory cell.
    for (size_t byte_offset = 0; byte_offset < total_bytes; byte_offset++) {
      tac_memory_store(&interp->memory, base_addr + (int)byte_offset, 0);
    }

    struct InitList* init = init_values;
    size_t offset = 0;
    while (init != NULL) {
      struct StaticInit* init_value = init->value;
      if (init_value == NULL) {
        tac_interp_error("null static initializer for %.*s",
                         (int)name->len, name->start);
      }

      if (init_value->int_type == ZERO_INIT) {
        size_t zero_bytes = (size_t)init_value->value.num;
        for (size_t z = 0; z < zero_bytes; z++) {
          tac_memory_store(&interp->memory, base_addr + (int)(offset + z), 0);
        }
        offset += zero_bytes;
        init = init->next;
        continue;
      }

      if (init_value->int_type == STRING_INIT) {
        const struct Slice* str = init_value->value.string;
        if (str == NULL) {
          tac_interp_error("null string initializer for %.*s",
                           (int)name->len, name->start);
        }
        for (size_t i = 0; i < str->len; i++) {
          unsigned char byte = (unsigned char)str->start[i];
          tac_memory_store(&interp->memory, base_addr + (int)(offset + i), (uint64_t)byte);
        }
        offset += str->len;
        init = init->next;
        continue;
      }

      if (init_value->int_type == POINTER_INIT) {
        struct Slice* target = init_value->value.pointer;
        if (target == NULL) {
          tac_interp_error("null pointer initializer for %.*s",
                           (int)name->len, name->start);
        }
        struct TacBinding* target_binding = tac_bindings_find(&interp->globals, target);
        if (target_binding == NULL) {
          tac_interp_error("unknown static pointer target %.*s",
                           (int)target->len, target->start);
        }
        tac_memory_store(&interp->memory, base_addr + (int)offset,
                         (uint64_t)target_binding->address);
        offset += (size_t)kTacInterpWordBytes;
        init = init->next;
        continue;
      }

      size_t init_size = tac_static_init_size(init_value->int_type);
      if (init_size == 0) {
        tac_interp_error("unsupported static init type %d for %.*s",
                         (int)init_value->int_type,
                         (int)name->len, name->start);
      }
      tac_memory_store(&interp->memory, base_addr + (int)offset, init_value->value.num);
      offset += init_size;
      init = init->next;
    }
  }
}

// Find the "main" function in a TAC program.
// Returns the matching function node or NULL if missing.
static const struct TopLevel* tac_find_function(const struct TACProg* prog, const struct Slice* name) {
  for (const struct TopLevel* cur = prog->head; cur != NULL; cur = cur->next) {
    if (cur->type == FUNC && compare_slice_to_slice(cur->top.tac_func.name, name)) {
      return cur;
    }
  }
  return NULL;
}

// Report missing entry point with available function names.
static void tac_report_missing_main(const struct TACProg* prog) {
  fprintf(stderr, "TAC Interpreter Error: no main function found in TAC program\n");
  fprintf(stderr, "TAC Interpreter Error: expected main length %zu\n", kTacInterpMainNameLen);
  struct Slice* head_name = tac_top_name(prog->head);
  if (head_name != NULL) {
    fprintf(stderr, "TAC Interpreter Error: head=%.*s(len=%zu)\n",
            (int)head_name->len,
            head_name->start,
            head_name->len);
  }
  struct Slice* tail_name = tac_top_name(prog->tail);
  if (prog->tail != NULL && tail_name != NULL) {
    fprintf(stderr, "TAC Interpreter Error: tail=%.*s(len=%zu) type=%d\n",
            (int)tail_name->len,
            tail_name->start,
            tail_name->len,
            (int)prog->tail->type);
  }
  for (const struct TopLevel* cur = prog->head; cur != NULL; cur = cur->next) {
    struct Slice* cur_name = tac_top_name(cur);
    if (cur_name == NULL) {
      fprintf(stderr, "TAC Interpreter Error: node type=%d name=<null>\n",
              (int)cur->type);
    } else {
      fprintf(stderr, "TAC Interpreter Error: node type=%d name=%.*s(len=%zu)\n",
              (int)cur->type,
              (int)cur_name->len,
              cur_name->start,
              cur_name->len);
    }
  }
  fprintf(stderr, "TAC Interpreter Error: available functions:");
  bool found = false;
  for (const struct TopLevel* cur = prog->head; cur != NULL; cur = cur->next) {
    if (cur->type == FUNC) {
      struct Slice* cur_name = cur->top.tac_func.name;
      fprintf(stderr, " %.*s(len=%zu)", (int)cur_name->len, cur_name->start, cur_name->len);
      found = true;
    }
  }
  if (!found) {
    fprintf(stderr, " <none>");
  }
  fprintf(stderr, "\n");
  exit(EXIT_FAILURE);
}

// Interpret a TAC program and return the result of main().
// Returns the integer result of the main function.
int tac_interpret_prog(const struct TACProg* prog) {
  if (prog == NULL) {
    tac_interp_error("cannot interpret a NULL TAC program");
  }

  struct TacInterpreter interp;
  interp.prog = prog;
  tac_memory_init(&interp.memory);
  tac_bindings_init(&interp.globals);
  tac_function_table_init(&interp.functions);
  tac_function_table_populate(&interp.functions, prog);

  struct Slice main_name = { .start = "main", .len = kTacInterpMainNameLen };
  const struct TopLevel* main_func = tac_find_function(prog, &main_name);
  if (main_func == NULL) {
    if (prog->tail != NULL &&
        prog->tail->type == FUNC &&
        compare_slice_to_slice(prog->tail->top.tac_func.name, &main_name)) {
      main_func = prog->tail;
    } else {
      tac_report_missing_main(prog);
    }
  }
  if (main_func->top.tac_func.num_params != 0) {
    tac_interp_error("main function expects %zu parameters; interpreter requires 0",
                     main_func->top.tac_func.num_params);
  }

  tac_init_globals(&interp, prog);

  uint64_t result = tac_execute_function(&interp, main_func, NULL, 0);
  tac_function_table_destroy(&interp.functions);
  tac_bindings_destroy(&interp.globals);
  tac_memory_destroy(&interp.memory);
  return (int)result;
}
