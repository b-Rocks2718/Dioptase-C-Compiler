#include "builtins.h"
#include "typechecking.h"
#include "arena.h"
#include "source_location.h"
#include "unique_name.h"
#include "const_eval.h"
#include "label_resolution.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Defined beside typecheck_args; the expression checker calls it first.
static bool typecheck_builtin_call(struct Expr* call, const struct Builtin* builtin);

// Implement typechecking and symbol table utilities.
// Annotates expressions with types and validates declarations.

// Global symbol table for the current typechecking pass.
struct SymbolTable* global_symbol_table = NULL;
struct TypeTable* global_type_table = NULL;

struct Type kIntType = { .type = INT_TYPE };
struct Type kUIntType = { .type = UINT_TYPE };
struct Type kCharType = { .type = CHAR_TYPE };
struct Type kVoidType = { .type = VOID_TYPE };

static bool typecheck_had_error;

// Whether the program is compiled with -kernel, so that it runs in kernel
// mode and may use the privileged builtins.
static bool typecheck_kernel_mode;

// Whether the TAC interpreter is going to run the program (-interp). It has
// no control registers, no TLB and no other cores, so the privileged builtins
// are refused here, where the error has a place in the source and the
// compiler still exits in the ordinary way.
static bool typecheck_interpreted;

// Apply the integer promotions to the integer operand of pointer arithmetic
// (C11 6.5.6p8 scales the promoted value by the pointee size). Without the
// cast, TAC lowering would scale the offset in the operand's own type, so a
// char or short offset whose scaled value does not fit that type would wrap.
static void promote_pointer_offset(struct Expr** offset) {
  convert_expr_type(offset, promote_integer_type(unqualify_type((*offset)->value_type)));
}

// Identify compound assignment operators.
// Returns true for +=, -=, etc.
static bool is_compound_assign_op(enum BinOp op) {
  switch (op) {
    case PLUS_EQ_OP:
    case MINUS_EQ_OP:
    case MUL_EQ_OP:
    case DIV_EQ_OP:
    case MOD_EQ_OP:
    case AND_EQ_OP:
    case OR_EQ_OP:
    case XOR_EQ_OP:
    case SHL_EQ_OP:
    case SHR_EQ_OP:
      return true;
    default:
      return false;
  }
}

// Map a compound assignment operator to its base binary operator.
// op must satisfy is_compound_assign_op(op).
// Returns the corresponding arithmetic/bitwise operator.
static enum BinOp compound_assign_base_op(enum BinOp op) {
  switch (op) {
    case PLUS_EQ_OP:
      return ADD_OP;
    case MINUS_EQ_OP:
      return SUB_OP;
    case MUL_EQ_OP:
      return MUL_OP;
    case DIV_EQ_OP:
      return DIV_OP;
    case MOD_EQ_OP:
      return MOD_OP;
    case AND_EQ_OP:
      return BIT_AND;
    case OR_EQ_OP:
      return BIT_OR;
    case XOR_EQ_OP:
      return BIT_XOR;
    case SHL_EQ_OP:
      return BIT_SHL;
    case SHR_EQ_OP:
      return BIT_SHR;
    default:
      return op;
  }
}

// Emit a formatted type error at a source location.
// Writes a diagnostic message to stdout.
static void type_error_at(const char* loc, const char* fmt, ...) {
  typecheck_had_error = true;
  struct SourceLocation where = source_location_from_ptr(loc);
  const char* filename = source_filename_for_ptr(loc);
  if (where.line == 0) {
    printf("Type error: ");
  } else {
    printf("Type error at %s:%zu:%zu: ", filename, where.line, where.column);
  }
  va_list args;
  va_start(args, fmt);
  vprintf(fmt, args);
  va_end(args);
  printf("\n");
}

// Merge storage classes across compatible declarations.
// Returns the combined storage, preserving internal linkage if present.
static enum StorageClass merge_storage_class(enum StorageClass existing,
                                             enum StorageClass incoming) {
  if (existing == STATIC || incoming == STATIC) {
    return STATIC;
  }
  if (existing == EXTERN || incoming == EXTERN) {
    return EXTERN;
  }
  return NONE;
}

// ------------------------- Typechecking Functions ------------------------- //

// Typecheck every declaration in a program.
// Returns true on success; false on any type error.
bool typecheck_program(struct Program* program, bool kernel_mode, bool interpreted) {
  typecheck_had_error = false;
  typecheck_kernel_mode = kernel_mode;
  typecheck_interpreted = interpreted;
  global_symbol_table = create_symbol_table(1024);
  global_type_table = create_type_table(1024);

  // typecheck each declaration in the program
  for (struct DeclarationList* cur = program->dclrs; cur != NULL; cur = cur->next){
    if (!typecheck_file_scope_dclr(&cur->dclr)) {
      return false;
    }
  }
  return true;
}

// Typecheck a file-scope declaration.
// Returns true on success; false on any type error.
bool typecheck_file_scope_dclr(struct Declaration* dclr) {
  switch (dclr->type) {
    case VAR_DCLR:
      return typecheck_file_scope_var(&dclr->dclr.var_dclr);
    case FUN_DCLR:
      return typecheck_func(&dclr->dclr.fun_dclr);
    case STRUCT_DCLR:
      return typecheck_struct(&dclr->dclr.struct_dclr);
    case UNION_DCLR:
      return typecheck_union(&dclr->dclr.union_dclr);
    case ENUM_DCLR:
      return typecheck_enum(&dclr->dclr.enum_dclr);
    default:
      type_error_at(NULL, "unknown declaration type in typecheck_file_scope_dclr");
      return false; // Unknown declaration type
  }
}

// Typecheck a file-scope variable declaration/definition.
// Returns true on success; false on any type error.
// Global initializers must be constant literals.
bool typecheck_file_scope_var(struct VariableDclr* var_dclr) {
  enum IdentInitType init_type = -1;
  // Infer file-scope initialization status from storage class and initializer.
  if (var_dclr->init != NULL) {
    init_type = INITIAL;
  } else if (var_dclr->storage != EXTERN) {
    init_type = TENTATIVE;
  } else {
    init_type = NO_INIT;
  }

  if (!is_complete_type(var_dclr->type)) {
    type_error_at(var_dclr->source_name->start,
                  "incomplete type for variable %.*s",
                  (int)var_dclr->source_name->len, var_dclr->source_name->start);
    return false;
  }
  if (!is_valid_type_specifier(var_dclr->type)) {
    type_error_at(var_dclr->source_name->start,
                  "invalid type for variable %.*s",
                  (int)var_dclr->source_name->len, var_dclr->source_name->start);
    return false;
  }

  // if there is an initializer, typecheck it
  struct InitList* init_list = NULL;
  if (var_dclr->init != NULL) {
    if ((init_list = is_init_const(var_dclr->type, var_dclr->init)) == NULL) {
      // global variable initializers must be constant
      if (!typecheck_had_error) {
        type_error_at(var_dclr->init->loc,
                      "non-constant initializer for global variable %.*s",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
      }
      return false;
    }

    if (!typecheck_init(var_dclr->init, var_dclr->type)) {
      return false;
    }
  }

  struct SymbolEntry* entry = symbol_table_get(global_symbol_table, var_dclr->name);

  // check if this variable has been declared before
  if (entry != NULL) {

    // reject function types
    if (entry->type->type == FUN_TYPE) {
      type_error_at(var_dclr->source_name->start,
                    "function %.*s redeclared as variable",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // ensure both declarations have the same type
    if (!compare_types(entry->type, var_dclr->type)) {
      type_error_at(var_dclr->source_name->start,
                    "conflicting declarations for variable %.*s",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // check for duplicate definitions
    if (entry->attrs->init.init_type == INITIAL && var_dclr->init != NULL) {
      type_error_at(var_dclr->source_name->start,
                    "conflicting file scope variable definitions for variable %.*s",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // check for conflicting linkage (internal vs external)
    bool entry_internal = (entry->attrs->storage == STATIC);
    bool dclr_internal = (var_dclr->storage == EXTERN) ? entry_internal
                                                       : (var_dclr->storage == STATIC);
    if (entry_internal != dclr_internal) {
      type_error_at(var_dclr->source_name->start,
                    "conflicting variable linkage for variable %.*s",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // By this point, types and linkage match; merge storage for explicit externs.
    entry->attrs->storage = merge_storage_class(entry->attrs->storage, var_dclr->storage);

    // Update init state if it improves. Ordering is NO_INIT < TENTATIVE < INITIAL.

    if (init_type > entry->attrs->init.init_type) {
      // upgrade init type
      entry->attrs->init.init_type = init_type;
      entry->attrs->is_defined = (init_type == INITIAL);
      entry->attrs->init.init_list = init_list;
    }
  } else {
    // new declaration, add to symbol table
    struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
    attrs->attr_type = STATIC_ATTR;
    attrs->is_defined = (init_type == INITIAL);
    attrs->storage = var_dclr->storage;
    attrs->init.init_type = init_type;
    attrs->init.init_list = init_list;
    attrs->cleanup_handler = NULL;

    symbol_table_insert(global_symbol_table, var_dclr->name, var_dclr->type, attrs);
  }

  return true;
}

// works for unions as well
bool validate_struct_definition(struct Slice* struct_name, struct MemberDclr* first_member){
  // ensure struct has not been defined before
  struct TypeEntry* entry = type_table_get(global_type_table, struct_name);
  if (entry != NULL){
    type_error_at(struct_name->start,
                  "redefinition of struct/union %.*s",
                  (int)struct_name->len, struct_name->start);
    return false;
  }

  // ensure no duplicate member names
  struct MemberDclr* member_cur = first_member;
  while (member_cur != NULL){
    struct MemberDclr* member_check = member_cur->next;

    if (!is_valid_type_specifier(member_cur->type)){
      type_error_at(member_cur->name->start,
                    "incomplete type for member %.*s in struct %.*s",
                    (int)member_cur->name->len, member_cur->name->start,
                    (int)struct_name->len, struct_name->start);
      return false;
    }

    while (member_check != NULL){
      if (compare_slice_to_slice(member_cur->name, member_check->name)){
        type_error_at(member_check->name->start,
                      "duplicate member name %.*s in struct %.*s",
                      (int)member_check->name->len, member_check->name->start,
                      (int)struct_name->len, struct_name->start);
        return false;
      }
      member_check = member_check->next;
    }
    member_cur = member_cur->next;
  }

  return true;
}

// Type-check a struct declaration and register its members.
bool typecheck_struct(struct StructDclr* struct_dclr){
  if (struct_dclr->members == NULL){
    // forward declaration, nothing to typecheck
    return true;
  }

  if (!validate_struct_definition(struct_dclr->name, struct_dclr->members)){
    return false;
  }

  struct MemberEntry* member_entries = NULL;
  struct MemberEntry* member_entries_tail = NULL;
  size_t offset = 0;
  size_t alignment = 1;

  for (struct MemberDclr* member_cur = struct_dclr->members; member_cur != NULL; member_cur = member_cur->next){
    size_t member_alignment = get_type_alignment(member_cur->type);
    if (member_alignment == -1){
      type_error_at(member_cur->name->start,
                    "incomplete type for member %.*s in struct %.*s",
                    (int)member_cur->name->len, member_cur->name->start,
                    (int)struct_dclr->name->len, struct_dclr->name->start);
      return false;
    }

    // align current offset to member size
    if (offset % member_alignment != 0){
      offset += member_alignment - (offset % member_alignment);
    }

    struct MemberEntry* member_entry = arena_alloc(sizeof(struct MemberEntry));
    member_entry->key = member_cur->name;
    member_entry->type = member_cur->type;
    member_entry->offset = offset;
    member_entry->next = NULL;
    if (member_entries == NULL){
      member_entries = member_entry;
      member_entries_tail = member_entry;
    } else {
      member_entries_tail->next = member_entry;
      member_entries_tail = member_entry;
    }

    offset += get_type_size(member_cur->type);

    // alignment of struct is max of member alignments
    if (member_alignment > alignment){
      alignment = member_alignment;
    }
  }

  // round offset to struct alignment
  if (offset % alignment != 0){
    offset += alignment - (offset % alignment);
  }

  struct StructEntry* struct_entry = arena_alloc(sizeof(struct StructEntry));
  struct_entry->key = struct_dclr->name;
  struct_entry->alignment = alignment;
  struct_entry->size = offset;
  struct_entry->members = member_entries;

  union TypeEntryVariant entry_data;
  entry_data.struct_entry = struct_entry;

  type_table_insert(global_type_table, struct_dclr->name, STRUCT_ENTRY, entry_data);

  return true;
}

// Type-check a union declaration and register its members.
bool typecheck_union(struct UnionDclr* union_dclr){
  if (union_dclr->members == NULL){
    // forward declaration, nothing to typecheck
    return true;
  }

  if (!validate_struct_definition(union_dclr->name, union_dclr->members)){
    return false;
  }

  struct MemberEntry* member_entries = NULL;
  struct MemberEntry* member_entries_tail = NULL;
  size_t size = 0;
  size_t alignment = 1;

  for (struct MemberDclr* member_cur = union_dclr->members; member_cur != NULL; member_cur = member_cur->next){
    size_t member_alignment = get_type_alignment(member_cur->type);
    if (member_alignment == -1){
      type_error_at(member_cur->name->start,
                    "incomplete type for member %.*s in struct %.*s",
                    (int)member_cur->name->len, member_cur->name->start,
                    (int)union_dclr->name->len, union_dclr->name->start);
      return false;
    }

    struct MemberEntry* member_entry = arena_alloc(sizeof(struct MemberEntry));
    member_entry->key = member_cur->name;
    member_entry->type = member_cur->type;
    member_entry->offset = 0; // all members at offset 0 in union
    member_entry->next = NULL;
    if (member_entries == NULL){
      member_entries = member_entry;
      member_entries_tail = member_entry;
    } else {
      member_entries_tail->next = member_entry;
      member_entries_tail = member_entry;
    }

    // union size is max of member sizes
    size_t member_size = get_type_size(member_cur->type);
    if (member_size > size){
      size = member_size;
    }

    // alignment of union is max of member alignments
    if (member_alignment > alignment){
      alignment = member_alignment;
    }
  }

  // round size to union alignment
  if (size % alignment != 0){
    size += alignment - (size % alignment);
  }

  struct StructEntry* union_entry = arena_alloc(sizeof(struct StructEntry));
  union_entry->key = union_dclr->name;
  union_entry->alignment = alignment;
  union_entry->size = size;
  union_entry->members = member_entries;
  union TypeEntryVariant entry_data;
  entry_data.union_entry = union_entry;

  type_table_insert(global_type_table, union_dclr->name, UNION_ENTRY, entry_data);

  return true;
}

// Type-check an enum declaration and register its enumerators.
bool typecheck_enum(struct EnumDclr* enum_dclr){
  if (enum_dclr->members == NULL){
    // no forward declarations for enums
    type_error_at(NULL, "enum forward declarations are not supported");
    return false;
  }

  // ensure enum has not been defined before
  struct TypeEntry* entry = type_table_get(global_type_table, enum_dclr->name);
  if (entry != NULL){
    type_error_at(enum_dclr->name->start,
                  "redefinition of enum %.*s",
                  (int)enum_dclr->name->len, enum_dclr->name->start);
    return false;
  }

  // An enum entry only records that the tag is defined; it has no layout.
  union TypeEntryVariant entry_data;
  memset(&entry_data, 0, sizeof(entry_data));
  type_table_insert(global_type_table, enum_dclr->name, ENUM_ENTRY, entry_data);

  return true;
}

// Apply array-to-pointer decay to function parameter types.
static void decay_param_array_types(struct FunctionDclr* func_dclr) {
  if (func_dclr == NULL || func_dclr->type == NULL ||
      func_dclr->type->type != FUN_TYPE) {
    return;
  }
  struct ParamList* param_cur = func_dclr->params;
  struct ParamTypeList* type_cur = func_dclr->type->type_data.fun_type.param_types;
  for (; param_cur != NULL && type_cur != NULL;
       param_cur = param_cur->next, type_cur = type_cur->next) {
    if (param_cur->param.type != NULL &&
        param_cur->param.type->type == ARRAY_TYPE) {
      struct Type* array_type = param_cur->param.type;
      struct Type* pointer_type = alloc_type(POINTER_TYPE);
      pointer_type->type_data.pointer_type.referenced_type =
          array_type->type_data.array_type.element_type;
      param_cur->param.type = pointer_type;
      type_cur->type = pointer_type;
      // Keep the parameter symbol type in sync with the decayed pointer type.
      if (param_cur->param.name != NULL) {
        struct SymbolEntry* entry =
            symbol_table_get(global_symbol_table, param_cur->param.name);
        if (entry != NULL) {
          entry->type = pointer_type;
        }
      }
    }
  }
}

// Typecheck a function declaration or definition.
// Returns true on success; false on any type error.
bool typecheck_func(struct FunctionDclr* func_dclr) {
  // Parameters share the same symbol table as the body in this pass.
  // typecheck them before decaying array types, so that incomplete array
  if (!typecheck_params(func_dclr)) {
    return false;
  }

  decay_param_array_types(func_dclr);
  // A function declarator has FUN_TYPE itself; inspect its return type for
  // the forbidden array result, including on redeclarations.
  if (func_dclr->type->type == FUN_TYPE &&
      func_dclr->type->type_data.fun_type.return_type->type == ARRAY_TYPE) {
    type_error_at(func_dclr->name->start,
                  "function %.*s cannot have array return type",
                  (int)func_dclr->name->len, func_dclr->name->start);
    return false;
  }

  // C11 6.9.1p3 and 6.7.6.3p4: a definition needs a void or complete return
  // type and complete parameter types (after array decay). Declarations alone
  // may name incomplete struct/union types.
  if (func_dclr->body != NULL && func_dclr->type->type == FUN_TYPE) {
    struct Type* ret_type = func_dclr->type->type_data.fun_type.return_type;
    if (ret_type->type != VOID_TYPE && !is_complete_type(ret_type)) {
      type_error_at(func_dclr->name->start,
                    "function %.*s is defined with an incomplete return type",
                    (int)func_dclr->name->len, func_dclr->name->start);
      return false;
    }
    for (struct ParamList* param = func_dclr->params; param != NULL; param = param->next) {
      if (!is_complete_type(param->param.type)) {
        type_error_at(param->param.source_name->start,
                      "parameter %.*s of function %.*s has incomplete type",
                      (int)param->param.source_name->len, param->param.source_name->start,
                      (int)func_dclr->name->len, func_dclr->name->start);
        return false;
      }
    }
  }

  struct SymbolEntry* entry = symbol_table_get(global_symbol_table, func_dclr->name);

  if (entry == NULL) {
    // First declaration/definition of this function.
    struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
    attrs->attr_type = FUN_ATTR;
    attrs->is_defined = (func_dclr->body != NULL);
    attrs->storage = func_dclr->storage;
    attrs->cleanup_handler = NULL;
    symbol_table_insert(global_symbol_table, func_dclr->name, func_dclr->type, attrs);
  } else {
    // ensure the existing entry is a function
    if (entry->type->type != FUN_TYPE) {
      type_error_at(func_dclr->name->start,
                    "variable %.*s redeclared as function",
                    (int)func_dclr->name->len, func_dclr->name->start);
      return false;
    }

    // ensure both declarations have the same type
    if (!compare_types(entry->type, func_dclr->type)) {
      type_error_at(func_dclr->name->start,
                    "conflicting declarations for function %.*s",
                    (int)func_dclr->name->len, func_dclr->name->start);
      return false;
    }

    // check for duplicate definitions
    if (entry->attrs->is_defined && func_dclr->body != NULL) {
      type_error_at(func_dclr->name->start,
                    "multiple definitions for function %.*s",
                    (int)func_dclr->name->len, func_dclr->name->start);
      return false;
    }

    // check for conflicting linkage
    // extern matches previous linkage, cannot cause conflict
    enum StorageClass effective_storage = func_dclr->storage;
    if (effective_storage == NONE && entry->attrs->storage != NONE) {
      // Block/file-scope declarations without storage inherit visible linkage.
      effective_storage = entry->attrs->storage;
    }
    if (entry->attrs->storage != effective_storage &&
       (effective_storage != EXTERN) &&
       (entry->attrs->storage != EXTERN)) {
      type_error_at(func_dclr->name->start,
                    "conflicting function linkage for function %.*s",
                    (int)func_dclr->name->len, func_dclr->name->start);
      return false;
    }

    // update definition status
    if (func_dclr->body != NULL) {
      entry->attrs->is_defined = true;
    }

    entry->attrs->storage = merge_storage_class(entry->attrs->storage, effective_storage);
  }

  if (func_dclr->body != NULL) {
    // typecheck function body
    if (!typecheck_block(func_dclr->body)) {
      return false;
    }
  }

  return true;
}

// The innermost switch whose body is being type checked. Case and default
// labels are collected here; the list is newest first, which is the order TAC
// emits the case comparisons in.
struct SwitchContext {
  struct SwitchStmt* stmt;
  struct Type* case_type; // the controlling expression's promoted type
  struct CaseList* cases;
};
static struct SwitchContext* current_switch = NULL;

// Type check a case label: its expression must be an integer constant
// expression (C11 6.8.4.2p3); its value is converted to the switch's promoted
// controlling type, must not repeat an earlier case, and names the case label.
static bool typecheck_case(struct Statement* stmt) {
  struct CaseStmt* case_stmt = &stmt->statement.case_stmt;
  if (current_switch == NULL) {
    type_error_at(stmt->loc, "case label outside switch");
    return false;
  }
  if (!typecheck_convert_expr(&case_stmt->expr)) {
    return false;
  }
  uint64_t value;
  if (!is_arithmetic_type(case_stmt->expr->value_type) || !eval_const(case_stmt->expr, &value)) {
    type_error_at(stmt->loc, "case label is not an integer constant expression");
    return false;
  }
  if (!const_normalize(value, current_switch->case_type, &value)) {
    type_error_at(stmt->loc, "cannot convert case label to the switch's type");
    return false;
  }
  // Int-sized switches store the 32-bit pattern sign-extended (unsigned values
  // are reinterpreted in the switch's type when lowered); long switches keep
  // the full value so distinct 64-bit cases stay distinct.
  size_t case_bits = get_type_size(current_switch->case_type) * 8;
  int64_t case_value = case_bits <= 32 ? (int64_t)(int32_t)(uint32_t)value : (int64_t)value;
  for (struct CaseList* it = current_switch->cases; it != NULL; it = it->next) {
    if (it->case_label.type == INT_CASE && it->case_label.data == case_value) {
      type_error_at(stmt->loc, "duplicate case value %lld in switch", (long long)case_value);
      return false;
    }
  }
  struct CaseList* entry = arena_alloc(sizeof(struct CaseList));
  entry->case_label.type = INT_CASE;
  entry->case_label.data = case_value;
  entry->next = current_switch->cases;
  current_switch->cases = entry;
  case_stmt->label = make_case_label(current_switch->stmt->label, case_value);
  return true;
}

// Type check a controlling expression of an if, while, do-while, or for
// statement; it must have scalar type (C11 6.8.4.1p1, 6.8.5p2). `statement`
// names the construct in the error message.
static bool typecheck_condition(struct Expr** condition, const char* statement) {
  if (!typecheck_convert_expr(condition)) {
    return false;
  }
  if (!is_scalar_type((*condition)->value_type)) {
    type_error_at((*condition)->loc, "%s condition must have scalar type", statement);
    return false;
  }
  return true;
}

// Typecheck and register each function parameter.
// Returns true on success; false on any type error.
// Report `problem` for one parameter of func_dclr: by name at the name, or,
// for a parameter without one, by its 1-based position at the function's name.
static void param_type_error(struct FunctionDclr* func_dclr, struct ParamList* param,
                             int position, const char* problem) {
  if (param->param.source_name != NULL) {
    type_error_at(param->param.source_name->start, "%s function parameter %.*s",
                  problem, (int)param->param.source_name->len,
                  param->param.source_name->start);
  } else {
    type_error_at(func_dclr->name->start, "%s parameter %d of function %.*s",
                  problem, position, (int)func_dclr->name->len, func_dclr->name->start);
  }
}

bool typecheck_params(struct FunctionDclr* func_dclr) {
  int position = 1;
  for (struct ParamList* cur = func_dclr->params; cur != NULL;
       cur = cur->next, position++) {
    // ensure each parameter has no initializer
    if (cur->param.init != NULL) {
      type_error_at(cur->param.source_name->start,
                    "function parameter %.*s should not have an initializer",
                    (int)cur->param.source_name->len, cur->param.source_name->start);
      return false;
    }

    if (!is_valid_type_specifier(cur->param.type)) {
      param_type_error(func_dclr, cur, position, "invalid type specifier for");
      return false;
    }

    // `(void)` alone is parsed as an empty list, so any void-typed parameter
    // here names an object of type void.
    if (cur->param.type->type == VOID_TYPE) {
      if (cur->param.source_name != NULL) {
        type_error_at(cur->param.source_name->start,
                      "function parameter %.*s cannot have type void",
                      (int)cur->param.source_name->len, cur->param.source_name->start);
      } else {
        type_error_at(func_dclr->name->start,
                      "parameter %d of function %.*s cannot have type void: "
                      "'void' is a whole parameter list only when it stands alone",
                      position, (int)func_dclr->name->len, func_dclr->name->start);
      }
      return false;
    }

    // A parameter without a name declares no object: identifier resolution
    // has made sure this is not a definition, so no body can refer to it.
    if (cur->param.name == NULL) {
      continue;
    }

    // Add parameters as locals so body expressions can reference them.
    struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
    attrs->attr_type = LOCAL_ATTR;
    attrs->is_defined = true;
    attrs->storage = NONE; // parameters have no storage class
    attrs->cleanup_handler = NULL;
    symbol_table_insert(global_symbol_table, cur->param.name, cur->param.type, attrs);
  }
  return true;
}

// Typecheck each item in a block.
// Returns true on success; false on any type error.
bool typecheck_block(struct Block* block) {
  struct Block* cur = block;
  while (cur != NULL) {
    switch (cur->item->type) {
      case DCLR_ITEM:
        // typecheck local declaration
        if (!typecheck_local_dclr(cur->item->item.dclr)) {
          return false;
        }
        break;
      case STMT_ITEM:
        // typecheck statement
        if (!typecheck_stmt(cur->item->item.stmt)) {
          return false;
        }
        break;
      default:
        type_error_at(NULL, "unknown block item type in typecheck_block");
        return false; // Unknown block item type
    }
    cur = cur->next;
  }
  return true;
}

// Typecheck a statement subtree.
// Returns true on success; false on any type error.
bool typecheck_stmt(struct Statement* stmt) {
  switch (stmt->type) {
    // Placeholder implementation
    case RETURN_STMT: {
      if (stmt->statement.ret_stmt.expr != NULL && !typecheck_convert_expr(&stmt->statement.ret_stmt.expr)) {
        return false;
      }

      // Ensure the return value can be converted to the function's return type.
      struct SymbolEntry* entry = symbol_table_get(global_symbol_table, stmt->statement.ret_stmt.func);
      if (entry == NULL) {
        type_error_at(stmt->loc, "unknown function in return statement");
        return false;
      }
      struct Type* func_type = entry->type;
      struct Type* ret_type = func_type->type_data.fun_type.return_type;

      if (stmt->statement.ret_stmt.expr != NULL && !convert_by_assignment(&stmt->statement.ret_stmt.expr, ret_type)) {
        type_error_at(stmt->loc, "incompatible return type in return statement");
        return false;
      }

      if (ret_type->type == VOID_TYPE && stmt->statement.ret_stmt.expr != NULL) {
        type_error_at(stmt->loc, "void function cannot return a value");
        return false;
      }

      if (ret_type->type != VOID_TYPE && stmt->statement.ret_stmt.expr == NULL) {
        type_error_at(stmt->loc, "non-void function must return a value");
        return false;
      }

      break;
    }
    case EXPR_STMT: {
      if (!typecheck_convert_expr(&stmt->statement.expr_stmt.expr)) {
        return false;
      }
      break;
    }
    case IF_STMT: {
      if (!typecheck_condition(&stmt->statement.if_stmt.condition, "if")) {
        return false;
      }

      if (!typecheck_stmt(stmt->statement.if_stmt.if_stmt)) {
        return false;
      }
      if (stmt->statement.if_stmt.else_stmt != NULL) {
        if (!typecheck_stmt(stmt->statement.if_stmt.else_stmt)) {
          return false;
        }
      }
      break;
    }
    case GOTO_STMT: {
      // nothing to typecheck
      break;
    }
    case LABELED_STMT: {
      if (!typecheck_stmt(stmt->statement.labeled_stmt.stmt)) {
        return false;
      }
      break;
    }
    case WHILE_STMT: {
      if (!typecheck_condition(&stmt->statement.while_stmt.condition, "while")) {
        return false;
      }

      if (!typecheck_stmt(stmt->statement.while_stmt.statement)) {
        return false;
      }
      break;
    }
    case DO_WHILE_STMT: {
      if (!typecheck_stmt(stmt->statement.do_while_stmt.statement)) {
        return false;
      }
      if (!typecheck_condition(&stmt->statement.do_while_stmt.condition, "do-while")) {
        return false;
      }

      break;
    }
    case FOR_STMT: {
      // Each part is optional, but any present expressions must be typed.
      if (!typecheck_for_init(stmt->statement.for_stmt.init)) {
        return false;
      }
      if (stmt->statement.for_stmt.condition != NULL) {
        if (!typecheck_condition(&stmt->statement.for_stmt.condition, "for")) {
          return false;
        }
      }
      if (stmt->statement.for_stmt.end != NULL) {
        if (!typecheck_convert_expr(&stmt->statement.for_stmt.end)) {
          return false;
        }
      }
      if (!typecheck_stmt(stmt->statement.for_stmt.statement)) {
        return false;
      }
      break;
    }
    case SWITCH_STMT: {
      struct SwitchStmt* switch_stmt = &stmt->statement.switch_stmt;
      if (!typecheck_convert_expr(&switch_stmt->condition)) {
        return false;
      }

      if (!is_arithmetic_type(switch_stmt->condition->value_type)) {
        type_error_at(switch_stmt->condition->loc,
                      "switch condition must have arithmetic type");
        return false;
      }

      // Cases in the body (including inside statement expressions) attach to
      // this switch until it ends.
      struct SwitchContext context = {
        switch_stmt, promote_integer_type(switch_stmt->condition->value_type), NULL,
      };
      struct SwitchContext* enclosing = current_switch;
      current_switch = &context;
      bool body_ok = typecheck_stmt(switch_stmt->statement);
      current_switch = enclosing;
      if (!body_ok) {
        return false;
      }
      switch_stmt->cases = context.cases;
      break;
    }
    case CASE_STMT: {
      if (!typecheck_case(stmt)) {
        return false;
      }
      if (!typecheck_stmt(stmt->statement.case_stmt.statement)) {
        return false;
      }
      break;
    }
    case DEFAULT_STMT: {
      if (current_switch == NULL) {
        type_error_at(stmt->loc, "default label outside switch");
        return false;
      }
      for (struct CaseList* it = current_switch->cases; it != NULL; it = it->next) {
        if (it->case_label.type == DEFAULT_CASE) {
          type_error_at(stmt->loc, "duplicate default label in switch");
          return false;
        }
      }
      struct CaseList* entry = arena_alloc(sizeof(struct CaseList));
      entry->case_label.type = DEFAULT_CASE;
      entry->case_label.data = 0;
      entry->next = current_switch->cases;
      current_switch->cases = entry;
      if (!typecheck_stmt(stmt->statement.default_stmt.statement)) {
        return false;
      }
      break;
    }
    case BREAK_STMT: {
      // nothing to typecheck
      break;
    }
    case CONTINUE_STMT: {
      // nothing to typecheck
      break;
    }
    case COMPOUND_STMT: {
      if (!typecheck_block(stmt->statement.compound_stmt.block)) {
        return false;
      }
      break;
    }
    case NULL_STMT: {
      // nothing to typecheck
      break;
    }

    default: {
      type_error_at(stmt->loc, "unknown statement type in typecheck_stmt");
      return false; // Unknown statement type
    }
  }

  return true;
}

// Typecheck the initializer portion of a for statement.
// Returns true on success; false on any type error.
// For-init may be a declaration or expression.
bool typecheck_for_init(struct ForInit* init_) {
  switch (init_->type) {
    case DCLR_INIT:
      for (struct VarDclrList* var = init_->init.dclr_init; var != NULL; var = var->next) {
        if (var->dclr.storage != NONE) {
          type_error_at(var->dclr.source_name->start,
                        "storage class not allowed in for-loop initializer for variable %.*s",
                        (int)var->dclr.source_name->len,
                        var->dclr.source_name->start);
          return false;
        }
        if (!typecheck_local_var(&var->dclr)) return false;
      }
      return true;
    case EXPR_INIT:
      if (init_->init.expr_init != NULL) {
        return typecheck_convert_expr(&init_->init.expr_init);
      } else {
        return true; // Nothing to typecheck
      }
    default:
      type_error_at(NULL, "unknown for init type in typecheck_for_init");
      return false; // Unknown for init type
  }
}

// Typecheck a local declaration (variable or function).
// Returns true on success; false on any type error.
bool typecheck_local_dclr(struct Declaration* dclr) {
  switch (dclr->type) {
    case VAR_DCLR:
      return typecheck_local_var(&dclr->dclr.var_dclr);
    case FUN_DCLR:
      return typecheck_func(&dclr->dclr.fun_dclr);
    case STRUCT_DCLR:
      return typecheck_struct(&dclr->dclr.struct_dclr);
    case UNION_DCLR:
      return typecheck_union(&dclr->dclr.union_dclr);
    case ENUM_DCLR:
      return typecheck_enum(&dclr->dclr.enum_dclr);
    default:
      type_error_at(NULL, "unknown declaration type in typecheck_local_dclr");
      return false; // Unknown declaration type
  }
}

// Typecheck a local variable declaration/definition.
// Returns true on success; false on any type error.
bool typecheck_local_var(struct VariableDclr* var_dclr) {
  if (!is_complete_type(var_dclr->type)) {
    type_error_at(var_dclr->source_name->start,
                  "incomplete type for variable %.*s",
                  (int)var_dclr->source_name->len, var_dclr->source_name->start);
    return false;
  }
  if (!is_valid_type_specifier(var_dclr->type)) {
    type_error_at(var_dclr->source_name->start,
                  "invalid type for variable %.*s",
                  (int)var_dclr->source_name->len, var_dclr->source_name->start);
    return false;
  }

  if (var_dclr->storage == EXTERN) {
    // Local extern declarations just validate and/or introduce a global symbol.
    if (var_dclr->init != NULL) {
      type_error_at(var_dclr->init->loc,
                    "initializer on local extern variable declaration for variable %.*s",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    struct SymbolEntry* entry = symbol_table_get(global_symbol_table, var_dclr->name);
    if (entry == NULL) {
      // New extern declaration shares the global table but has no definition.
      struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
      attrs->attr_type = STATIC_ATTR;
      attrs->is_defined = false;
      attrs->storage = EXTERN;
      attrs->init.init_type = NO_INIT;
      attrs->init.init_list = NULL;
      attrs->cleanup_handler = NULL;
      symbol_table_insert(global_symbol_table, var_dclr->name, var_dclr->type, attrs);
    } else {
      // ensure the existing entry is not a function
      if (entry->type->type == FUN_TYPE) {
        type_error_at(var_dclr->source_name->start,
                      "function %.*s redeclared as variable",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
        return false;
      }

      // ensure both declarations have the same type
      if (!compare_types(entry->type, var_dclr->type)) {
        type_error_at(var_dclr->source_name->start,
                      "conflicting declarations for variable %.*s",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
        return false;
      }

      entry->attrs->storage = merge_storage_class(entry->attrs->storage, EXTERN);
    }

    return true;
  } else if (var_dclr->storage == STATIC) {
    struct InitList* init_list = NULL;
    // Local static behaves like a file-scope object with local visibility.
    if (var_dclr->init != NULL) {
      if ((init_list = is_init_const(var_dclr->type, var_dclr->init)) == NULL) {
        // For simplicity, we only allow literal initializers for global variables
        if (!typecheck_had_error) {
          type_error_at(var_dclr->init->loc,
                        "non-constant initializer for global variable %.*s",
                        (int)var_dclr->source_name->len, var_dclr->source_name->start);
        }
        return false;
      }
      if (var_dclr->type->type == POINTER_TYPE) {
        struct Expr* init_expr = var_dclr->init->init.single_init;
        if (!is_null_pointer_constant(init_expr) && init_expr->type != STRING) {
          type_error_at(var_dclr->init->loc,
                        "invalid pointer initializer for static local variable %.*s",
                        (int)var_dclr->source_name->len, var_dclr->source_name->start);
          return false;
        }
      }
      if (!typecheck_init(var_dclr->init, var_dclr->type)) {
        return false;
      }
    }

    struct SymbolEntry* entry = symbol_table_get(global_symbol_table, var_dclr->name);
    if (entry == NULL) {
      struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
      attrs->attr_type = STATIC_ATTR;
      attrs->is_defined = (var_dclr->init != NULL);
      attrs->storage = STATIC;
      attrs->init.init_type = (var_dclr->init != NULL) ? INITIAL : TENTATIVE;
      attrs->init.init_list = init_list;
      attrs->cleanup_handler = NULL;
      symbol_table_insert(global_symbol_table, var_dclr->name, var_dclr->type, attrs);
    } else {
      // ensure the existing entry is not a function
      if (entry->type->type == FUN_TYPE) {
        type_error_at(var_dclr->source_name->start,
                      "function %.*s redeclared as variable",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
        return false;
      }

      // ensure both declarations have the same type
      if (!compare_types(entry->type, var_dclr->type)) {
        type_error_at(var_dclr->source_name->start,
                      "conflicting declarations for variable %.*s",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
        return false;
      }

      // check for duplicate definitions
      if (entry->attrs->is_defined && var_dclr->init != NULL) {
        type_error_at(var_dclr->source_name->start,
                      "conflicting local static variable definitions for variable %.*s",
                      (int)var_dclr->source_name->len, var_dclr->source_name->start);
        return false;
      }

      // update definition status
      if (var_dclr->init != NULL) {
        entry->attrs->is_defined = true;
        entry->attrs->init.init_type = INITIAL;
        entry->attrs->init.init_list = init_list;
      }
    }

    return true;
  } else {
    // Regular local variable must be unique within the current function scope.
    struct SymbolEntry* entry = symbol_table_get(global_symbol_table, var_dclr->name);
    if (entry != NULL) {
      type_error_at(var_dclr->source_name->start,
                    "duplicate local variable declaration for variable %.*s",
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // add to symbol table
    struct IdentAttr* attrs = arena_alloc(sizeof(struct IdentAttr));
    attrs->attr_type = LOCAL_ATTR;
    attrs->is_defined = true;
    attrs->storage = NONE; // local variables have no storage class
    attrs->cleanup_handler = var_dclr->attributes.cleanup_func;
    symbol_table_insert(global_symbol_table, var_dclr->name, var_dclr->type, attrs);

    if (var_dclr->init != NULL) {
      // Allow self-references in initializers (e.g., int a = a = 5).
      if (!typecheck_init(var_dclr->init, var_dclr->type)) {
        return false;
      }
    }
  }

  if (var_dclr->attributes.cleanup_func != NULL) {
    // look up the cleanup function in the symbol table
    struct SymbolEntry* cleanup_entry = symbol_table_get(global_symbol_table, var_dclr->attributes.cleanup_func);
    if (cleanup_entry == NULL) {
      type_error_at(var_dclr->attributes.cleanup_func->start,
                    "unknown cleanup function %.*s for static local variable %.*s",
                    (int)var_dclr->attributes.cleanup_func->len, var_dclr->attributes.cleanup_func->start,
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }

    // ensure the cleanup function has the correct type: void func(type*)
    struct Type* cleanup_type = cleanup_entry->type;
    if (cleanup_type->type != FUN_TYPE ||
        cleanup_type->type_data.fun_type.return_type->type != VOID_TYPE ||
        cleanup_type->type_data.fun_type.param_types == NULL ||
        cleanup_type->type_data.fun_type.param_types->next != NULL) {
      type_error_at(var_dclr->attributes.cleanup_func->start,
                    "cleanup function %.*s must have type void func(type*)",
                    (int)var_dclr->attributes.cleanup_func->len, var_dclr->attributes.cleanup_func->start);
      return false;
    }

    // check parameter type
    struct Type* param_type = cleanup_type->type_data.fun_type.param_types->type;
    if (param_type->type != POINTER_TYPE ||
        !compare_types(param_type->type_data.pointer_type.referenced_type, var_dclr->type)) {
      type_error_at(var_dclr->attributes.cleanup_func->start,
                    "cleanup function %.*s must have type void func(type*) where type matches variable %.*s",
                    (int)var_dclr->attributes.cleanup_func->len, var_dclr->attributes.cleanup_func->start,
                    (int)var_dclr->source_name->len, var_dclr->source_name->start);
      return false;
    }
  }

  return true;
}

// Allocate a type node referring to the pointed-to type.
struct Type* make_pointer_type(struct Type* type) {
  struct Type* ptr_type = alloc_type(POINTER_TYPE);
  ptr_type->type_data.pointer_type.referenced_type = type;
  return ptr_type;
}

// Typecheck an expression and apply conversion rules.
// Returns true on success; false on any type error.
bool typecheck_convert_expr(struct Expr** expr) {
  if (!typecheck_expr(*expr)) {
    return false;
  }
  if ((*expr)->value_type->type == ARRAY_TYPE) {
    struct Expr* addr_expr = arena_alloc(sizeof(struct Expr));
    addr_expr->type = ADDR_OF;
    addr_expr->loc = (*expr)->loc;
    addr_expr->expr.addr_of_expr.expr = *expr;
    addr_expr->value_type = make_pointer_type((*expr)->value_type->type_data.array_type.element_type);
    *expr = addr_expr;
  }
  if ((*expr)->value_type->type == FUN_TYPE) {
    // Function designators decay to pointers in expression contexts.
    struct Expr* addr_expr = arena_alloc(sizeof(struct Expr));
    addr_expr->type = ADDR_OF;
    addr_expr->loc = (*expr)->loc;
    addr_expr->expr.addr_of_expr.expr = *expr;
    addr_expr->value_type = make_pointer_type((*expr)->value_type);
    *expr = addr_expr;
  }
  if ((*expr)->value_type->type == STRUCT_TYPE ||
      (*expr)->value_type->type == UNION_TYPE) {
    // Struct/union values must be complete
    struct TypeEntry* entry = type_table_get(global_type_table,
                                              (*expr)->value_type->type_data.struct_type.name);
    if (entry == NULL) {
      type_error_at((*expr)->loc,
                    "incomplete type for struct/union %.*s",
                    (int)(*expr)->value_type->type_data.struct_type.name->len,
                    (*expr)->value_type->type_data.struct_type.name->start);
      return false;
    }
  }
  return true;
}

// Typecheck an array initializer and pad omitted elements with typed zeros.
bool typecheck_array_init(struct Initializer* init, struct Type* type) {
  struct InitializerList* cur_init = init->init.compound_init;
  struct InitializerList* prev_init = NULL;
  struct Type* element_type = type->type_data.array_type.element_type;
  size_t expected_elements = type->type_data.array_type.size;

  size_t count = 0;
  while (cur_init != NULL) {
    if (!typecheck_init(cur_init->init, element_type)) {
      return false;
    }
    count++;
    prev_init = cur_init;
    cur_init = cur_init->next;
  }

  if (count > expected_elements) {
    type_error_at(init->loc, "too many initializers, got %zu, expected %zu", count, expected_elements);
    return false;
  }

  while (count < expected_elements) {
    // pad with zero initializers
    struct Initializer* zero_init = make_zero_initializer(element_type);
    struct InitializerList* new_init = arena_alloc(sizeof(struct InitializerList));
    new_init->init = zero_init;
    new_init->next = NULL;
    if (prev_init == NULL) {
      prev_init = new_init;
      init->init.compound_init = new_init;
    } else {
      prev_init->next = new_init;
      prev_init = new_init;
    }

    count++;
  }

  init->type = type;

  return true;
}

// Match struct initializers to members and zero-fill omitted members.
bool typecheck_struct_init(struct Initializer* init, struct Type* type) {
  struct InitializerList* cur_init = init->init.compound_init;
  struct InitializerList* prev_init = NULL;
  struct MemberEntry* member_entry = type_table_get(global_type_table, type->type_data.struct_type.name)->data.struct_entry->members;

  while (cur_init != NULL && member_entry != NULL) {
    if (!typecheck_init(cur_init->init, member_entry->type)) {
      return false;
    }
    prev_init = cur_init;
    cur_init = cur_init->next;
    member_entry = member_entry->next;
  }

  if (cur_init != NULL) {
    type_error_at(init->loc, "too many initializers for struct %.*s", 
                  (int)type->type_data.struct_type.name->len,
                  type->type_data.struct_type.name->start);
    return false;
  }

  while (member_entry != NULL) {
    // pad with zero initializers
    struct Initializer* zero_init = make_zero_initializer(member_entry->type);
    struct InitializerList* new_init = arena_alloc(sizeof(struct InitializerList));
    new_init->init = zero_init;
    new_init->next = NULL;

    if (prev_init == NULL) {
      prev_init = new_init;
      init->init.compound_init = new_init;
    } else {
      prev_init->next = new_init;
      prev_init = new_init;
    }

    member_entry = member_entry->next;
  }

  init->type = type;

  return true;
}

// Typecheck a union initializer against its first member and reject extras.
bool typecheck_union_init(struct Initializer* init, struct Type* type) {
  struct InitializerList* cur_init = init->init.compound_init;

  if (cur_init == NULL) {
    type_error_at(init->loc, "union initializer requires at least one initializer");
    return false;
  }

  struct MemberEntry* member_entry = type_table_get(global_type_table, type->type_data.union_type.name)->data.union_entry->members;

  if (member_entry == NULL) {
    type_error_at(init->loc, "no matching member type found for union initializer");
    return false;
  }

  if (!typecheck_init(cur_init->init, member_entry->type)) {
    return false;
  }

  if (cur_init->next != NULL) {
    type_error_at(init->loc, "too many initializers for union %.*s", 
                  (int)type->type_data.union_type.name->len,
                  type->type_data.union_type.name->start);
    return false;
  }

  init->type = type;

  return true;
}

// Typecheck and convert an initializer expression.
// Returns true on success; false on any type error.
bool typecheck_init(struct Initializer* init, struct Type* type) {
  if (init == NULL) {
    return true; // Nothing to typecheck
  }

  switch (init->init_type) {
    case SINGLE_INIT: {
      if (type->type == ARRAY_TYPE && init->init.single_init->type == STRING) {
        // single string initializer for char array
        if (!is_char_type(type->type_data.array_type.element_type)) {
          type_error_at(init->loc, "string initializer requires char array type");
          return false;
        }
        init->init.single_init->value_type = type;
        if (init->init.single_init->expr.string_expr.string->len >
            type->type_data.array_type.size) {
          type_error_at(init->loc, "string initializer too long for array");
          return false;
        }
        init->type = type;
        return true;
      } else {
        // normal single initializer
        if (!typecheck_convert_expr(&init->init.single_init)) {
          return false;
        }

        if (!convert_by_assignment(&init->init.single_init, type)) {
          return false;
        }

        init->type = type;

        return true;
      }
    }
    case COMPOUND_INIT: {
      if (type->type == ARRAY_TYPE) {
        // array initializer
        return typecheck_array_init(init, type);
      } else if (type->type == STRUCT_TYPE) {
        // struct initializer
        return typecheck_struct_init(init, type);
      } else if (type->type == UNION_TYPE) {
        // union initializer
        return typecheck_union_init(init, type);
      }
      else {
        type_error_at(init->loc, "compound initializer requires array, struct, or union type");
        return false;
      }
    }
    default:
      type_error_at(NULL, "unknown initializer type in typecheck_init");
      return false; // Unknown initializer type
  }
}

// Build the zero initializer matching the requested object type.
struct Initializer* make_zero_initializer(struct Type* type) {
  struct Initializer* init = arena_alloc(sizeof(struct Initializer));
  init->loc = NULL;
  
  switch (type->type) {
    case CHAR_TYPE:
    case UCHAR_TYPE:
    case SCHAR_TYPE:
    case SHORT_TYPE:
    case USHORT_TYPE:
    case INT_TYPE:
    case UINT_TYPE:
    case POINTER_TYPE: {
      struct Expr* lit_expr = arena_alloc(sizeof(struct Expr));
      lit_expr->type = LIT;
      lit_expr->loc = NULL;
      lit_expr->expr.lit_expr.value.int_val = 0;
      lit_expr->value_type = type;
      lit_expr->expr.lit_expr.type = UINT_CONST;

      init->init_type = SINGLE_INIT;
      init->init.single_init = lit_expr;
      init->type = type;
      break;
    }
    case LONG_TYPE:
    case ULONG_TYPE: {
      struct Expr* lit_expr = arena_alloc(sizeof(struct Expr));
      lit_expr->type = LIT;
      lit_expr->loc = NULL;
      if (type->type == LONG_TYPE) {
        lit_expr->expr.lit_expr.value.long_val = 0;
        lit_expr->expr.lit_expr.type = LONG_CONST;
      } else {
        lit_expr->expr.lit_expr.value.ulong_val = 0;
        lit_expr->expr.lit_expr.type = ULONG_CONST;
      }
      lit_expr->value_type = type;

      init->init_type = SINGLE_INIT;
      init->init.single_init = lit_expr;
      init->type = type;
      break;
    }
    case ARRAY_TYPE: {
      init->init_type = COMPOUND_INIT;
      init->init.compound_init = NULL;

      size_t size = type->type_data.array_type.size;
      struct Type* element_type = type->type_data.array_type.element_type;

      struct InitializerList* prev_init = NULL;
      for (size_t i = 0; i < size; i++) {
        struct Initializer* elem_init = make_zero_initializer(element_type);
        struct InitializerList* new_init = arena_alloc(sizeof(struct InitializerList));
        new_init->init = elem_init;
        new_init->next = NULL;

        if (prev_init == NULL) {
          init->init.compound_init = new_init;
        } else {
          prev_init->next = new_init;
        }
        prev_init = new_init;
      }

      init->type = type;
      break;
    }
    // TODO: verify these
    case STRUCT_TYPE: {
      init->init_type = COMPOUND_INIT;
      init->init.compound_init = NULL;

      struct TypeEntry* type_entry = type_table_get(global_type_table, type->type_data.struct_type.name);
      struct MemberEntry* member_entry = type_entry->data.struct_entry->members;

      struct InitializerList* prev_init = NULL;
      while (member_entry != NULL) {
        struct Initializer* member_init = make_zero_initializer(member_entry->type);
        struct InitializerList* new_init = arena_alloc(sizeof(struct InitializerList));
        new_init->init = member_init;
        new_init->next = NULL;

        if (prev_init == NULL) {
          init->init.compound_init = new_init;
        } else {
          prev_init->next = new_init;
        }
        prev_init = new_init;

        member_entry = member_entry->next;
      }

      init->type = type;
      break;
    }
    case UNION_TYPE: {
      init->init_type = COMPOUND_INIT;
      init->init.compound_init = NULL;
      break;
    }
    case ENUM_TYPE: {
      struct Expr* lit_expr = arena_alloc(sizeof(struct Expr));
      lit_expr->type = LIT;
      lit_expr->loc = NULL;
      lit_expr->expr.lit_expr.value.int_val = 0;
      lit_expr->value_type = type;
      lit_expr->expr.lit_expr.type = UINT_CONST;

      init->init_type = SINGLE_INIT;
      init->init.single_init = lit_expr;
      init->type = type;
      break;
    }
    default:
      // Unsupported type for zero initializer
      type_error_at(NULL, "unsupported type for zero initializer");
      break;
  }

  return init;
}

// Return whether an object of this type contains a const-qualified part.
// Pointer targets are not walked: `const int *` is a modifiable pointer.
static bool type_contains_const(struct Type* type) {
  if (type->is_const) {
    return true;
  }
  if (type->type == ARRAY_TYPE) {
    return type_contains_const(type->type_data.array_type.element_type);
  }
  if (type->type != STRUCT_TYPE && type->type != UNION_TYPE) {
    return false;
  }

  struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.struct_type.name);
  if (entry == NULL) {
    return false;
  }
  struct MemberEntry* member = type->type == STRUCT_TYPE
      ? entry->data.struct_entry->members
      : entry->data.union_entry->members;
  for (; member != NULL; member = member->next) {
    if (type_contains_const(member->type)) {
      return true;
    }
  }
  return false;
}

// Add volatile to a type. Qualifiers on an array apply to its element type.
static struct Type* qualify_volatile(struct Type* type) {
  if (type->type == ARRAY_TYPE) {
    struct Type* element = qualify_volatile(type->type_data.array_type.element_type);
    if (element == type->type_data.array_type.element_type) {
      return type;
    }
    struct Type* copy = alloc_type(ARRAY_TYPE);
    copy->type_data.array_type.size = type->type_data.array_type.size;
    copy->type_data.array_type.element_type = element;
    return copy;
  }
  if (type->is_volatile) {
    return type;
  }
  struct Type* copy = alloc_type(type->type);
  *copy = *type;
  copy->is_volatile = true;
  return copy;
}

// Add const to a type. Qualifiers on an array apply to its element type.
static struct Type* qualify_const(struct Type* type) {
  if (type->type == ARRAY_TYPE) {
    struct Type* element = qualify_const(type->type_data.array_type.element_type);
    if (element == type->type_data.array_type.element_type) {
      return type;
    }
    struct Type* copy = alloc_type(ARRAY_TYPE);
    copy->type_data.array_type.size = type->type_data.array_type.size;
    copy->type_data.array_type.element_type = element;
    return copy;
  }
  if (type->is_const) {
    return type;
  }
  struct Type* copy = alloc_type(type->type);
  *copy = *type;
  copy->is_const = true;
  return copy;
}

// Member access through a const or volatile aggregate qualifies the member type.
static struct Type* member_type_from_aggregate(struct Type* member, struct Type* aggregate) {
  struct Type* result = member;
  if (aggregate->is_const) {
    result = qualify_const(result);
  }
  if (aggregate->is_volatile) {
    result = qualify_volatile(result);
  }
  return result;
}

// Require a modifiable lvalue, including the const restriction.
static bool ensure_modifiable_lvalue(struct Expr* expr, const char* loc,
                                     const char* non_lvalue_message) {
  if (!is_assignable(expr)) {
    type_error_at(loc, "%s", non_lvalue_message);
    return false;
  }
  // C11 6.3.2.1p1: a modifiable lvalue cannot have incomplete type, which
  // rejects writes through void * (e.g. `*vp = f()`) and to incomplete structs.
  if (!is_complete_type(expr->value_type)) {
    type_error_at(loc, "cannot modify an object of incomplete type");
    return false;
  }
  if (type_contains_const(expr->value_type)) {
    type_error_at(loc, "cannot modify const-qualified object");
    return false;
  }
  return true;
}

// Return whether source may be assigned to a pointer target, including added const.
// Pointed-to types must match aside from top-level const, and const cannot be dropped.
// void* follows the same qualifier rule as other pointers.
static bool pointer_types_assignable(struct Type* target, struct Type* source) {
  struct Type* target_ref = target->type_data.pointer_type.referenced_type;
  struct Type* source_ref = source->type_data.pointer_type.referenced_type;
  bool target_void = target_ref->type == VOID_TYPE;
  bool source_void = source_ref->type == VOID_TYPE;
  if (!target_void && !source_void &&
      !compare_types_ignore_top_qualifiers(target_ref, source_ref)) {
    return false;
  }
  if (source_ref->is_const && !target_ref->is_const) {
    return false;
  }
  if (source_ref->is_volatile && !target_ref->is_volatile) {
    return false;
  }
  return true;
}

// Typecheck an expression subtree and set value_type.
// Returns true on success; false on any type error.
bool typecheck_expr(struct Expr* expr) {
  switch (expr->type) {
    case BINARY: {
      struct BinaryExpr* bin_expr = &expr->expr.bin_expr;
      if (!typecheck_convert_expr(&bin_expr->left)) {
        return false;
      }
      if (!typecheck_convert_expr(&bin_expr->right)) {
        return false;
      }

      struct Type* left_type = bin_expr->left->value_type;
      struct Type* right_type = bin_expr->right->value_type;

      if (is_compound_assign_op(bin_expr->op)) {
        if (!ensure_modifiable_lvalue(bin_expr->left, expr->loc,
                                      "cannot assign to non-lvalue")) {
          return false;
        }

        enum BinOp base_op = compound_assign_base_op(bin_expr->op);
        if ((base_op == ADD_OP || base_op == SUB_OP) && is_pointer_type(left_type)) {
          // Pointer arithmetic scales by the pointee size, so it must be complete
          // (C11 6.5.6p2); this also covers prefix ++/--, which lower to += / -=.
          if (!is_pointer_to_complete_type(left_type) || !is_arithmetic_type(right_type)) {
            type_error_at(expr->loc,
                          "compound pointer assignment requires a pointer to a complete "
                          "type and an integer operand");
            return false;
          }
          promote_pointer_offset(&bin_expr->right);
          expr->value_type = left_type;
          return true;
        }

        if (!is_arithmetic_type(left_type) || !is_arithmetic_type(right_type)) {
          type_error_at(expr->loc, "invalid types in compound assignment");
          return false;
        }

        if (base_op == BIT_SHL || base_op == BIT_SHR) {
          convert_expr_type(&bin_expr->right, left_type);
          expr->value_type = left_type;
          return true;
        }

        struct Type* op_type = get_common_type(left_type, right_type);
        if (op_type == NULL) {
          type_error_at(expr->loc, "incompatible types in compound assignment");
          return false;
        }
        convert_expr_type(&bin_expr->right, op_type);
        expr->value_type = left_type;
        return true;
      }

      if (bin_expr->op == BOOL_EQ || bin_expr->op == BOOL_NEQ) {
        struct Type* common_type = NULL;
        if (is_pointer_type(left_type) || is_pointer_type(right_type)) {
          common_type = get_common_pointer_type(bin_expr->left, bin_expr->right);
          if (common_type == NULL) {
            type_error_at(expr->loc, "incompatible pointer types in equality comparison");
            return false;
          }
        } else if (is_arithmetic_type(left_type) && is_arithmetic_type(right_type)) {
          common_type = get_common_type(left_type, right_type);
          if (common_type == NULL) {
            type_error_at(expr->loc, "incompatible types in equality comparison");
            return false;
          }
        } else {
          type_error_at(expr->loc, "invalid types in equality comparison");
          return false;
        }

        convert_expr_type(&bin_expr->left, common_type);
        convert_expr_type(&bin_expr->right, common_type);
        expr->value_type = alloc_type(INT_TYPE); // result type of equality comparison is int
        return true;
      } else if (bin_expr->op == BOOL_LE || bin_expr->op == BOOL_LEQ ||
                 bin_expr->op == BOOL_GE || bin_expr->op == BOOL_GEQ) {
        if (is_pointer_type(left_type) || is_pointer_type(right_type)) {
          if (!is_pointer_type(left_type) || !is_pointer_type(right_type)) {
            type_error_at(expr->loc, "invalid types in relational comparison");
            return false;
          }
          struct Type* common_type = get_common_pointer_type(bin_expr->left, bin_expr->right);
          if (common_type == NULL) {
            type_error_at(expr->loc, "incompatible pointer types in relational comparison");
            return false;
          }
          convert_expr_type(&bin_expr->left, common_type);
          convert_expr_type(&bin_expr->right, common_type);
          expr->value_type = &kIntType;
          return true;
        }
        if (!is_arithmetic_type(left_type) || !is_arithmetic_type(right_type)) {
          type_error_at(expr->loc, "invalid types in relational comparison");
          return false;
        }
        struct Type* common_type = get_common_type(left_type, right_type);
        if (common_type == NULL) {
          type_error_at(expr->loc, "incompatible types in relational comparison");
          return false;
        }
        convert_expr_type(&bin_expr->left, common_type);
        convert_expr_type(&bin_expr->right, common_type);
        expr->value_type = &kIntType;
        return true;
      }
      else if (bin_expr->op == ADD_OP || bin_expr->op == PLUS_EQ_OP) {
        if (is_arithmetic_type(left_type) && is_arithmetic_type(right_type)) {
          struct Type* common_type = get_common_type(left_type, right_type);
          convert_expr_type(&bin_expr->left, common_type);
          convert_expr_type(&bin_expr->right, common_type);
          expr->value_type = common_type;
          return true;
        } else if ((is_arithmetic_type(left_type) && is_pointer_to_complete_type(right_type)) ||
                   (is_pointer_to_complete_type(left_type) && is_arithmetic_type(right_type))) {
          promote_pointer_offset(is_pointer_type(left_type) ? &bin_expr->right : &bin_expr->left);
          expr->value_type = unqualify_type(is_pointer_type(left_type) ? left_type : right_type);
          return true;
        } else {
          type_error_at(expr->loc, "invalid types for pointer arithmetic in addition");
          return false;
        }
      }
      else if (bin_expr->op == SUB_OP || bin_expr->op == MINUS_EQ_OP) {
        if (is_arithmetic_type(left_type) && is_arithmetic_type(right_type)) {
          struct Type* common_type = get_common_type(left_type, right_type);
          convert_expr_type(&bin_expr->left, common_type);
          convert_expr_type(&bin_expr->right, common_type);
          expr->value_type = common_type;
          return true;
        } else if (is_pointer_to_complete_type(left_type) && is_arithmetic_type(right_type)) {
          // Pointer minus integer yields a pointer.
          promote_pointer_offset(&bin_expr->right);
          expr->value_type = unqualify_type(left_type);
          return true;
        } else {
          type_error_at(expr->loc, "invalid types for pointer arithmetic in subtraction");
          return false;
        }
      } 
      else if (bin_expr->op == BOOL_AND || bin_expr->op == BOOL_OR) {
        // Logical operators always yield int in this language subset.
        if (!is_scalar_type(left_type) || !is_scalar_type(right_type)) {
          type_error_at(expr->loc, "invalid types in logical operation");
          return false;
        }
        expr->value_type = &kIntType; // result type of logical operations is int
        return true;
      }
      else if (bin_expr->op == BIT_SHL || bin_expr->op == BIT_SHR) {
        if (!is_arithmetic_type(left_type) || !is_arithmetic_type(right_type)) {
          type_error_at(expr->loc, "invalid types in shift expression");
          return false;
        }
        // C11 6.5.7p3: each operand is promoted and the result has the
        // promoted left type. The count is converted to that type as well so
        // TAC sees one operand type.
        struct Type* promoted = promote_integer_type(left_type);
        convert_expr_type(&bin_expr->left, promoted);
        convert_expr_type(&bin_expr->right, promoted);
        expr->value_type = promoted;
        return true;
      } else if (bin_expr->op == COMMA_OP){
        // The result type of the comma operator is the type of the right operand.
        expr->value_type = right_type;
        return true;
      } else {
        if (!is_arithmetic_type(left_type) || !is_arithmetic_type(right_type)) {
          type_error_at(expr->loc, "invalid types in binary operation");
          return false;
        }
        struct Type* common_type = get_common_type(left_type, right_type);
        if (common_type == NULL) {
          type_error_at(expr->loc, "incompatible types in binary operation");
          return false;
        }
        convert_expr_type(&bin_expr->left, common_type);
        convert_expr_type(&bin_expr->right, common_type);
        expr->value_type = common_type;
        
        return true;
      }
    }
    case ASSIGN: {
      struct AssignExpr* assign_expr = &expr->expr.assign_expr;
      if (!typecheck_convert_expr(&assign_expr->left)) {
        return false;
      }

      if (!ensure_modifiable_lvalue(assign_expr->left, expr->loc,
                                    "cannot assign to non-lvalue")) {
        return false;
      }

      if (!typecheck_convert_expr(&assign_expr->right)) {
        return false;
      }

      if (!convert_by_assignment(&assign_expr->right, assign_expr->left->value_type)) {
        type_error_at(expr->loc, "incompatible types in assignment");
        return false;
      }

      expr->value_type = assign_expr->left->value_type;
      return true;
    }
    case POST_ASSIGN: {
      struct PostAssignExpr* post_assign_expr = &expr->expr.post_assign_expr;
      if (!typecheck_convert_expr(&post_assign_expr->expr)) {
        return false;
      }

      if (!ensure_modifiable_lvalue(post_assign_expr->expr, expr->loc,
                                    "cannot apply post-increment/decrement to non-lvalue")) {
        return false;
      }

      if (!is_arithmetic_type(post_assign_expr->expr->value_type) &&
          !is_pointer_to_complete_type(post_assign_expr->expr->value_type)) {
        type_error_at(expr->loc,
                      "post-increment/decrement requires arithmetic type or a pointer "
                      "to a complete type");
        return false;
      }

      expr->value_type = post_assign_expr->expr->value_type;
      return true;
    }
    case CONDITIONAL: {
      struct ConditionalExpr* cond_expr = &expr->expr.conditional_expr;
      if (!typecheck_convert_expr(&cond_expr->condition)) {
        return false;
      }
      if (!typecheck_convert_expr(&cond_expr->left)) {
        return false;
      }
      if (!typecheck_convert_expr(&cond_expr->right)) {
        return false;
      }

      if (cond_expr->left->value_type->type == STRUCT_TYPE ||
          cond_expr->right->value_type->type == STRUCT_TYPE){
        // both must be struct type and identical
        if (!compare_types(cond_expr->left->value_type, cond_expr->right->value_type)) {
          type_error_at(expr->loc, "incompatible struct types in conditional expression");
          return false;
        }
        expr->value_type = cond_expr->left->value_type;
        return true;
      }

      if (cond_expr->left->value_type->type == UNION_TYPE ||
          cond_expr->right->value_type->type == UNION_TYPE){
        // both must be union type and identical
        if (!compare_types(cond_expr->left->value_type, cond_expr->right->value_type)) {
          type_error_at(expr->loc, "incompatible struct types in conditional expression");
          return false;
        }
        expr->value_type = cond_expr->left->value_type;
        return true;
      }

      if (!is_scalar_type(cond_expr->condition->value_type)) {
        type_error_at(expr->loc, "condition in conditional expression must have scalar type");
        return false;
      }

      struct Type* left_type = cond_expr->left->value_type;
      struct Type* right_type = cond_expr->right->value_type;

      // Find a compatible common type for the true/false arms.
      struct Type* common_type = NULL;
      if (left_type->type == VOID_TYPE && right_type->type == VOID_TYPE) {
        expr->value_type = &kVoidType;
        return true;
      } else if (is_arithmetic_type(left_type) && is_arithmetic_type(right_type)) {
        common_type = get_common_type(left_type, right_type);
        if (common_type == NULL) {
          type_error_at(expr->loc, "incompatible arithmetic types in conditional expression");
          return false;
        }
      } else if (is_pointer_type(left_type) || is_pointer_type(right_type)) {
        common_type = get_common_pointer_type(cond_expr->left, cond_expr->right);
        if (common_type == NULL) {
          type_error_at(expr->loc, "incompatible pointer types in conditional expression");
          return false;
        }
      } else {
        type_error_at(expr->loc, "incompatible types in conditional expression");
        return false;
      }

      convert_expr_type(&cond_expr->left, common_type);
      convert_expr_type(&cond_expr->right, common_type);
      expr->value_type = common_type;
      return true;
    }
    case FUNCTION_CALL: {
      struct Expr* func_expr = expr->expr.fun_call_expr.func;
      struct Type* func_type = NULL;
      if (func_expr->type == VAR) {
        // Identifiers can refer to functions or function pointers.
        struct SymbolEntry* entry = symbol_table_get(global_symbol_table,
                                                     func_expr->expr.var_expr.name);
        if (entry == NULL) {
          const struct Builtin* builtin = builtin_lookup(func_expr->expr.var_expr.name);
          if (builtin != NULL) {
            return typecheck_builtin_call(expr, builtin);
          }
          type_error_at(expr->loc, "unknown function in function call");
          return false;
        }
        func_type = entry->type;
      } else {
        if (!typecheck_convert_expr(&expr->expr.fun_call_expr.func)) {
          return false;
        }
        func_expr = expr->expr.fun_call_expr.func;
        func_type = func_expr->value_type;
      }

      if (func_type->type == POINTER_TYPE &&
          func_type->type_data.pointer_type.referenced_type->type == FUN_TYPE) {
        func_type = func_type->type_data.pointer_type.referenced_type;
      }
      if (func_type->type != FUN_TYPE) {
        if (func_expr->type == VAR) {
          type_error_at(expr->loc,
                        "variable %.*s cannot be used as a function",
                        (int)func_expr->expr.var_expr.name->len,
                        func_expr->expr.var_expr.name->start);
        } else {
          type_error_at(expr->loc, "expression cannot be used as a function");
        }
        return false;
      }

      // Arguments are converted by assignment to each parameter type.
      struct ParamTypeList* param_types = func_type->type_data.fun_type.param_types;
      if (!typecheck_args(expr->expr.fun_call_expr.args, param_types, expr)) {
        return false;
      }
      expr->value_type = func_type->type_data.fun_type.return_type;
      return true;
    }
    case VAR: {
      struct SymbolEntry* entry = symbol_table_get(global_symbol_table, expr->expr.var_expr.name);
      if (entry == NULL) {
        type_error_at(expr->loc,
                      "unknown variable %.*s",
                      (int)expr->expr.var_expr.name->len, expr->expr.var_expr.name->start);
        return false;
      }
      expr->value_type = entry->type;
      return true;
    }
    case UNARY: {
      struct UnaryExpr* unary_expr = &expr->expr.un_expr;
      if (!typecheck_convert_expr(&unary_expr->expr)) {
        return false;
      }
      struct Type* expr_type = unary_expr->expr->value_type;
      if (is_pointer_type(expr_type) &&
          (unary_expr->op == NEGATE || unary_expr->op == COMPLEMENT)) {
        type_error_at(expr->loc, "invalid pointer operation in unary expression");
        return false;
      }
      // ~, unary -, and unary + require an arithmetic operand.
      // Structs, unions, and void are not arithmetic. Logical not is checked below.
      if ((unary_expr->op == NEGATE || unary_expr->op == COMPLEMENT ||
           unary_expr->op == UNARY_PLUS) &&
          !is_arithmetic_type(expr_type)) {
        type_error_at(expr->loc, "unary operator requires an arithmetic type");
        return false;
      }
      if (unary_expr->op == NEGATE || unary_expr->op == COMPLEMENT ||
          unary_expr->op == UNARY_PLUS) {
        // C11 6.5.3.3: the operand undergoes the integer promotions.
        convert_expr_type(&unary_expr->expr, promote_integer_type(expr_type));
        expr_type = unary_expr->expr->value_type;
      }
      if (unary_expr->op == BOOL_NOT) {
        if (!is_scalar_type(expr_type)) {
          type_error_at(expr->loc, "logical not requires scalar type");
          return false;
        }
        expr->value_type = &kIntType;
      } else {
        expr->value_type = expr_type;
      }
      return true;
    }
    case LIT: {
      struct LitExpr* lit_expr = &expr->expr.lit_expr;
      expr->value_type = alloc_type(INT_TYPE);
      switch (lit_expr->type) {
        case INT_CONST:
          expr->value_type->type = INT_TYPE;
          return true;
        case UINT_CONST:
          expr->value_type->type = UINT_TYPE;
          return true;
        case LONG_CONST:
          expr->value_type->type = LONG_TYPE;
          return true;
        case ULONG_CONST:
          expr->value_type->type = ULONG_TYPE;
          return true;
        default:
          type_error_at(expr->loc, "unknown literal type in typecheck_expr");
          return false; // Unknown literal type
      }
    }
    case CAST: {
      struct CastExpr* cast_expr = &expr->expr.cast_expr;
    
      if (!typecheck_convert_expr(&cast_expr->expr)) {
        return false;
      }

      if (cast_expr->target->type == VOID_TYPE) {
        // can always cast to void
        expr->value_type = cast_expr->target;
        return true;
      }

      if (!is_scalar_type(cast_expr->target)){
        type_error_at(expr->loc, "can only cast to scalar types or void");
        return false;
      }

      if (!is_scalar_type(cast_expr->expr->value_type)) {
        type_error_at(expr->loc, "cannot cast non-scalar type to scalar type");
        return false;
      }

      if (!is_valid_type_specifier(cast_expr->target)) {
        type_error_at(expr->loc, "invalid target type in cast expression");
        return false;
      }

      expr->value_type = cast_expr->target;
      return true;
    }
    case ADDR_OF: {
      struct AddrOfExpr* addr_of_expr = &expr->expr.addr_of_expr;
      if (!typecheck_expr(addr_of_expr->expr)) {
        return false;
      }
      if (!is_lvalue(addr_of_expr->expr)) {
        type_error_at(expr->loc, "cannot take the address of a non-lvalue");
        return false;
      }
      struct Type* referenced = addr_of_expr->expr->value_type;
      expr->value_type = alloc_type(POINTER_TYPE);
      expr->value_type->type_data.pointer_type.referenced_type = referenced;
      return true;
    }
    case DEREFERENCE: {
      struct DereferenceExpr* deref_expr = &expr->expr.deref_expr;
      if (!typecheck_convert_expr(&deref_expr->expr)) {
        return false;
      }
      struct Type* expr_type = deref_expr->expr->value_type;
      if (!is_pointer_type(expr_type)) {
        type_error_at(expr->loc, "cannot dereference non-pointer type");
        return false;
      }
      expr->value_type = expr_type->type_data.pointer_type.referenced_type;
      return true;
    }
    case SUBSCRIPT: {
      struct SubscriptExpr* sub_expr = &expr->expr.subscript_expr;
      if (!typecheck_convert_expr(&sub_expr->array)) {
        return false;
      }
      if (!typecheck_convert_expr(&sub_expr->index)) {
        return false;
      }
      struct Type* array_type = sub_expr->array->value_type;
      struct Type* index_type = sub_expr->index->value_type;

      struct Type* ptr_type = NULL;
      if (is_pointer_type(array_type) && is_arithmetic_type(index_type)) {
        // valid
        ptr_type = array_type;
        convert_expr_type(&sub_expr->index, &kIntType);
      } else if (is_arithmetic_type(array_type) && is_pointer_type(index_type)) {
        // valid
        ptr_type = index_type;
        convert_expr_type(&sub_expr->array, &kIntType);

        // swap array and index
        struct Expr* temp = sub_expr->array;
        sub_expr->array = sub_expr->index;
        sub_expr->index = temp;
      } else {
        type_error_at(expr->loc, "array subscript requires array/pointer and integer types");
        return false;
      }

      // C11 6.5.2.1p1: the pointer operand must point to a complete object type.
      if (!is_complete_type(ptr_type->type_data.pointer_type.referenced_type)) {
        type_error_at(expr->loc, "cannot subscript a pointer to an incomplete type");
        return false;
      }

      if (!is_arithmetic_type(index_type)) {
        type_error_at(expr->loc, "array subscript is not an integer type");
        return false;
      }

      expr->value_type = ptr_type->type_data.pointer_type.referenced_type;
      return true;
    }
    case STRING: {
      struct StringExpr* str_expr = &expr->expr.string_expr;
      expr->value_type = alloc_type(ARRAY_TYPE);
      expr->value_type->type_data.array_type.size = str_expr->string->len + 1; // include null terminator
      expr->value_type->type_data.array_type.element_type = &kCharType;
      return true;
    }
    case SIZEOF_EXPR: {
      if (!typecheck_expr(expr->expr.sizeof_expr.expr)) {
        return false;
      }
      if (!is_complete_type(expr->expr.sizeof_expr.expr->value_type)) {
        type_error_at(expr->loc, "incomplete type in sizeof expression");
        return false;
      }
      expr->value_type = &kUIntType; // not size_t yet, uint is large enough for now
      return true;
    }
    case SIZEOF_T_EXPR: {
      if (!is_valid_type_specifier(expr->expr.sizeof_t_expr.type)) {
        type_error_at(expr->loc, "invalid type in sizeof expression");
        return false;
      }
      if (!is_complete_type(expr->expr.sizeof_t_expr.type)) {
        type_error_at(expr->loc, "incomplete type in sizeof expression");
        return false;
      }
      expr->value_type = &kUIntType; // not size_t yet, uint is large enough for now
      return true;
    }
    case STMT_EXPR: {
      struct StmtExpr* stmt_expr = &expr->expr.stmt_expr;
      if (!typecheck_block(stmt_expr->block)) {
        return false;
      }

      // get the last statement from the block
      struct Block* last_item = stmt_expr->block;
      if (last_item == NULL) {
        type_error_at(expr->loc, "empty statement expression");
        return false;
      }
      while (last_item->next != NULL) {
        last_item = last_item->next;
      }

      if (last_item->item->type == STMT_ITEM && last_item->item->item.stmt->type == EXPR_STMT) {
        expr->value_type = last_item->item->item.stmt->statement.expr_stmt.expr->value_type;
      } else {
        expr->value_type = &kVoidType;
      }
      return true;
    }
    case DOT_EXPR: {
      if (!typecheck_convert_expr(&expr->expr.dot_expr.struct_expr)) {
        return false;
      }
      struct Type* struct_type = expr->expr.dot_expr.struct_expr->value_type;
      if (struct_type->type != STRUCT_TYPE && struct_type->type != UNION_TYPE) {
        type_error_at(expr->loc, "dot operator requires struct or union type");
        return false;
      }
      struct Slice* type_name = NULL;
      if (struct_type->type == STRUCT_TYPE) {
        type_name = struct_type->type_data.struct_type.name;
      } else {
        type_name = struct_type->type_data.union_type.name;
      }
      struct TypeEntry* type_entry = type_table_get(global_type_table, type_name);
      if (type_entry == NULL) {
        type_error_at(expr->loc, "incomplete struct/union type in dot expression");
        return false;
      }

      struct MemberEntry* member = NULL;
      if (struct_type->type == STRUCT_TYPE) {
        member = type_entry->data.struct_entry->members;
      } else {
        member = type_entry->data.union_entry->members;
      }
      while (member != NULL) {
        if (compare_slice_to_slice(member->key, expr->expr.dot_expr.member)) {
          expr->value_type = member_type_from_aggregate(member->type, struct_type);
          return true;   
        }
        member = member->next;
      }
      type_error_at(expr->loc, "no such member in struct/union for dot expression");
      return false;
    }
    case ARROW_EXPR: {
      if (!typecheck_convert_expr(&expr->expr.arrow_expr.pointer_expr)) {
        return false;
      }
      struct Type* ptr_type = expr->expr.arrow_expr.pointer_expr->value_type;
      if (!is_pointer_type(ptr_type)) {
        type_error_at(expr->loc, "arrow operator requires pointer type");
        return false;
      }
      struct Type* struct_type = ptr_type->type_data.pointer_type.referenced_type;
      if (struct_type->type != STRUCT_TYPE && struct_type->type != UNION_TYPE) {
        type_error_at(expr->loc, "arrow operator requires pointer to struct or union type");
        return false;
      }
      struct Slice* type_name = NULL;
      if (struct_type->type == STRUCT_TYPE) {
        type_name = struct_type->type_data.struct_type.name;
      } else {
        type_name = struct_type->type_data.union_type.name;
      }
      struct TypeEntry* type_entry = type_table_get(global_type_table, type_name);
      if (type_entry == NULL) {
        type_error_at(expr->loc, "incomplete struct/union type in arrow expression");
        return false;
      }

      struct MemberEntry* member = NULL;
      if (struct_type->type == STRUCT_TYPE) {
        member = type_entry->data.struct_entry->members;
      } else {
        member = type_entry->data.union_entry->members;
      }
      while (member != NULL) {
        if (compare_slice_to_slice(member->key, expr->expr.arrow_expr.member)) {
          expr->value_type = member_type_from_aggregate(member->type, struct_type);
          return true;   
        }
        member = member->next;
      }
      type_error_at(expr->loc, "no such member in struct/union for arrow expression");
      return false;
    }
    default: {
      type_error_at(expr->loc, "unknown expression type in typecheck_expr");
      return false; // Unknown expression type
    }
  }
}

// What an atomic builtin was asked to access, for the diagnostic that rejects
// it: the kind of object, with its size where the size is the reason.
static const char* atomic_object_description(const struct Type* object) {
  switch (object->type) {
    case CHAR_TYPE:
    case SCHAR_TYPE:
    case UCHAR_TYPE:
      return "a char (8 bits)";
    case SHORT_TYPE:
    case USHORT_TYPE:
      return "a short (16 bits)";
    case LONG_TYPE:
    case ULONG_TYPE:
      return "a long (64 bits)";
    case STRUCT_TYPE:
      return "a struct";
    case UNION_TYPE:
      return "a union";
    case ARRAY_TYPE:
      return "an array";
    case FUN_TYPE:
      return "a function";
    case VOID_TYPE:
      return "void";
    case INT_TYPE:
    case UINT_TYPE:
    case ENUM_TYPE:
    case POINTER_TYPE:
      break;
  }
  return "a 32-bit object";
}

// Typecheck a call to an atomic builtin (builtins.h). These are generic: the
// first argument is a pointer to the word accessed, whose type T decides the
// rest. A value argument is converted to T by assignment and the call has
// type T, or void for a store. T has to be a type one 32-bit word holds,
// because the machine's atomic instructions work on 32-bit data only
// (docs/ISA.md, "Atomics"). const and volatile on T do not change the
// access, except that a builtin that writes rejects a const object as an
// assignment would.
static bool typecheck_atomic_call(struct Expr* call, const struct Builtin* builtin) {
  struct ArgList* args = call->expr.fun_call_expr.args;
  if (args == NULL) {
    // The caller has compared the argument count with the builtin table, in
    // which every atomic builtin has at least the pointer.
    type_error_at(call->loc, "the builtin table gives %s no pointer argument; "
                  "an atomic builtin takes the address of the word it accesses",
                  builtin->name);
    return false;
  }
  struct Expr** pointer = &args->arg;
  if (!typecheck_convert_expr(pointer)) {
    return false;
  }
  if (!is_pointer_type((*pointer)->value_type)) {
    type_error_at((*pointer)->loc,
                  "the first argument of %s must be a pointer to the 32-bit object to "
                  "access, but it is not a pointer",
                  builtin->name);
    return false;
  }

  struct Type* object = (*pointer)->value_type->type_data.pointer_type.referenced_type;
  bool is_integer = object->type == INT_TYPE || object->type == UINT_TYPE ||
                    object->type == ENUM_TYPE;
  if (!is_integer && object->type != POINTER_TYPE) {
    type_error_at((*pointer)->loc,
                  "%s accesses a 32-bit object (an int, an unsigned int, an enum or a "
                  "pointer), the only size the machine has atomic instructions for, "
                  "but its first argument points to %s",
                  builtin->name, atomic_object_description(object));
    return false;
  }
  if (builtin->op == TAC_ATOMIC_FETCH_ADD && !is_integer) {
    type_error_at((*pointer)->loc,
                  "__atomic_fetch_add adds to an int, an unsigned int or an enum, but "
                  "its first argument points to a pointer");
    return false;
  }
  if (builtin->op != TAC_ATOMIC_LOAD && object->is_const) {
    type_error_at((*pointer)->loc,
                  "%s writes the object its first argument points to, but that object "
                  "is const",
                  builtin->name);
    return false;
  }

  struct Type* value_type = unqualify_type(object);
  if (args->next != NULL) {
    struct Expr** value = &args->next->arg;
    if (!typecheck_convert_expr(value) || !convert_by_assignment(value, value_type)) {
      return false;
    }
  }
  call->value_type = builtin->op == TAC_ATOMIC_STORE ? &kVoidType : value_type;
  return true;
}

// Numbers docs/ISA.md gives a meaning of their own. Every control register
// number from 0 to kLastControlRegister that is not named here is a register
// that crmv reads and writes ("Control Registers").
enum {
  kControlRegisterIsr = 2,             // read-only to crmv; eoi acknowledges interrupts
  kControlRegisterCid = 9,             // the read-only core ID
  kFirstReservedControlRegister = 10,  // cr10 and cr11: crmv raises an invalid
  kLastReservedControlRegister = 11,   // instruction exception
  kLastControlRegister = 12,           // cr12, TLBF
  kLastIpiCore = 3,                    // `ipi n` encodes the core in two bits
};

// Evaluate the first argument of a privileged builtin that names a control
// register or a core. The number is part of the instruction's encoding, so it
// has to be an integer constant expression; `what` is how the diagnostic
// calls it ("a control register"). A negative number comes back as a value
// above every valid one.
static bool eval_builtin_number(struct ArgList* arg, const struct Builtin* builtin,
                                const char* what, uint64_t* out_number) {
  if (!typecheck_convert_expr(&arg->arg)) {
    return false;
  }
  if (!is_arithmetic_type(arg->arg->value_type) || !eval_const(arg->arg, out_number)) {
    type_error_at(arg->arg->loc,
                  "the first argument of %s names %s, which the instruction encodes, so "
                  "it must be an integer constant expression, but it is not one",
                  builtin->name, what);
    return false;
  }
  return true;
}

// Print number as the program wrote it: eval_const sign-extends the value of
// a signed type to 64 bits.
static void format_builtin_number(char* buffer, size_t size, uint64_t number,
                                  struct Type* type) {
  if (is_signed_type(type)) {
    snprintf(buffer, size, "%lld", (long long)number);
  } else {
    snprintf(buffer, size, "%llu", (unsigned long long)number);
  }
}

// Typecheck a call to a privileged builtin (builtins.h): it needs -kernel and
// a program that is not going to be interpreted, a control register or core
// number is checked against docs/ISA.md, and every other argument is
// converted to unsigned int as for a declared parameter.
static bool typecheck_privileged_call(struct Expr* call, const struct Builtin* builtin) {
  if (!typecheck_kernel_mode) {
    type_error_at(call->loc,
                  "%s is a privileged instruction, which raises an exception in user "
                  "mode (docs/ISA.md, \"Privileged Instructions\"); it is only "
                  "available to a kernel, compiled with -kernel",
                  builtin->name);
    return false;
  }
  if (typecheck_interpreted) {
    type_error_at(call->loc,
                  "%s is a privileged instruction, which the TAC interpreter (-interp) "
                  "cannot run: it has no control registers, no TLB and no other cores; "
                  "the program needs an emulator or the machine",
                  builtin->name);
    return false;
  }

  struct ArgList* arg = call->expr.fun_call_expr.args;
  bool names_register = builtin->op == TAC_CR_READ || builtin->op == TAC_CR_WRITE;
  if (arg != NULL && (names_register || builtin->op == TAC_IPI)) {
    uint64_t number = 0;
    if (!eval_builtin_number(arg, builtin, names_register ? "a control register" : "a core",
                             &number)) {
      return false;
    }
    char written[32];
    format_builtin_number(written, sizeof(written), number, arg->arg->value_type);
    if (!names_register) {
      if (number > kLastIpiCore) {
        type_error_at(arg->arg->loc,
                      "%s interrupts core 0 to %d, the cores `ipi n` can encode, but "
                      "the call names core %s",
                      builtin->name, (int)kLastIpiCore, written);
        return false;
      }
    } else if (number > kLastControlRegister) {
      type_error_at(arg->arg->loc,
                    "%s names control register %s, but docs/ISA.md defines cr0 to cr%d",
                    builtin->name, written, (int)kLastControlRegister);
      return false;
    } else if (number >= kFirstReservedControlRegister &&
               number <= kLastReservedControlRegister) {
      type_error_at(arg->arg->loc,
                    "%s names control register %s, which docs/ISA.md reserves: crmv "
                    "with cr%d or cr%d raises an invalid instruction exception",
                    builtin->name, written, (int)kFirstReservedControlRegister,
                    (int)kLastReservedControlRegister);
      return false;
    } else if (builtin->op == TAC_CR_WRITE &&
               (number == kControlRegisterIsr || number == kControlRegisterCid)) {
      type_error_at(arg->arg->loc,
                    "%s writes control register %s, which docs/ISA.md makes read-only: "
                    "%s",
                    builtin->name, written,
                    number == kControlRegisterIsr
                        ? "ISR changes through eoi, not crmv"
                        : "CID is the fixed number of the core");
      return false;
    }
    arg = arg->next;
  }

  for (; arg != NULL; arg = arg->next) {
    if (!typecheck_convert_expr(&arg->arg) || !convert_by_assignment(&arg->arg, &kUIntType)) {
      return false;
    }
  }
  call->value_type = builtin->unsigned_result ? &kUIntType : &kVoidType;
  return true;
}

// Typecheck a call to a compiler builtin (builtins.h) and give the call the
// builtin's result type. Identifier resolution has already established that
// no declaration shadows the name.
static bool typecheck_builtin_call(struct Expr* call, const struct Builtin* builtin) {
  size_t num_args = 0;
  for (struct ArgList* arg = call->expr.fun_call_expr.args; arg != NULL; arg = arg->next) {
    num_args++;
  }
  if (num_args != builtin->num_args) {
    type_error_at(call->loc, "%s takes %zu argument%s, but the call passes %zu",
                  builtin->name, builtin->num_args, builtin->num_args == 1 ? "" : "s", num_args);
    return false;
  }

  switch (builtin->kind) {
    case BUILTIN_ALU: {
      // Each argument is converted by assignment to int or unsigned int, as
      // for a declared parameter.
      struct Type* param_type = builtin->unsigned_args ? &kUIntType : &kIntType;
      for (struct ArgList* arg = call->expr.fun_call_expr.args; arg != NULL; arg = arg->next) {
        if (!typecheck_convert_expr(&arg->arg) || !convert_by_assignment(&arg->arg, param_type)) {
          return false;
        }
      }
      call->value_type = builtin->unsigned_result ? &kUIntType : &kIntType;
      return true;
    }
    case BUILTIN_ATOMIC:
      return typecheck_atomic_call(call, builtin);
    case BUILTIN_PRIVILEGED:
      return typecheck_privileged_call(call, builtin);
  }
  type_error_at(call->loc, "builtin %s has kind %d, which typechecking does not know",
                builtin->name, (int)builtin->kind);
  return false;
}

// Typecheck a function call argument list.
// Returns true on success; false on any type error.
bool typecheck_args(struct ArgList* args, struct ParamTypeList* types, struct Expr* call_site) {
  for (; args != NULL && types != NULL; args = args->next, types = types->next) {
    if (!typecheck_convert_expr(&args->arg)) {
      return false;
    }
    if (!convert_by_assignment(&args->arg, types->type)) {
      return false;
    }
  }
  if (args != NULL || types != NULL) {
    type_error_at(call_site ? call_site->loc : NULL,
                  "argument and parameter count mismatch");
    return false;
  }
  return true;
}

// ------------------------- Type Utility Functions ------------------------- //

// Check if a type is an arithmetic type (integer or enum).
bool is_arithmetic_type(struct Type* type) {
  switch (type->type) {
    case INT_TYPE:
    case UINT_TYPE:
    case LONG_TYPE:
    case ULONG_TYPE:
    case SHORT_TYPE:
    case USHORT_TYPE:
    case CHAR_TYPE:
    case SCHAR_TYPE:
    case UCHAR_TYPE:
    case ENUM_TYPE: 
      return true;
    default:
      return false;
  }
}

// check if a type is an unsigned integer type
bool is_unsigned_type(struct Type* type) {
  switch (type->type) {
    case UINT_TYPE:
    case ULONG_TYPE:
    case USHORT_TYPE:
    case POINTER_TYPE:
    case UCHAR_TYPE:
    case UNION_TYPE:
    case ENUM_TYPE:
      return true;
    default:
      return false;
  }
}

// check if a type is a scalar type (arithmetic, pointer, or enum)
// not arithmetic types are void, array, function, struct, and union
bool is_scalar_type(struct Type* type) {
  switch (type->type) {
    case VOID_TYPE:
    case ARRAY_TYPE:
    case FUN_TYPE:
    case STRUCT_TYPE:
    case UNION_TYPE:
      return false;
    default:
      return true;
  }
}

// Check if a type is a signed integer type
bool is_signed_type(struct Type* type) {
  switch (type->type) {
    case INT_TYPE:
    case LONG_TYPE:
    case SHORT_TYPE:
    case SCHAR_TYPE:
    case CHAR_TYPE:
      return true;
    default:
      return false;
  }
}

// Check if a type is a pointer to another type
bool is_pointer_type(struct Type* type) {
  return type->type == POINTER_TYPE;
}

// check if a type is one of the three character types
bool is_char_type(struct Type* type) {
  return type->type == CHAR_TYPE || type->type == UCHAR_TYPE || type->type == SCHAR_TYPE;
}

// Insert a cast expression to convert to a target type
void convert_expr_type(struct Expr** expr, struct Type* target) {
  if (!compare_types((*expr)->value_type, target)) {
    struct Expr* new_expr = arena_alloc(sizeof(struct Expr));
    new_expr->loc = (*expr)->loc;
    new_expr->type = CAST;
    new_expr->expr.cast_expr.target = target;
    new_expr->expr.cast_expr.expr = *expr;
    new_expr->value_type = target;
    *expr = new_expr;
  }
}

// Compute the size of a type in bytes
// Pointer size is treated as 4 bytes here
size_t get_type_size(struct Type* type) {
  switch (type->type) {
    case CHAR_TYPE:
    case UCHAR_TYPE:
    case SCHAR_TYPE:
      return 1;
    case SHORT_TYPE:
    case USHORT_TYPE:
      return 2;
    case INT_TYPE:
    case UINT_TYPE:
      return 4;
    case LONG_TYPE:
    case ULONG_TYPE:
      return 8;
    case POINTER_TYPE:
      return 4; // 32-bit architecture
    case ARRAY_TYPE:
      return type->type_data.array_type.size *
             get_type_size(type->type_data.array_type.element_type);
    case STRUCT_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.struct_type.name);
      if (entry == NULL) return -1; // incomplete type (don't error because sometimes this is valid)
      return entry->data.struct_entry->size;
    }
    case UNION_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.union_type.name);
      if (entry == NULL) return -1; // incomplete type
      return entry->data.union_entry->size;
    }
    case ENUM_TYPE: {
      return 4; // enums are treated as int
    }
    case VOID_TYPE: {
      type_error_at(NULL, "cannot get size of void type");
      return -1;
    }
    default:
      type_error_at(NULL, "unknown type size in get_type_size");
      return -1; // unknown type size
  }
}

// Compute the ABI alignment of a checked type.
size_t get_type_alignment(struct Type* type) {
  switch (type->type){
    case ARRAY_TYPE:
      return get_type_alignment(type->type_data.array_type.element_type);
    case STRUCT_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.struct_type.name);
      if (entry == NULL) return -1; // incomplete type (don't error because sometimes this is valid)
      return entry->data.struct_entry->alignment;
    }
    case UNION_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.union_type.name);
      if (entry == NULL) return -1; // incomplete type
      return entry->data.union_entry->alignment;
    }
    case ENUM_TYPE:
      return 4; // enums are treated as int
    case VOID_TYPE: {
      type_error_at(NULL, "cannot get alignment of void type");
      return -1;
    }
    default: {
      size_t size = get_type_size(type);
      if (size >= 4) {
        return 4;
      } else if (size == 3 || size == 0) {
        // 1) what
        type_error_at(NULL, "invalid type size in get_type_alignment");
        return -1;
      } else {
        return size;
      }
    }
  }
}

// Determine the common arithmetic type of two operands.
// Returns a common type or NULL if incompatible.
// Pointer types are not handled here.
// Apply the integer promotions (C11 6.3.1.1p2): every integer type narrower
// than int (the char types and short types) becomes int, since int can
// represent all of their values on this target. Other types are unchanged.
struct Type* promote_integer_type(struct Type* type) {
  switch (type->type) {
    case CHAR_TYPE:
    case SCHAR_TYPE:
    case UCHAR_TYPE:
    case SHORT_TYPE:
    case USHORT_TYPE:
      return &kIntType;
    default:
      return type;
  }
}

struct Type* get_common_type(struct Type* t1, struct Type* t2) {
  // Arithmetic conversions use rvalue types, so top-level const is irrelevant.
  t1 = unqualify_type(t1);
  t2 = unqualify_type(t2);
  t1 = promote_integer_type(t1);
  t2 = promote_integer_type(t2);

  if (compare_types(t1, t2)) {
    return t1;
  }

  size_t size1 = get_type_size(t1);
  size_t size2 = get_type_size(t2);

  if (size1 == size2) {
    if (is_signed_type(t1)) {
      return t2;
    } else {
      return t1;
    }
  } else if (size1 > size2) {
    return t1;
  } else {
    return t2;
  }
}

// Determine if an expression is an lvalue
bool is_lvalue(struct Expr* expr) {
  switch (expr->type) {
    case VAR:
      return true;
    case DEREFERENCE:
      return true;
    case SUBSCRIPT:
      return true;
    case STRING:
      return true; // string literals can be treated as lvalues for address-of
    case DOT_EXPR:
      return is_lvalue(expr->expr.dot_expr.struct_expr);
    case ARROW_EXPR:
      return true;
    default:
      return false;
  }
}

// Return whether the expression can be used as an assignment destination.
bool is_assignable(struct Expr* expr) {
  if (expr->type == STRING) {
    return false; // string literals are not assignable, but are still lvalues
  }
  return is_lvalue(expr);
}

// Check if an expression is a null pointer constant.
// Returns true for literal integer 0.
// Only INT_CONST zero is treated as null.
bool is_null_pointer_constant(struct Expr* expr) {
  if (expr->type == LIT) {
    struct LitExpr* lit_expr = &expr->expr.lit_expr;
    if (lit_expr->type == INT_CONST &&
        lit_expr->value.int_val == 0) {
      return true;
    }
  }
  return false;
}

// Return whether the type is a pointer whose referent is void.
bool is_void_pointer_type(struct Type* type) {
  if (type->type != POINTER_TYPE) {
    return false;
  }
  struct Type* referenced = type->type_data.pointer_type.referenced_type;
  return referenced->type == VOID_TYPE;
}

// Return whether the type has a complete object representation.
bool is_complete_type(struct Type* type) {
  switch (type->type) {
    case ARRAY_TYPE:
      return is_complete_type(type->type_data.array_type.element_type);
    case STRUCT_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.struct_type.name);
      return entry != NULL;
    }
    case UNION_TYPE: {
      struct TypeEntry* entry = type_table_get(global_type_table, type->type_data.union_type.name);
      return entry != NULL;
    }
    case FUN_TYPE:
    case VOID_TYPE:
      return false;
    default:
      return true;
  }
}

// Return whether the pointer refers to a complete object type.
bool is_pointer_to_complete_type(struct Type* type) {
  if (!is_pointer_type(type)) {
    return false;
  }
  struct Type* referenced = type->type_data.pointer_type.referenced_type;
  return is_complete_type(referenced);
}

// Return whether the specifier combination forms a valid C type.
bool is_valid_type_specifier(struct Type* type) {
  switch (type->type) {
    case ARRAY_TYPE: {
      // element type must be complete
      if (!is_complete_type(type->type_data.array_type.element_type)) {
        return false;
      }
      // recursively check element type
      return is_valid_type_specifier(type->type_data.array_type.element_type);
    }
    case FUN_TYPE: {
      // check parameter types and return type
      for (struct ParamTypeList* param = type->type_data.fun_type.param_types;
           param != NULL; param = param->next) {
        if (param->type->type == VOID_TYPE || !is_valid_type_specifier(param->type)) {
          return false;
        }
      }
      return is_valid_type_specifier(type->type_data.fun_type.return_type);
    }
    case POINTER_TYPE: {
      // A parameter written `T name[]` arrives as this pointer (types.h):
      // its element type must be complete, as an array's must.
      if (type->type_data.pointer_type.from_array_param &&
          !is_complete_type(type->type_data.pointer_type.referenced_type)) {
        return false;
      }
      // recursively check referenced type
      return is_valid_type_specifier(type->type_data.pointer_type.referenced_type);
    }
    default:
      return true;
  }
}

// Determine a common pointer type for pointer comparisons/conditionals.
// Returns a compatible pointer type or NULL if incompatible.
// Allows null pointer constants to match any pointer.
struct Type* get_common_pointer_type(struct Expr* expr1, struct Expr* expr2) {
  struct Type* t1 = expr1->value_type;
  struct Type* t2 = expr2->value_type;

  if (compare_types(t1, t2)) {
    return t1;
  } else if (is_null_pointer_constant(expr1)) {
    return t2;
  } else if (is_null_pointer_constant(expr2)) {
    return t1;
  }

  // `int *` and `const volatile int *` share a composite type that keeps every qualifier.
  if (is_pointer_type(t1) && is_pointer_type(t2)) {
    struct Type* ref1 = t1->type_data.pointer_type.referenced_type;
    struct Type* ref2 = t2->type_data.pointer_type.referenced_type;
    if (compare_types_ignore_top_qualifiers(ref1, ref2)) {
      bool want_const = ref1->is_const || ref2->is_const;
      bool want_volatile = ref1->is_volatile || ref2->is_volatile;
      struct Type* referenced = ref1;
      if (ref1->is_const != want_const || ref1->is_volatile != want_volatile) {
        if (ref2->is_const == want_const && ref2->is_volatile == want_volatile) {
          referenced = ref2;
        } else {
          referenced = alloc_type(ref1->type);
          *referenced = *ref1;
          referenced->is_const = want_const;
          referenced->is_volatile = want_volatile;
        }
      }
      return make_pointer_type(referenced);
    }
  }
  return NULL;
}

// Apply assignment conversion rules to an expression.
// Returns true on success; false on invalid conversions.
// May rewrite *expr with a cast expression.
bool convert_by_assignment(struct Expr** expr, struct Type* target) {
  if (compare_types((*expr)->value_type, target)) {
    return true;
  }

  // Apply the assignment conversion rules for arithmetic and null-pointer cases.
  if (is_arithmetic_type((*expr)->value_type) && is_arithmetic_type(target)) {
    // perform conversion
    convert_expr_type(expr, target);
    return true;
  }

  if (is_pointer_type(target) && is_null_pointer_constant(*expr)) {
    // perform conversion (TODO: should really only allow this for null pointer constants)
    convert_expr_type(expr, target);
    return true;
  }

  if (is_pointer_type(target) && is_pointer_type((*expr)->value_type) &&
      pointer_types_assignable(target, (*expr)->value_type)) {
    // Adds qualifiers such as assigning `int *` to `const int *`.
    // Drops nothing: assigning `const int *` to `int *` is rejected.
    convert_expr_type(expr, target);
    return true;
  }

  type_error_at((*expr)->loc, "cannot convert type for assignment");
  return false;
}

// Map a variable declaration to a static initializer kind.
// Returns a StaticInitType enum value.
enum StaticInitType get_var_init(struct Type* type) {
  switch (type->type) {
    case CHAR_TYPE:
    case SCHAR_TYPE:
      return CHAR_INIT;
    case UCHAR_TYPE:
      return UCHAR_INIT;
    case SHORT_TYPE:
      return SHORT_INIT;
    case USHORT_TYPE:
      return USHORT_INIT;
    case INT_TYPE:
      return INT_INIT;
    case UINT_TYPE:
    case POINTER_TYPE:
    case ENUM_TYPE:
      return UINT_INIT;
    case LONG_TYPE:
      return LONG_INIT;
    case ULONG_TYPE:
      return ULONG_INIT;
    default:
      printf("Warning: Unsupported variable type for static initialization\n");
      return -1; // unknown init type
  }
}


// ------------------------- Symbol Table Functions ------------------------- //

// Allocate a symbol table with a given bucket count.
// Returns a SymbolTable allocated in the arena.
struct SymbolTable* create_symbol_table(size_t numBuckets){
  struct SymbolTable* table = arena_alloc(sizeof(struct SymbolTable));
  slice_map_init(&table->map, numBuckets, false);
  return table;
}

// Add a symbol entry. An existing entry with the same name is kept and still
// found first; callers check for redeclarations before inserting.
void symbol_table_insert(struct SymbolTable* hmap, struct Slice* key, struct Type* type, struct IdentAttr* attrs){
  struct SymbolEntry* entry = arena_alloc(sizeof(struct SymbolEntry));
  entry->key = key;
  entry->type = type;
  entry->attrs = attrs;
  slice_map_add(&hmap->map, key, entry);
}

// Look up a symbol entry by identifier name.
// Returns the entry or NULL if missing.
struct SymbolEntry* symbol_table_get(struct SymbolTable* hmap, struct Slice* key){
  return slice_map_get(&hmap->map, key);
}

// Check if a symbol entry exists in the table.
bool symbol_table_contains(struct SymbolTable* hmap, struct Slice* key){
  return slice_map_contains(&hmap->map, key);
}

// Print the symbol table contents for debugging.
void print_symbol_table(struct SymbolTable* hmap){
  struct SliceMapIter it = slice_map_iter(&hmap->map);
  void* value;
  while (slice_map_next(&it, NULL, &value)){
    struct SymbolEntry* cur = value;
    printf("Key: %.*s\n", (int)cur->key->len, cur->key->start);
    printf("  Type: ");
    print_type(cur->type);
    printf("\n");
    printf("  Attributes:\n");
    print_ident_attr(cur->attrs);
    printf("\n");
  }
}

// ------------------------- Type Table Functions ------------------------- //

// Allocate a type table with a given bucket count.
// Returns a TypeTable allocated in the arena.
struct TypeTable* create_type_table(size_t numBuckets){
  struct TypeTable* table = arena_alloc(sizeof(struct TypeTable));
  slice_map_init(&table->map, numBuckets, false);
  return table;
}

// Add a type entry; like the symbol table, an existing name is kept first.
void type_table_insert(struct TypeTable* hmap, struct Slice* key,
    enum TypeEntryType type, union TypeEntryVariant data){
  struct TypeEntry* entry = arena_alloc(sizeof(struct TypeEntry));
  entry->key = key;
  entry->type = type;
  entry->data = data;
  slice_map_add(&hmap->map, key, entry);
}

// Look up a type entry by identifier name.
// Returns the entry or NULL if missing.
struct TypeEntry* type_table_get(struct TypeTable* hmap, struct Slice* key){
  return slice_map_get(&hmap->map, key);
}

// Check if a type entry exists in the table.
bool type_table_contains(struct TypeTable* hmap, struct Slice* key){
  return slice_map_contains(&hmap->map, key);
}

// Print member entries for debugging.
static void print_member_entries(struct MemberEntry* members){
  for (struct MemberEntry* cur = members; cur != NULL; cur = cur->next){
    printf("    Member: %.*s offset=%zu type=",
        (int)cur->key->len, cur->key->start, cur->offset);
    print_type(cur->type);
    printf("\n");
  }
}

// Print the type table contents for debugging.
void print_type_table(struct TypeTable* hmap){
  struct SliceMapIter it = slice_map_iter(&hmap->map);
  void* value;
  while (slice_map_next(&it, NULL, &value)){
    struct TypeEntry* cur = value;
    printf("Type: %.*s\n", (int)cur->key->len, cur->key->start);
    switch (cur->type){
      case STRUCT_ENTRY:
        printf("  Kind: struct\n");
        if (cur->data.struct_entry != NULL){
          printf("  Alignment: %u\n", cur->data.struct_entry->alignment);
          print_member_entries(cur->data.struct_entry->members);
        }
        break;
      case UNION_ENTRY:
        printf("  Kind: union\n");
        if (cur->data.union_entry != NULL){
          printf("  Alignment: %u\n", cur->data.union_entry->alignment);
          print_member_entries(cur->data.union_entry->members);
        }
        break;
      case ENUM_ENTRY:
        printf("  Kind: enum\n");
        break;
      default:
        printf("  Kind: unknown\n");
        break;
    }
  }
}

// Print identifier attributes for debugging.
void print_ident_attr(struct IdentAttr* attrs){
  if (attrs == NULL){
    printf("NULL\n");
    return;
  }
  printf("    Attr Type: ");
  switch (attrs->attr_type){
    case FUN_ATTR:
      printf("Function\n");
      break;
    case STATIC_ATTR:
      printf("Static Variable\n");
      print_ident_init(&attrs->init);
      break;
    case LOCAL_ATTR:
      printf("Local Variable\n");
      break;
    case CONST_ATTR:
      printf("Constant\n");
      print_ident_init(&attrs->init);
      break;
    default:
      printf("Unknown Attribute Type\n");
      break;
  }
  printf("    Is Defined: %s\n", attrs->is_defined ? "true" : "false");
  printf("    Storage Class: ");
  switch (attrs->storage) {
    case NONE:
      printf("None\n");
      break;
    case STATIC:
      printf("Static\n");
      break;
    case EXTERN:
      printf("Extern\n");
      break;
    default:
      printf("Unknown\n");
      break;
  }
}

// Print initializer metadata for debugging.
void print_ident_init(struct IdentInit* init){
  if (init == NULL){
    printf("NULL\n");
    return;
  }
  printf("    Init Type: ");
  switch (init->init_type){
    case NO_INIT:
      printf("No Init\n");
      break;
    case TENTATIVE:
      printf("Tentative\n");
      break;
    case INITIAL:
      printf("Initial ");
      for (struct InitList* cur = init->init_list; cur != NULL; cur = cur->next) {
        printf("[");
        switch (cur->value->int_type){
          case CHAR_INIT:
            printf("CHAR: %d", (int8_t)cur->value->value.num);
            break;
          case UCHAR_INIT:
            printf("UCHAR: %u", (uint8_t)cur->value->value.num);
            break;
          case SHORT_INIT:
            printf("SHORT: %d", (int16_t)cur->value->value.num);
            break;
          case USHORT_INIT:
            printf("USHORT: %u", (uint16_t)cur->value->value.num);
            break;
          case INT_INIT:
            printf("INT: %d", (int32_t)cur->value->value.num);
            break;
          case UINT_INIT:
            printf("UINT: %u", (uint32_t)cur->value->value.num);
            break;
          case LONG_INIT:
            printf("LONG: %ld", (int64_t)cur->value->value.num);
            break;
          case ULONG_INIT:
            printf("ULONG: %lu", (uint64_t)cur->value->value.num);
            break;
          case ZERO_INIT:
            printf("ZERO: %lu", (uint64_t)cur->value->value.num);
            break;
          case STRING_INIT:
            printf("STRING: ");
            print_slice_with_escapes(cur->value->value.string);
            break;
          case POINTER_INIT:
            printf("POINTER: %.*s", (int)cur->value->value.pointer->len, cur->value->value.pointer->start);
            break;
          default:
            printf("Unknown Init Type");
            break;
        }
        printf("] ");
      }
      printf("\n");
      break;
    default:
      printf("Unknown Init Type\n");
      break;
  }
}

// Literal types for constant evaluation of literals that have not been type
// checked yet (static initializers are evaluated before typecheck_init runs).
static struct Type kConstLongType = { .type = LONG_TYPE };
static struct Type kConstULongType = { .type = ULONG_TYPE };

// Type an expression in place if no earlier pass has. Static initializers reach
// eval_const before typecheck_init, so subexpressions may still be untyped;
// type checking is idempotent on already-typed trees.
static bool ensure_typed(struct Expr* expr) {
  return expr->value_type != NULL || typecheck_expr(expr);
}

// Evaluate an integer constant expression (C11 6.6). On success *out_value
// holds the value normalized to *out_type (see const_eval.h). Returns false for
// anything that is not an integer constant expression and for operations C
// leaves undefined (division by zero, INT_MIN / -1, out-of-range shifts).
static bool eval_const_typed(struct Expr* expr, uint64_t* out_value, struct Type** out_type) {
  if (expr == NULL) {
    return false;
  }
  switch (expr->type) {
    case LIT: {
      struct LitExpr* lit_expr = &expr->expr.lit_expr;
      switch (lit_expr->type) {
        case INT_CONST:
          *out_type = &kIntType;
          return const_normalize((uint64_t)lit_expr->value.int_val, &kIntType, out_value);
        case UINT_CONST:
          *out_type = &kUIntType;
          return const_normalize(lit_expr->value.uint_val, &kUIntType, out_value);
        case LONG_CONST:
          *out_type = &kConstLongType;
          return const_normalize((uint64_t)lit_expr->value.long_val, &kConstLongType, out_value);
        case ULONG_CONST:
          *out_type = &kConstULongType;
          return const_normalize(lit_expr->value.ulong_val, &kConstULongType, out_value);
        default:
          return false;
      }
    }
    case CAST: {
      // An integer conversion keeps the low bits and re-extends them for the
      // target type, which is exactly normalization to the target.
      struct CastExpr* cast_expr = &expr->expr.cast_expr;
      uint64_t inner_value;
      struct Type* inner_type;
      if (!eval_const_typed(cast_expr->expr, &inner_value, &inner_type)) {
        return false;
      }
      *out_type = cast_expr->target;
      return const_normalize(inner_value, cast_expr->target, out_value);
    }
    case UNARY: {
      if (!ensure_typed(expr)) {
        return false;
      }
      struct UnaryExpr* unary_expr = &expr->expr.un_expr;
      uint64_t operand;
      struct Type* operand_type;
      if (!eval_const_typed(unary_expr->expr, &operand, &operand_type)) {
        return false;
      }
      // `!` tests the operand at its own type; the others compute in the
      // (promoted) result type.
      struct Type* eval_type = unary_expr->op == BOOL_NOT ? operand_type : expr->value_type;
      *out_type = expr->value_type;
      return const_eval_unary(unary_expr->op, operand, eval_type, out_value) == CONST_EVAL_OK;
    }
    case BINARY: {
      if (!ensure_typed(expr)) {
        return false;
      }
      struct BinaryExpr* bin_expr = &expr->expr.bin_expr;
      // A constant expression has no comma operator in a part that is
      // evaluated (C11 6.6p3). One in a part that is not, as in
      // `1 ? 2 : (3, 4)` or `sizeof((3, 4))`, is never reached here.
      if (bin_expr->op == COMMA_OP) {
        return false;
      }
      uint64_t left;
      uint64_t right;
      struct Type* left_type;
      struct Type* right_type;
      *out_type = expr->value_type;
      if (!eval_const_typed(bin_expr->left, &left, &left_type)) {
        return false;
      }

      // && and || short-circuit: an operand that is not evaluated need not be
      // constant-evaluable (C11 6.6p3), e.g. `0 && 1 / 0`.
      if (bin_expr->op == BOOL_AND || bin_expr->op == BOOL_OR) {
        bool left_true = left != 0;
        if (left_true == (bin_expr->op == BOOL_OR)) {
          *out_value = left_true;
          return true;
        }
        if (!eval_const_typed(bin_expr->right, &right, &right_type)) {
          return false;
        }
        *out_value = right != 0;
        return true;
      }

      if (!eval_const_typed(bin_expr->right, &right, &right_type)) {
        return false;
      }

      // Comparisons take their signedness from the (converted) operand type,
      // not from the int result.
      enum TACCondition cond;
      if (binop_condition(bin_expr->op, left_type, &cond)) {
        bool holds;
        if (const_eval_condition(cond, left, left_type, right, right_type, &holds) !=
            CONST_EVAL_OK) {
          return false;
        }
        *out_value = holds;
        return true;
      }

      enum ALUOp alu_op;
      if (!binop_alu_op(bin_expr->op, expr->value_type, &alu_op)) {
        return false;
      }
      return const_eval_alu(alu_op, left, left_type, right, right_type, expr->value_type,
                            out_value) == CONST_EVAL_OK;
    }
    case SIZEOF_EXPR: {
      struct Expr* inner = expr->expr.sizeof_expr.expr;
      if (inner == NULL || !ensure_typed(inner) || !ensure_typed(expr) ||
          !is_complete_type(inner->value_type)) {
        return false;
      }
      *out_type = expr->value_type;
      return const_normalize((uint64_t)get_type_size(inner->value_type), expr->value_type,
                             out_value);
    }
    case SIZEOF_T_EXPR: {
      struct Type* type = expr->expr.sizeof_t_expr.type;
      if (type == NULL || !is_complete_type(type) || !ensure_typed(expr)) {
        return false;
      }
      *out_type = expr->value_type;
      return const_normalize((uint64_t)get_type_size(type), expr->value_type, out_value);
    }
    case CONDITIONAL: {
      // Typing first converts both arms to their common type.
      if (!ensure_typed(expr)) {
        return false;
      }
      struct ConditionalExpr* cond_expr = &expr->expr.conditional_expr;
      uint64_t cond_value;
      struct Type* cond_type;
      if (!eval_const_typed(cond_expr->condition, &cond_value, &cond_type)) {
        return false;
      }
      struct Type* arm_type;
      uint64_t arm_value;
      if (!eval_const_typed(cond_value != 0 ? cond_expr->left : cond_expr->right,
                            &arm_value, &arm_type)) {
        return false;
      }
      *out_type = expr->value_type;
      return const_normalize(arm_value, expr->value_type, out_value);
    }
    default:
      return false;
  }
}

// Evaluate an integer constant expression; see eval_const_typed.
bool eval_const(struct Expr* expr, uint64_t* out_value) {
  struct Type* type;
  return eval_const_typed(expr, out_value, &type);
}

// Return whether an initializer can be evaluated as a static constant.
struct InitList* is_init_const(struct Type* type, struct Initializer* init) {
  switch (init->init_type){
    case SINGLE_INIT: {
      if (init->init.single_init->type == STRING) {
        struct StringExpr* str_expr = &init->init.single_init->expr.string_expr;

        struct InitList* init_list = arena_alloc(sizeof(struct InitList));
        init_list->next = NULL;
        init_list->value = arena_alloc(sizeof(struct StaticInit));
        init_list->value->int_type = STRING_INIT;
        init_list->value->value.string = str_expr->string;

        // type can be either char* or array of chars
        if (type->type == POINTER_TYPE && type->type_data.pointer_type.referenced_type->type == CHAR_TYPE) {
          // pointer to char

          struct Slice name_slice = {"string.label", 12};
          struct Slice* string_label = make_unique(&name_slice, NULL);

          struct Type* arr_type = alloc_type(ARRAY_TYPE);
          arr_type->type_data.array_type.size = str_expr->string->len + 1; // include null terminator
          arr_type->type_data.array_type.element_type = &kCharType;

          struct IdentAttr* const_attr = arena_alloc(sizeof(struct IdentAttr));
          const_attr->attr_type = CONST_ATTR;
          const_attr->is_defined = true;
          const_attr->storage = STATIC;
          const_attr->init.init_type = INITIAL;
          // Pad string literals with an explicit zero init to include the null terminator.
          size_t array_size = arr_type->type_data.array_type.size;
          size_t element_size = get_type_size(arr_type->type_data.array_type.element_type);
          if (str_expr->string->len < array_size) {
            struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
            pad_node->value = arena_alloc(sizeof(struct StaticInit));
            pad_node->value->int_type = ZERO_INIT;
            pad_node->value->value.num = (array_size - str_expr->string->len) * element_size;
            pad_node->next = NULL;
            init_list->next = pad_node;
          }
          const_attr->init.init_list = init_list;

          // add string label to symbol table
          symbol_table_insert(global_symbol_table, string_label, arr_type, const_attr);

          // return pointer init to string label
          struct InitList* pointer_init = arena_alloc(sizeof(struct InitList));
          pointer_init->next = NULL;
          pointer_init->value = arena_alloc(sizeof(struct StaticInit));
          pointer_init->value->int_type = POINTER_INIT;
          pointer_init->value->value.pointer = string_label;

          return pointer_init;
        } else if (type->type == ARRAY_TYPE &&
                   is_char_type(type->type_data.array_type.element_type)) {
          // array of char-like elements

          // ensure array is large enough
          size_t array_size = type->type_data.array_type.size;
          if (str_expr->string->len > array_size) {
            type_error_at(init->init.single_init->loc, "string literal initializer too large for array");
            return NULL;
          }

          // append a zero_init node for padding
          size_t element_size = get_type_size(type->type_data.array_type.element_type);
          if (str_expr->string->len < array_size) {
            struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
            pad_node->value = arena_alloc(sizeof(struct StaticInit));
            pad_node->value->int_type = ZERO_INIT;
            pad_node->value->value.num = (array_size - str_expr->string->len) * element_size;
            pad_node->next = NULL;
            init_list->next = pad_node;
          }

          return init_list;
        } else {
          type_error_at(init->init.single_init->loc, "string literal initializer type mismatch");
          return NULL;
        }
      } else {
        uint64_t const_val;
        if (!eval_const(init->init.single_init, &const_val)) {
          return NULL;
        }
        // The initializer is converted as if by assignment to the object type.
        uint64_t converted;
        if (const_normalize(const_val, type, &converted)) {
          const_val = converted;
        }

        struct InitList* init_list = arena_alloc(sizeof(struct InitList));
        init_list->next = NULL;
        init_list->value = arena_alloc(sizeof(struct StaticInit));
        init_list->value->int_type = get_var_init(type);
        init_list->value->value.num = const_val;
        return init_list; 
      }
    }
    case COMPOUND_INIT: {
      if (type->type == ARRAY_TYPE) {
        // ensure each element is constant
        struct InitList* flattened = NULL;
        struct InitList* flattened_tail = NULL;
        size_t outer_count = 0;
        for (struct InitializerList* cur = init->init.compound_init; cur != NULL; cur = cur->next) {
          struct InitList* inner_init = is_init_const(type->type_data.array_type.element_type, cur->init);
          if (inner_init == NULL) {
            return NULL;
          }

          // append each element to flattened
          for (struct InitList* inner_cur = inner_init; inner_cur != NULL; inner_cur = inner_cur->next) {
            struct InitList* new_node = arena_alloc(sizeof(struct InitList));
            new_node->value = arena_alloc(sizeof(struct StaticInit));
            new_node->value->int_type = inner_cur->value->int_type;
            new_node->value->value = inner_cur->value->value;
            new_node->next = NULL;

            if (flattened == NULL) {
              flattened = new_node;
              flattened_tail = new_node;
            } else {
              flattened_tail->next = new_node;
              flattened_tail = new_node;
            }
          }
          outer_count++;
        }

        // pad to array length
        size_t array_len = type->type_data.array_type.size;
        size_t element_size = get_type_size(type->type_data.array_type.element_type);
        if (outer_count < array_len) {
          // append a zero_init node
          struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
          pad_node->value = arena_alloc(sizeof(struct StaticInit));
          pad_node->value->int_type = ZERO_INIT;
          pad_node->value->value.num = (array_len - outer_count) * element_size;
          pad_node->next = NULL;
          if (flattened == NULL) {
            flattened = pad_node;
          } else {
            flattened_tail->next = pad_node;
          }
        }

        return flattened;
      } else if (type->type == STRUCT_TYPE) {
        if (init->init_type != COMPOUND_INIT) {
          type_error_at(NULL, "expected compound initializer for struct type");
          return NULL;
        }

        struct TypeEntry* struct_entry = type_table_get(global_type_table, type->type_data.struct_type.name);
        if (struct_entry == NULL) {
          type_error_at(NULL, "incomplete struct type in initializer");
          return NULL;
        }

        struct MemberEntry* member = struct_entry->data.struct_entry->members;
        struct InitializerList* init_cur = init->init.compound_init;

        struct InitList* init_list = NULL;
        struct InitList* init_list_tail = NULL;
        size_t offset = 0;
        while (member != NULL && init_cur != NULL) {
          struct InitList* member_init = is_init_const(member->type, init_cur->init);
          if (member_init == NULL) {
            return NULL;
          }

          // add padding if needed
          if (member->offset > offset) {
            struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
            pad_node->value = arena_alloc(sizeof(struct StaticInit));
            pad_node->value->int_type = ZERO_INIT;
            pad_node->value->value.num = member->offset - offset;
            pad_node->next = NULL;

            if (init_list == NULL) {
              init_list = pad_node;
              init_list_tail = pad_node;
            } else {
              init_list_tail->next = pad_node;
              init_list_tail = pad_node;
            }
            offset = member->offset;
          }

          // append member_init to init_list
          struct InitList* more_inits = is_init_const(member->type, init_cur->init);
          if (more_inits == NULL) {
            return NULL;
          }
          if (init_list == NULL) {
            init_list = more_inits;
            init_list_tail = more_inits;
          } else {
            init_list_tail->next = more_inits;
          }
          while (init_list_tail->next != NULL) {
            init_list_tail = init_list_tail->next;
          }
          offset += get_type_size(member->type);

          member = member->next;
          init_cur = init_cur->next;
        }

        if (init_cur != NULL) {
          type_error_at(NULL, "too many initializers for struct type");
          return NULL;
        }

        // add final padding if needed
        size_t struct_size = get_type_size(type);
        if (offset < struct_size) {
          struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
          pad_node->value = arena_alloc(sizeof(struct StaticInit));
          pad_node->value->int_type = ZERO_INIT;
          pad_node->value->value.num = struct_size - offset;
          pad_node->next = NULL;

          if (init_list == NULL) {
            init_list = pad_node;
          } else {
            init_list_tail->next = pad_node;
          }
        }

        return init_list;
      } else if (type->type == UNION_TYPE) {
        if (init->init_type != COMPOUND_INIT) {
          type_error_at(NULL, "expected compound initializer for union type");
          return NULL;
        }

        struct TypeEntry* union_entry = type_table_get(global_type_table, type->type_data.union_type.name);
        if (union_entry == NULL) {
          type_error_at(NULL, "incomplete union type in initializer");
          return NULL;
        }

        // only the first initializer is used for unions
        struct InitializerList* first_init = init->init.compound_init;
        if (first_init == NULL) {
          type_error_at(NULL, "empty initializer for union type");
          return NULL;
        }

        if (first_init->next != NULL) {
          type_error_at(NULL, "too many initializers for union type");
          return NULL;
        }

        struct InitList* union_init = is_init_const(
            union_entry->data.union_entry->members->type, first_init->init);
        if (union_init == NULL) {
          return NULL;
        }

        // pad to union size if needed
        size_t union_size = get_type_size(type);
        size_t init_size = get_type_size(
            union_entry->data.union_entry->members->type);
        if (init_size < union_size) {
          struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
          pad_node->value = arena_alloc(sizeof(struct StaticInit));
          pad_node->value->int_type = ZERO_INIT;
          pad_node->value->value.num = union_size - init_size;
          pad_node->next = NULL;

          struct InitList* cur = union_init;
          while (cur->next != NULL) {
            cur = cur->next;
          }
          cur->next = pad_node;
        }

        return union_init;
      } else {
        // unsupported compound initializer type
        return NULL;
      }
    }
    default:
      return NULL;
  }
}

// Look up a named member in a struct type, including its byte offset.
struct MemberEntry* get_struct_member(struct Type* type, struct Slice* member_name){
  if (type->type != STRUCT_TYPE && type->type != UNION_TYPE){
    return NULL;
  }

  struct TypeEntry* struct_entry = type_table_get(global_type_table, type->type_data.struct_type.name);
  if (struct_entry == NULL){
    return NULL;
  }

  for (struct MemberEntry* member = struct_entry->data.struct_entry->members;
       member != NULL; member = member->next){
    if (compare_slice_to_slice(member->key, member_name)){
      return member;
    }
  }
  return NULL;
}
