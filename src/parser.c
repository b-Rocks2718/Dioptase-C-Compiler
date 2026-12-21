#include <stdbool.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#include "AST.h"
#include "exit_codes.h"
#include "analysis.h"
#include "arena.h"
#include "parser.h"
#include "token.h"
#include "token_array.h"
#include "source_location.h"
#include "slice.h"
#include <sys/types.h>

static struct Token * program;
static size_t prog_size;
static struct Token * current;
// Track the furthest consumed token so backtracking reports a useful error location.
static size_t max_consumed_index;
static bool max_consumed_valid;

// Record the furthest token consumed for error reporting.
static void record_consumed_token(const struct Token* token) {
  size_t index = (size_t)(token - program);
  if (!max_consumed_valid || index > max_consumed_index) {
    max_consumed_index = index;
    max_consumed_valid = true;
  }
}

// Compute a pointer into the source text for error reporting.
// Returns a pointer into the source text or source_text_end().
// source context has been initialized before parsing.
static const char* parser_error_ptr(void) {
  // parse_prog establishes the token-array cursors before any parser helper.
  // The analyzer loses this invariant when it stops inlining recursive parses.
  ANALYSIS_ASSUME(program != NULL && current != NULL);
  if (max_consumed_valid) {
    if (max_consumed_index < prog_size) {
      return program[max_consumed_index].start;
    }
    return source_text_end();
  }
  if ((size_t)(current - program) < prog_size) {
    return current->start;
  }
  return source_text_end();
}

// Set once parse_error_at has reported an error in the current parse_prog
// call. An error ends the parse even when no token is left to stop it.
static bool parse_error_reported;

// Emit a formatted parse error at a source pointer.
// Writes an error message to stdout.
static void parse_error_at(const char* ptr, const char* fmt, ...) {
  parse_error_reported = true;
  struct SourceLocation loc = source_location_from_ptr(ptr);
  const char* filename = source_filename_for_ptr(ptr);
  printf("Parse error at %s:%zu:%zu: ", filename, loc.line, loc.column);
  va_list args;
  va_start(args, fmt);
  vprintf(fmt, args);
  va_end(args);
  printf("\n");
}

// Emit a generic parse error using the current parser location.
// Writes a diagnostic message to stdout.
static void print_error() {
  parse_error_at(parser_error_ptr(), "unexpected token");
}

// Convert one hexadecimal digit into its numeric value.
// Returns 0-15 for hexadecimal digits, or -1 for any other character.
static int hex_digit_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

// Decode a byte-valued \x hexadecimal escape from raw source text.
// On success, writes the byte value to out_value, the number of consumed
// hex digits to consumed_digits, and returns true.
// The compiler treats \x escapes in strings as single-byte
// values and rejects anything above 0xff rather than truncating.
static bool decode_hex_escape(const char* digits, size_t* consumed_digits,
                              unsigned char* out_value) {
  unsigned int value = 0;
  size_t len = 0;
  while (true) {
    int digit = hex_digit_value(digits[len]);
    if (digit < 0) break;

    unsigned int next_value = (value << 4) | (unsigned int)digit;
    if (next_value > 0xff) {
      *consumed_digits = len;
      return false;
    }

    value = next_value;
    len += 1;
  }

  *consumed_digits = len;
  if (len == 0) return false;

  *out_value = (unsigned char)value;
  return true;
}

// Decode an octal escape from its first digit: one to three octal digits
// (C11 6.4.4.4), so `\0` is this escape with one digit and `\0123` is
// `\012` followed by the character '3'. Writes the number of digits consumed
// to consumed_digits and, on success, the value to out_value. Returns false
// for a value that does not fit in a byte (`\400` and up), which is rejected
// like an oversized \x escape rather than truncated.
static bool decode_octal_escape(const char* digits, size_t* consumed_digits,
                                unsigned char* out_value) {
  unsigned int value = 0;
  size_t len = 0;
  while (len < 3 && digits[len] >= '0' && digits[len] <= '7') {
    value = (value << 3) | (unsigned int)(digits[len] - '0');
    len += 1;
  }

  *consumed_digits = len;
  if (len == 0 || value > 0xff) return false;

  *out_value = (unsigned char)value;
  return true;
}

// Allocate a new expression node in the arena.
// Returns an initialized Expr with no type assigned yet.
static struct Expr* alloc_expr(enum ExprType type, const char* loc) {
  struct Expr* expr = arena_alloc(sizeof(struct Expr));
  expr->loc = loc;
  expr->value_type = NULL;
  expr->type = type;
  return expr;
}

// Allocate a new statement node in the arena.
// Returns an initialized Statement node.
static struct Statement* alloc_stmt(enum StatementType type, const char* loc) {
  struct Statement* stmt = arena_alloc(sizeof(struct Statement));
  stmt->loc = loc;
  stmt->type = type;
  return stmt;
}

// Consume a token of the expected type.
// Returns true on match and advances the cursor.
static bool consume(const enum TokenType expected) {
  if (current - program < prog_size && expected == current->type) {
    current++;
    record_consumed_token(current - 1);
    return true;
  } else {
    return false;
  }
}

// Consume a token with associated data and return its variant.
// Returns a pointer to the token variant on success, else NULL.
static union TokenVariant* consume_with_data(const enum TokenType expected) {
  // Same parse_prog cursor invariant as parser_error_ptr; no host/guest change.
  ANALYSIS_ASSUME(program != NULL && current != NULL);
  if (current - program < prog_size && expected == current->type) {
    current++;
    record_consumed_token(current - 1);
    return &((current - 1)->data);
  } else {
    return NULL;
  }
}

// Consume a unary operator token and map it to an UnOp.
// Returns the matching UnOp or 0 if no unary operator matches.
static enum UnOp consume_unary_op(){
  if (consume(TILDE)) return COMPLEMENT;
  if (consume(MINUS)) return NEGATE;
  if (consume(EXCLAMATION)) return BOOL_NOT;
  if (consume(PLUS)) return UNARY_PLUS;
  return 0;
}

// Consume a binary operator token and map it to a BinOp.
// Returns the matching BinOp or 0 if no binary operator matches.
static enum BinOp consume_binary_op(){
  if (consume(PLUS)) return ADD_OP;
  if (consume(MINUS)) return SUB_OP;
  if (consume(ASTERISK)) return MUL_OP;
  if (consume(SLASH)) return DIV_OP;
  if (consume(PERCENT)) return MOD_OP;
  if (consume(AMPERSAND)) return BIT_AND;
  if (consume(PIPE)) return BIT_OR;
  if (consume(CARAT)) return BIT_XOR;
  if (consume(SHIFT_L_TOK)) return BIT_SHL;
  if (consume(SHIFT_R_TOK)) return BIT_SHR;
  if (consume(DOUBLE_AMPERSAND)) return BOOL_AND;
  if (consume(DOUBLE_PIPE)) return BOOL_OR;
  if (consume(DOUBLE_EQUALS)) return BOOL_EQ;
  if (consume(NOT_EQUAL)) return BOOL_NEQ;
  if (consume(LESS_THAN)) return BOOL_LE;
  if (consume(LESS_THAN_EQ)) return BOOL_LEQ;
  if (consume(GREATER_THAN)) return BOOL_GE;
  if (consume(GREATER_THAN_EQ)) return BOOL_GEQ;
  if (consume(EQUALS)) return ASSIGN_OP;
  if (consume(PLUS_EQ)) return PLUS_EQ_OP;
  if (consume(MINUS_EQ)) return MINUS_EQ_OP;
  if (consume(TIMES_EQ)) return MUL_EQ_OP;
  if (consume(DIV_EQ)) return DIV_EQ_OP;
  if (consume(MOD_EQ)) return MOD_EQ_OP;
  if (consume(AND_EQ)) return AND_EQ_OP;
  if (consume(OR_EQ)) return OR_EQ_OP;
  if (consume(XOR_EQ)) return XOR_EQ_OP;
  if (consume(SHL_EQ)) return SHL_EQ_OP;
  if (consume(SHR_EQ)) return SHR_EQ_OP;
  if (consume(QUESTION)) return TERNARY_OP;
  if (consume(COMMA)) return COMMA_OP;
  return 0;
}

// Parse a parenthesized variable expression for ++/-- handling.
// Returns a VAR expression (possibly wrapped in parentheses) or NULL.
struct Expr* parse_paren_var(){
  struct Expr* expr;
  if ((expr = parse_var())) return expr;
  else if (consume(OPEN_P)){
    struct Token* old_current = current - 1;
    struct Expr* inner = parse_paren_var();
    if (inner == NULL) {
      current = old_current;
      return NULL;
    } else if (!consume(CLOSE_P)){
      current = old_current;
      return NULL;
    }
    return inner;
  } else return NULL;
}

// Parse prefix ++/-- by translating to compound assignments.
// Returns an expression node or NULL if no prefix op matches.
struct Expr* parse_pre_op(){
  if (consume(INC_TOK)){
    const char* op_loc = (current - 1)->start;
    struct Expr* inner = parse_factor();
    if (inner == NULL) {
      current--;
      return NULL;
    }
    union ConstVariant const_data = {.int_val = 1};
    struct LitExpr one = {INT_CONST, const_data};
    struct Expr* lit_expr = alloc_expr(LIT, op_loc);
    lit_expr->expr.lit_expr = one;

    struct BinaryExpr add_one = {PLUS_EQ_OP, inner, lit_expr};

    struct Expr* result = alloc_expr(BINARY, op_loc);
    result->expr.bin_expr = add_one;
    return result;
  } else if (consume(DEC_TOK)){
    const char* op_loc = (current - 1)->start;
    struct Expr* inner = parse_factor();
    if (inner == NULL) {
      current--;
      return NULL;
    }
    union ConstVariant const_data = {.int_val = 1};
    struct LitExpr one = {INT_CONST, const_data};
    struct Expr* lit_expr = alloc_expr(LIT, op_loc);
    lit_expr->expr.lit_expr = one;

    struct BinaryExpr sub_one = {MINUS_EQ_OP, inner, lit_expr};

    struct Expr* result = alloc_expr(BINARY, op_loc);
    result->expr.bin_expr = sub_one;
    return result;
  } else {
    return NULL;
  }
}

// Parse an identifier expression.
// Returns a VAR expression or NULL if no identifier matches.
struct Expr* parse_var(){
  union TokenVariant* data;
  if ((data = consume_with_data(IDENT))){
    const char* name_loc = (current - 1)->start;
    struct VarExpr var_expr = { data->ident_name };

    struct Expr* expr = alloc_expr(VAR, name_loc);
    expr->expr.var_expr = var_expr;
    return expr;
  } else return NULL;
}

// Parse a single type specifier token.
// Returns the parsed TypeSpecifier or 0 if none matched.
struct TypeSpecifier parse_type_spec(){
  if (consume(INT_TOK)) {
    struct TypeSpecifier spec = { INT_SPEC, NULL };
    return spec;
  }
  if (consume(SIGNED_TOK)) {
    struct TypeSpecifier spec = { SIGNED_SPEC, NULL };
    return spec;
  }
  if (consume(UNSIGNED_TOK)) {
    struct TypeSpecifier spec = { UNSIGNED_SPEC, NULL };
    return spec;
  }
  if (consume(LONG_TOK)) {
    struct TypeSpecifier spec = { LONG_SPEC, NULL };
    return spec;
  }
  if (consume(SHORT_TOK)) {
    struct TypeSpecifier spec = { SHORT_SPEC, NULL };
    return spec;
  }
  if (consume(CHAR_TOK)) {
    struct TypeSpecifier spec = { CHAR_SPEC, NULL };
    return spec;
  }
  if (consume(VOID_TOK)) {
    struct TypeSpecifier spec = { VOID_SPEC, NULL };
    return spec;
  }
  if (consume(STRUCT_TOK)){
    union TokenVariant* data = consume_with_data(IDENT);
    if (data != NULL) {
      struct TypeSpecifier spec = { STRUCT_SPEC, data->ident_name };
      return spec;
    } else {
      parse_error_at(parser_error_ptr(), "expected identifier after 'struct'");
      struct TypeSpecifier spec = { -1, NULL };
      return spec;
    }
  }
  if (consume(UNION_TOK)){
    union TokenVariant* data = consume_with_data(IDENT);
    if (data != NULL) {
      struct TypeSpecifier spec = { UNION_SPEC, data->ident_name };
      return spec;
    } else {
      parse_error_at(parser_error_ptr(), "expected identifier after 'union'");
      struct TypeSpecifier spec = { -1, NULL };
      return spec;
    }
  }
  if (consume(ENUM_TOK)){
    union TokenVariant* data = consume_with_data(IDENT);
    if (data != NULL) {
      struct TypeSpecifier spec = { ENUM_SPEC, data->ident_name };
      return spec;
    } else {
      parse_error_at(parser_error_ptr(), "expected identifier after 'enum'");
      struct TypeSpecifier spec = { -1, NULL };
      return spec;
    }
  }
  if (consume(CONST_TOK)) {
    struct TypeSpecifier spec = { CONST_SPEC, NULL };
    return spec;
  }
  if (consume(VOLATILE_TOK)) {
    struct TypeSpecifier spec = { VOLATILE_SPEC, NULL };
    return spec;
  }
  if (consume(RESTRICT_TOK)) {
    struct TypeSpecifier spec = { RESTRICT_SPEC, NULL };
    return spec;
  }
  else {
    struct TypeSpecifier spec = { -1, NULL };
    return spec;
  }
}

// Parse a list of type specifiers.
// Returns a linked list of TypeSpecList nodes or NULL.
struct TypeSpecList* parse_type_specs(){
  struct TypeSpecifier spec = parse_type_spec();
  if (spec.type == -1) return NULL;
  struct TypeSpecList* specs = arena_alloc(sizeof(struct TypeSpecList));
  specs->spec = spec;
  specs->next = parse_type_specs();
  return specs;
}

// Test whether a type specifier list contains a specific specifier.
// Returns true if spec is present.
struct TypeSpecifier* spec_list_contains(struct TypeSpecList* types, enum TypeSpecifierType spec){
  if (types->spec.type == spec) return &types->spec;
  else if (types->next == NULL) return NULL;
  else return spec_list_contains(types->next, spec);
}

// Detect duplicate or contradictory type specifiers in a list.
// Returns true if the specifier list is valid.
bool spec_list_valid(struct TypeSpecList* types){
  unsigned num_ints = 0;
  unsigned num_unsigneds = 0;
  unsigned num_signeds = 0;
  unsigned num_longs = 0;
  unsigned num_shorts = 0;
  unsigned num_chars = 0;
  unsigned num_voids = 0;
  unsigned num_structs = 0;
  unsigned num_unions = 0;
  unsigned num_enums = 0;
  struct TypeSpecList* cur = types;
  while (cur != NULL){
    switch (cur->spec.type){
      case INT_SPEC:
        num_ints++;
        break;
      case UNSIGNED_SPEC:
        num_unsigneds++;
        break;
      case SIGNED_SPEC:
        num_signeds++;
        break;
      case LONG_SPEC:
        num_longs++;
        break;
      case SHORT_SPEC:
        num_shorts++;
        break;
      case CHAR_SPEC:
        num_chars++;
        break;
      case VOID_SPEC:
        num_voids++;
        break;
      case STRUCT_SPEC:
        num_structs++;
        break;
      case UNION_SPEC:
        num_unions++;
        break;
      case ENUM_SPEC:
        num_enums++;
        break;
      case CONST_SPEC:
      case VOLATILE_SPEC:
      case RESTRICT_SPEC:
        // Repeated qualifiers are the same qualifier, not a conflicting specifier.
        break;
      default:
        break;
    }
    cur = cur->next;
  }
  int int_kind_sum = num_ints + num_signeds + 
      num_unsigneds + num_longs + 
      num_shorts + num_chars;

  if (num_ints > 1) return false;
  if (num_unsigneds > 1) return false;
  if (num_signeds > 1) return false;
  if (num_longs > 1) return false;
  if (num_shorts > 1) return false;
  if (num_chars > 1) return false;
  if (num_voids > 1) return false;
  if (num_structs > 1) return false;
  if (num_unions > 1) return false;
  if (num_enums > 1) return false;
  if (num_voids > 0 && int_kind_sum > 0) 
    return false;

  if (num_signeds + num_unsigneds > 1) return false;
  if (num_chars + num_shorts + num_longs > 1) return false;
  if (num_chars + num_ints > 1) return false;

  if (num_structs + num_unions + num_enums > 1) return false;

  if (num_structs > 0 && (num_voids + int_kind_sum) > 0) return false;
  if (num_unions > 0 && (num_voids + int_kind_sum) > 0) return false;
  if (num_enums > 0 && (num_voids + int_kind_sum) > 0) return false;

  return true;
}

// Return whether the specifier list includes a const qualifier.
static bool spec_list_has_const(struct TypeSpecList* types) {
  for (struct TypeSpecList* cur = types; cur != NULL; cur = cur->next) {
    if (cur->spec.type == CONST_SPEC) return true;
  }
  return false;
}

// Return whether the specifier list includes a volatile qualifier.
static bool spec_list_has_volatile(struct TypeSpecList* types) {
  for (struct TypeSpecList* cur = types; cur != NULL; cur = cur->next) {
    if (cur->spec.type == VOLATILE_SPEC) return true;
  }
  return false;
}

// Return whether the specifier list names a type, not only qualifiers.
static bool spec_list_has_base_type(struct TypeSpecList* types) {
  for (struct TypeSpecList* cur = types; cur != NULL; cur = cur->next) {
    if (cur->spec.type != CONST_SPEC && cur->spec.type != VOLATILE_SPEC &&
        cur->spec.type != RESTRICT_SPEC) return true;
  }
  return false;
}

// Apply declaration-specifier const and volatile to a type built from those specifiers.
static struct Type* qualify_type_from_specs(struct Type* type, struct TypeSpecList* types) {
  if (type != NULL) {
    type->is_const = spec_list_has_const(types);
    type->is_volatile = spec_list_has_volatile(types);
  }
  return type;
}

// Convert a parsed type-specifier list into a Type node.
struct Type* type_spec_to_type(struct TypeSpecList* types){
  struct TypeSpecifier* found = NULL;
  if (types == NULL) return NULL;
  else if (spec_list_contains(types, RESTRICT_SPEC) != NULL) {
    // C11 6.7.3p2 permits restrict only on pointers to object types. With no
    // typedef support, the type named by a specifier list is never a pointer.
    // If typedefs are added, a typedef'd pointer type may legally take it here.
    parse_error_at(parser_error_ptr(),
                   "'restrict' can only qualify a pointer; write it after the '*' "
                   "(for example 'int * restrict p')");
    return NULL;
  } else if (!spec_list_valid(types)) {
    parse_error_at(parser_error_ptr(), "invalid type specifiers");
    return NULL;
  } else if (!spec_list_has_base_type(types)) {
    parse_error_at(parser_error_ptr(), "expected a type specifier");
    return NULL;
  } if (spec_list_contains(types, UNSIGNED_SPEC) && spec_list_contains(types, SHORT_SPEC)){
    struct Type* type = alloc_type(USHORT_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, SIGNED_SPEC) && spec_list_contains(types, SHORT_SPEC)){
    struct Type* type = alloc_type(SHORT_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, UNSIGNED_SPEC) && spec_list_contains(types, LONG_SPEC)){
    struct Type* type = alloc_type(ULONG_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, SIGNED_SPEC) && spec_list_contains(types, LONG_SPEC)){
    struct Type* type = alloc_type(LONG_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, SIGNED_SPEC) && spec_list_contains(types, CHAR_SPEC)){
    struct Type* type = alloc_type(SCHAR_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, UNSIGNED_SPEC) && spec_list_contains(types, CHAR_SPEC)){
    struct Type* type = alloc_type(UCHAR_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, CHAR_SPEC)){
    struct Type* type = alloc_type(CHAR_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, SHORT_SPEC)){
    struct Type* type = alloc_type(SHORT_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, LONG_SPEC)){
    struct Type* type = alloc_type(LONG_TYPE);
    return qualify_type_from_specs(type, types);
  } else if (spec_list_contains(types, VOID_SPEC)){
    struct Type* type = alloc_type(VOID_TYPE);
    return qualify_type_from_specs(type, types);
  } else if ((found = spec_list_contains(types, STRUCT_SPEC)) != NULL){
    struct Type* type = alloc_type(STRUCT_TYPE);
    type->type_data.struct_type.name = found->name;
    return qualify_type_from_specs(type, types);
  } else if ((found = spec_list_contains(types, UNION_SPEC)) != NULL){
    struct Type* type = alloc_type(UNION_TYPE);
    type->type_data.union_type.name = found->name;
    return qualify_type_from_specs(type, types);
  } else if ((found = spec_list_contains(types, ENUM_SPEC)) != NULL){
    struct Type* type = alloc_type(ENUM_TYPE);
    type->type_data.enum_type.name = found->name;
    return qualify_type_from_specs(type, types);
  }
  // at this point it must be an int type 
  else if (spec_list_contains(types, UNSIGNED_SPEC)){
    struct Type* type = alloc_type(UINT_TYPE);
    return qualify_type_from_specs(type, types);
  } else {
    struct Type* type = alloc_type(INT_TYPE);
    return qualify_type_from_specs(type, types);
  }
}

// Find out whether an array anywhere in `type` was written without a size
// (ARRAY_SIZE_UNSPECIFIED): in the type itself, in what an array holds or a
// pointer points at, or in a function type's return and parameter types.
static bool type_has_unsized_array(struct Type* type){
  if (type == NULL) return false;
  switch (type->type){
    case ARRAY_TYPE:
      return type->type_data.array_type.size == ARRAY_SIZE_UNSPECIFIED ||
             type_has_unsized_array(type->type_data.array_type.element_type);
    case POINTER_TYPE:
      return type_has_unsized_array(type->type_data.pointer_type.referenced_type);
    case FUN_TYPE: {
      if (type_has_unsized_array(type->type_data.fun_type.return_type)) return true;
      for (struct ParamTypeList* param = type->type_data.fun_type.param_types;
           param != NULL; param = param->next){
        if (type_has_unsized_array(param->type)) return true;
      }
      return false;
    }
    default:
      return false;
  }
}

// Find out whether the array without a size in `type` is one of the type's
// own dimensions, as in `T[3][]`, and not one reached through a pointer or a
// function type, as in `T (*)[]`.
static bool has_unsized_dimension(struct Type* type){
  for (; type != NULL && type->type == ARRAY_TYPE;
       type = type->type_data.array_type.element_type){
    if (type->type_data.array_type.size == ARRAY_SIZE_UNSPECIFIED) return true;
  }
  return false;
}

// The type a parameter declared as an array of T has in C: pointer to T
// (C11 6.7.6.3p7), marked so that the typechecker still holds T to what an
// array's element must be (struct PointerType). Other types are returned as
// they are.
static struct Type* array_param_as_pointer(struct Type* type){
  if (type->type != ARRAY_TYPE) return type;
  struct Type* pointer_type = alloc_type(POINTER_TYPE);
  pointer_type->type_data.pointer_type.referenced_type =
      type->type_data.array_type.element_type;
  pointer_type->type_data.pointer_type.from_array_param = true;
  return pointer_type;
}

// Give a parameter declared as an array without a size, `T name[]`, its
// pointer type (array_param_as_pointer) while it is parsed, since no later
// pass may see an array without a size. Other types are returned as they
// are. An array parameter with a size keeps its array type as a parameter
// object until the typechecker has checked it (decay_param_array_types),
// but every function type lists it as the pointer from the start
// (params_to_types, parse_abstract_params_after_open).
// Only the outermost size may be left out, so `T name[][]` and `T (*name)[]`
// are errors, reported at `loc` with the parameter's name if it has one
// (`name` is NULL otherwise). Returns NULL after reporting.
static struct Type* adjust_unsized_array_param(struct Type* type, struct Slice* name,
                                               const char* loc){
  bool was_array = type->type == ARRAY_TYPE;
  if (was_array && type->type_data.array_type.size == ARRAY_SIZE_UNSPECIFIED){
    type = array_param_as_pointer(type);
  }
  if (type_has_unsized_array(type)){
    int name_len = name != NULL ? (int)name->len : 0;
    const char* name_start = name != NULL ? name->start : "";
    if (was_array && has_unsized_dimension(type->type == POINTER_TYPE
            ? type->type_data.pointer_type.referenced_type : type)){
      parse_error_at(loc,
                     "array parameter%s%.*s%s leaves out a size other than its "
                     "first: only the outermost '[]' of a parameter may be empty",
                     name != NULL ? " '" : "", name_len, name_start,
                     name != NULL ? "'" : "");
    } else {
      parse_error_at(loc,
                     "the type of parameter%s%.*s%s refers to an array without "
                     "a size, as a pointer to 'T[]' does: only a parameter that "
                     "is itself an array may leave its size out, so write the "
                     "size in the brackets",
                     name != NULL ? " '" : "", name_len, name_start,
                     name != NULL ? "'" : "");
    }
    return NULL;
  }
  return type;
}

// Parse a parameter type (base specifiers plus abstract declarator).
// Returns a Type or NULL on failure.
struct Type* parse_param_type(){
  struct TypeSpecList* types = parse_type_specs();
  return type_spec_to_type(types);
}

// Report an array size that was written out but equals the value kept for a
// size left out (ARRAY_SIZE_UNSPECIFIED). It is the largest value a size can
// hold, and no array has that many elements.
static void report_array_size_too_large(const char* loc){
  parse_error_at(loc, "array size is too large: no array can have that many elements");
}

// Parse an integer literal token usable as an array bound.
// Returns true and writes the size on success; false otherwise.
static bool parse_array_size_literal(size_t* size_out){
  union TokenVariant* data = consume_with_data(INT_LIT);
  if (data != NULL){
    *size_out = (size_t)data->int_val;
    return true;
  }
  data = consume_with_data(U_INT_LIT);
  if (data != NULL){
    *size_out = (size_t)data->uint_val;
    return true;
  }
  data = consume_with_data(LONG_LIT);
  if (data != NULL){
    *size_out = (size_t)data->long_val;
    return true;
  }
  data = consume_with_data(U_LONG_LIT);
  if (data != NULL){
    *size_out = (size_t)data->ulong_val;
    return true;
  }
  return false;
}

// Convert an abstract declarator into a concrete type.
// Returns the derived type or NULL on failure.
struct Type* process_abstract_declarator(
    struct AbstractDeclarator* declarator,
    struct Type* base_type);

// Parse parameters for an abstract function declarator.
// Returns true on success and writes the param list (NULL for empty).
static bool parse_abstract_params_after_open(struct ParamTypeList** params_out,
                                             struct Token* rewind_to){
  struct Token* before_void = current;
  if (consume(VOID_TOK)){
    if (consume(CLOSE_P)){
      *params_out = NULL;
      return true;
    }
    current = before_void;
  }
  if (consume(CLOSE_P)){
    *params_out = NULL;
    return true;
  }

  struct ParamTypeList* head = NULL;
  struct ParamTypeList** tail = &head;
  while (true){
    struct Type* base_type = parse_param_type();
    if (base_type == NULL){
      current = rewind_to;
      return false;
    }
    struct AbstractDeclarator* declarator = parse_abstract_declarator();
    if (declarator == NULL){
      current = rewind_to;
      return false;
    }
    struct Type* param_type = process_abstract_declarator(declarator, base_type);
    if (param_type != NULL){
      param_type = adjust_unsized_array_param(param_type, NULL, parser_error_ptr());
    }
    if (param_type == NULL){
      current = rewind_to;
      return false;
    }
    struct ParamTypeList* node = arena_alloc(sizeof(struct ParamTypeList));
    // Top-level const is not part of the function type, only of the parameter object.
    node->type = unqualify_type(array_param_as_pointer(param_type));
    node->next = NULL;
    *tail = node;
    tail = &node->next;
    if (consume(COMMA)) continue;
    if (consume(CLOSE_P)) break;
    current = rewind_to;
    return false;
  }
  *params_out = head;
  return true;
}

// Parse a direct abstract declarator (base or parenthesized).
// Returns an AbstractDeclarator or NULL if absent.
struct AbstractDeclarator* parse_direct_abstract_declarator(){
  struct Token* old_current = current;
  struct AbstractDeclarator* declarator = NULL;

  if (consume(OPEN_P)){
    declarator = parse_abstract_declarator();
    if (declarator == NULL || !consume(CLOSE_P)){
      current = old_current;
      declarator = NULL;
    }
  }

  if (declarator == NULL){
    declarator = arena_alloc(sizeof(struct AbstractDeclarator));
    declarator->type = ABSTRACT_BASE;
  }

  while (true){
    if (consume(OPEN_S)){
      // `[]` leaves the size out; whoever asked for the type decides whether
      // that is allowed (see ARRAY_SIZE_UNSPECIFIED).
      size_t size = ARRAY_SIZE_UNSPECIFIED;
      if (!consume(CLOSE_S)){
        const char* size_loc = parser_error_ptr();
        if (!parse_array_size_literal(&size) || !consume(CLOSE_S)){
          current = old_current;
          return NULL;
        }
        if (size == ARRAY_SIZE_UNSPECIFIED){
          report_array_size_too_large(size_loc);
          current = old_current;
          return NULL;
        }
      }
      struct AbstractDeclarator* array_decl = arena_alloc(sizeof(struct AbstractDeclarator));
      array_decl->type = ABSTRACT_ARRAY;
      struct AbstractArray* array_data = arena_alloc(sizeof(struct AbstractArray));
      array_data->next = declarator;
      array_data->size = size;
      array_decl->data.array_type = array_data;
      declarator = array_decl;
    } else if (consume(OPEN_P)){
      struct ParamTypeList* params = NULL;
      if (!parse_abstract_params_after_open(&params, old_current)){
        return NULL;
      }
      struct AbstractDeclarator* fun_decl = arena_alloc(sizeof(struct AbstractDeclarator));
      fun_decl->type = ABSTRACT_FUNCTION;
      struct AbstractFunction* fun_data = arena_alloc(sizeof(struct AbstractFunction));
      fun_data->next = declarator;
      fun_data->params = params;
      fun_decl->data.function_type = fun_data;
      declarator = fun_decl;
    } else {
      break;
    }
  }

  return declarator;
}

// Parse an abstract declarator (pointer chains).
// Returns an AbstractDeclarator or NULL if absent.
struct AbstractDeclarator* parse_abstract_declarator(){
  struct Token* old_current = current;
  if (consume(ASTERISK)){
    bool is_const = false;
    bool is_volatile = false;
    while (true) {
      if (consume(CONST_TOK)) {
        is_const = true;
        continue;
      }
      if (consume(VOLATILE_TOK)) {
        is_volatile = true;
        continue;
      }
      // restrict is accepted on pointers but deliberately not recorded: it
      // only licenses optimizations, and the optimizer does not use it yet.
      if (consume(RESTRICT_TOK)) {
        continue;
      }
      break;
    }
    struct AbstractDeclarator* declarator = parse_abstract_declarator();
    if (declarator == NULL){
      current = old_current;
      return NULL;
    }
    struct AbstractDeclarator* result = arena_alloc(sizeof(struct AbstractDeclarator));
    result->type = ABSTRACT_POINTER;
    struct AbstractPointer* pointer_data = arena_alloc(sizeof(struct AbstractPointer));
    pointer_data->next = declarator;
    pointer_data->is_const = is_const;
    pointer_data->is_volatile = is_volatile;
    result->data.pointer_type = pointer_data;
    return result;
  }
  struct AbstractDeclarator* declarator = parse_direct_abstract_declarator();
  if (declarator != NULL){
    return declarator;
  } else {
    struct AbstractDeclarator* declarator = arena_alloc(sizeof(struct AbstractDeclarator));
    declarator->type = ABSTRACT_BASE;
    return declarator;
  }
}

// Build an abstract declarator from pointer, array, and function suffixes.
struct Type* process_abstract_declarator(
    struct AbstractDeclarator* declarator, 
    struct Type* base_type){
  struct Type* result;
  switch (declarator->type){
    case ABSTRACT_BASE:
      result = base_type;
      break;
    case ABSTRACT_POINTER:
      struct Type* ptr_type = alloc_type(POINTER_TYPE);
      ptr_type->type_data.pointer_type.referenced_type = base_type;
      ptr_type->is_const = declarator->data.pointer_type->is_const;
      ptr_type->is_volatile = declarator->data.pointer_type->is_volatile;
      result = process_abstract_declarator(declarator->data.pointer_type->next, ptr_type);
      break;
    case ABSTRACT_ARRAY:
      struct Type* arr_type = alloc_type(ARRAY_TYPE);
      arr_type->type_data.array_type.size = declarator->data.array_type->size;
      arr_type->type_data.array_type.element_type = base_type;
      result = process_abstract_declarator(declarator->data.array_type->next, arr_type);
      break;
    case ABSTRACT_FUNCTION:
      if (base_type->type == FUN_TYPE) {
        parse_error_at(parser_error_ptr(), "function cannot return function type");
        return NULL;
      }
      struct Type* fun_type = alloc_type(FUN_TYPE);
      fun_type->type_data.fun_type.return_type = base_type;
      fun_type->type_data.fun_type.param_types = declarator->data.function_type->params;
      result = process_abstract_declarator(declarator->data.function_type->next, fun_type);
      break;
    default:
      result = NULL; // should never happen
  }
  return result;
}

// parse and process a local type (type specifiers + abstract declarator)
// no extern/static storage class specifiers allowed
struct Type* parse_local_type(){
  struct Token* old_current = current;
  struct Type* base_type = parse_param_type();
  if (base_type == NULL){
    current = old_current;
    return NULL;
  }
  struct AbstractDeclarator* declarator = parse_abstract_declarator();
  if (declarator == NULL){
    current = old_current;
    return NULL;
  }

  struct Type* derived_type = process_abstract_declarator(declarator, base_type);
  if (derived_type != NULL && type_has_unsized_array(derived_type)){
    parse_error_at(parser_error_ptr(),
                   "array type without a size in a cast or sizeof: "
                   "a type named here must give every array's size");
    current = old_current;
    return NULL;
  }

  return derived_type;
}

// Parse a cast expression.
// Returns a CAST expression or NULL if the pattern does not match.
struct Expr* parse_cast(){
  struct Token* old_current = current;
  if (!consume(OPEN_P)) return NULL;
  const char* cast_loc = (current - 1)->start;

  struct Type* derived_type = parse_local_type();

  if (!consume(CLOSE_P) || derived_type == NULL){
    current = old_current;
    return NULL;
  }

  struct Expr* expr = parse_factor();
  if (expr == NULL){
    current = old_current;
    return NULL;
  }

  struct CastExpr cast = {derived_type, expr};
  struct Expr* result = alloc_expr(CAST, cast_loc);
  result->expr.cast_expr = cast;
  return result;
}

// Parse a parenthesized expression.
// Returns the inner expression or NULL on failure.
struct Expr* parse_parens(){
  struct Token* old_current = current;
  if (consume(OPEN_P)){
    struct Token* after_paren = current;
    // try to consume stmt expr
    bool success = true;
    struct Block* block = parse_block(&success);
    if (success){
      if (!consume(CLOSE_P)){
        current = after_paren;
        goto consume_expr;
      }
      struct StmtExpr stmt_expr = {block};
      struct Expr* result = alloc_expr(STMT_EXPR, (current - 1)->start);
      result->expr.stmt_expr = stmt_expr;
      return result;
    }
  consume_expr:
    // else consume normal expr
    struct Expr* inner = parse_expr();
    if (inner == NULL) {
      current = old_current;
      return NULL;
    } else if (!consume(CLOSE_P)){
      current = old_current;
      return NULL;
    }
    return inner;
  } else {
    return NULL;
  }
}

// Parse a comma-separated argument list.
// Returns a linked list of ArgList nodes or NULL on failure.
struct ArgList* parse_args(){
  struct Expr* arg;
  struct Token* old_current = current;
  if ((arg = parse_assignment_expr())){
    struct ArgList* args = arena_alloc(sizeof(struct ArgList));
    args->arg = arg;
    if (consume(COMMA)) args->next = parse_args();
    else if (consume(CLOSE_P)) args->next = NULL;
    else {
      current = old_current;
      return NULL;
    }
    return args;
  } else return NULL;
}

// Parse prefix unary operators and address/deref expressions.
// Returns an expression node or NULL if no unary form matches.
struct Expr* parse_unary(){
  enum UnOp op;
  struct Token* old_current = current;
  if ((op = consume_unary_op())){
    const char* op_loc = (current - 1)->start;
    struct Expr* inner = parse_factor();
    if (inner == NULL) {
      // old_current was saved before the operator, so this un-consumes
      // exactly the operator. Backing up further would re-expose an earlier
      // token (e.g. the '(' in "(-)3"), letting the caller re-parse it forever.
      current = old_current;
      return NULL;
    }
    struct UnaryExpr expr = {op, inner};
    struct Expr* result = alloc_expr(UNARY, op_loc);
    result->expr.un_expr = expr;
    return result;
  }

  struct Expr* expr;
  if ((expr = parse_pre_op())){
    return expr;
  } else if (consume(ASTERISK)){ 
    const char* op_loc = (current - 1)->start;
    struct Token* old_current = current - 1;
    struct Expr* inner = parse_factor();
    if (inner == NULL) {
      current = old_current;
      return NULL;
    }
    struct DereferenceExpr expr = {inner};
    struct Expr* result = alloc_expr(DEREFERENCE, op_loc);
    result->expr.deref_expr = expr;
    return result;
  } else if (consume(AMPERSAND)){
    const char* op_loc = (current - 1)->start;
    struct Token* old_current = current - 1;
    struct Expr* inner = parse_factor();
    if (inner == NULL) {
      current = old_current;
      return NULL;
    }
    struct AddrOfExpr expr = {inner};
    struct Expr* result = alloc_expr(ADDR_OF, op_loc);
    result->expr.addr_of_expr = expr;
    return result;
  }
  return NULL;
}

// Parse an integer, character, or floating literal expression.
struct LitExpr parse_lit_expr(void){
  union TokenVariant* data;
  if ((data = consume_with_data(INT_LIT))){
    union ConstVariant const_data = {.int_val = data->int_val};
    struct LitExpr lit_expr = {INT_CONST, const_data};

    return lit_expr;
  } else if ((data = consume_with_data(U_INT_LIT))){
    union ConstVariant const_data = {.uint_val = data->uint_val};
    struct LitExpr lit_expr = {UINT_CONST, const_data};

    return lit_expr;
  } else if ((data = consume_with_data(LONG_LIT))){
    union ConstVariant const_data  = {.long_val = data->long_val};
    struct LitExpr lit_expr = {LONG_CONST, const_data};

    return lit_expr;
  } else if ((data = consume_with_data(U_LONG_LIT))){
    union ConstVariant const_data = {.ulong_val = data->ulong_val};
    struct LitExpr lit_expr = {ULONG_CONST, const_data};

    return lit_expr;
  } else if ((data = consume_with_data(CHAR_LIT))){
    union ConstVariant const_data = {.int_val = data->char_val};
    struct LitExpr lit_expr = {INT_CONST, const_data};

    return lit_expr;
  } else {
    union ConstVariant const_data;
    const_data.int_val = 0;
    struct LitExpr lit_expr = {-1, const_data};
    return lit_expr;
  }
}

// Append a raw string literal slice into an output buffer, honoring escapes.
// Returns the updated out_index after appending the escaped characters.
//
// A bad escape is reported and skipped rather than ending the process:
// parse_error_at marks the parse as failed, so parse_prog returns NULL and the
// driver releases the arena, tokens and source buffers on its usual way out.
// The buffer is sized from the raw slice, so appending less is always in bounds.
static size_t append_escaped_string(char* out, size_t out_index,
                                    const struct Slice* raw) {
  for (size_t i = 0; i < raw->len; i++) {
    if (raw->start[i] == '\\') {
      i++;
      switch (raw->start[i]) {
        case '\'':
          out[out_index++] = '\'';
          break;
        case '\"':
          out[out_index++] = '\"';
          break;
        case '\?':
          out[out_index++] = '\?';
          break;
        case '\\':
          out[out_index++] = '\\';
          break;
        case 'a':
          out[out_index++] = '\a';
          break;
        case 'b':
          out[out_index++] = '\b';
          break;
        case 'f':
          out[out_index++] = '\f';
          break;
        case 'n':
          out[out_index++] = '\n';
          break;
        case 'r':
          out[out_index++] = '\r';
          break;
        case 't':
          out[out_index++] = '\t';
          break;
        case 'v':
          out[out_index++] = '\v';
          break;
        case '0': case '1': case '2': case '3':
        case '4': case '5': case '6': case '7': {
          // The digits end at the slice's end at the latest: the character
          // after a string token's contents is its closing quote.
          size_t digits = 0;
          unsigned char value = 0;
          if (!decode_octal_escape(raw->start + i, &digits, &value)) {
            parse_error_at(raw->start + i, "octal escape exceeds byte value 0377");
          } else {
            out[out_index++] = (char)value;
          }
          // The case label guarantees one digit, so digits is at least 1.
          i += digits - 1;
          break;
        }
        case 'x': {
          size_t digits = 0;
          unsigned char value = 0;
          if (!decode_hex_escape(raw->start + i + 1, &digits, &value)) {
            if (digits == 0) {
              parse_error_at(raw->start + i,
                             "expected at least one hexadecimal digit after \\x");
            } else {
              parse_error_at(raw->start + i + 1 + digits,
                             "hex escape exceeds byte value 0xff");
            }
          } else {
            out[out_index++] = (char)value;
          }
          i += digits;
          break;
        }
        default:
          parse_error_at(raw->start + i, "invalid escape sequence");
          break;
      }
    } else {
      out[out_index++] = raw->start[i];
    }
  }
  return out_index;
}

// Parse a string literal and decode its escape sequences.
struct Expr* parse_string(void){
  union TokenVariant* data;
  if ((data = consume_with_data(STRING_LIT))){
    const char* str_loc = (current - 1)->start;

    size_t total_raw_len = data->string_val->len;
    struct Token* lookahead = current;
    while ((size_t)(lookahead - program) < prog_size &&
           lookahead->type == STRING_LIT) {
      total_raw_len += lookahead->data.string_val->len;
      lookahead++;
    }

    char* escaped_str = arena_alloc(total_raw_len + 1);
    size_t esc_index = 0;
    esc_index = append_escaped_string(escaped_str, esc_index, data->string_val);

    while ((size_t)(current - program) < prog_size &&
           current->type == STRING_LIT) {
      union TokenVariant* next_data = consume_with_data(STRING_LIT);
      esc_index = append_escaped_string(escaped_str, esc_index, next_data->string_val);
    }
    escaped_str[esc_index] = '\0';

    struct Slice* escaped_slice = arena_alloc(sizeof(struct Slice));
    escaped_slice->start = escaped_str;
    escaped_slice->len = esc_index;

    struct StringExpr string_expr = {escaped_slice};

    struct Expr* expr = alloc_expr(STRING, str_loc);
    expr->expr.string_expr = string_expr;
    return expr;
  } else {
    return NULL;
  }
}

// Parse postfix operators such as calls, subscripts, and member access.
struct Expr* parse_postfix() {
  // postfix can be a primary expr followed by
  // function calls, array subscripts, postfix ++/--
  // or struct . and ->
  struct Token* old_current = current;
  struct Expr* expr = parse_primary_expr();
  if (expr == NULL) return NULL;

  while (true){
    if (consume(OPEN_P)){
      const char* call_loc = (current - 1)->start;
      struct ArgList* args;
      if (consume(CLOSE_P)) args = NULL;
      else {
        args = parse_args();
        if (args == NULL){
          current = old_current;
          return NULL;
        }
      }
      struct FunctionCallExpr call = {expr, args};
      struct Expr* new_expr = alloc_expr(FUNCTION_CALL, call_loc);
      new_expr->expr.fun_call_expr = call;
      expr = new_expr;
    } else if (consume(OPEN_S)){
      struct Expr* index = parse_expr();
      if (index == NULL || !consume(CLOSE_S)){
        current = old_current;
        return NULL;
      }
      struct SubscriptExpr subscript_expr = {expr, index};
      struct Expr* new_expr = alloc_expr(SUBSCRIPT, (current - 1)->start);
      new_expr->expr.subscript_expr = subscript_expr;
      expr = new_expr;
    } else if (consume(INC_TOK)) {
      const char* op_loc = (current - 1)->start;
      struct PostAssignExpr add_one = {POST_INC, expr};
      struct Expr* new_expr = alloc_expr(POST_ASSIGN, op_loc);
      new_expr->expr.post_assign_expr = add_one;
      expr = new_expr;
    } else if (consume(DEC_TOK)) {
      const char* op_loc = (current - 1)->start;
      struct PostAssignExpr sub_one = {POST_DEC, expr};
      struct Expr* new_expr = alloc_expr(POST_ASSIGN, op_loc);
      new_expr->expr.post_assign_expr = sub_one;
      expr = new_expr;
    } else if (consume(DOT_TOK)){
      const char* dot_loc = (current - 1)->start;
      struct Token* old_current = current - 1;
      union TokenVariant* data = consume_with_data(IDENT);
      if (data == NULL){
        current = old_current;
        return NULL;
      }
      struct DotExpr member_access = {expr, data->ident_name};
      struct Expr* new_expr = alloc_expr(DOT_EXPR, dot_loc);
      new_expr->expr.dot_expr = member_access;
      expr = new_expr;
    } else if (consume(ARROW_TOK)){
      const char* arrow_loc = (current - 1)->start;
      struct Token* old_current = current - 1;
      union TokenVariant* data = consume_with_data(IDENT);
      if (data == NULL){
        current = old_current;
        return NULL;
      }
      struct ArrowExpr ptr_member_access = {expr, data->ident_name};
      struct Expr* new_expr = alloc_expr(ARROW_EXPR, arrow_loc);
      new_expr->expr.arrow_expr = ptr_member_access;
      expr = new_expr;
    } else {
      break;
    }
  }

  return expr;
}

// Parse a sizeof expression for either a type name or an expression.
struct Expr* parse_sizeof(){
  struct Token* start = current;
  if (!consume(SIZEOF_TOK)) return NULL;
  
  struct Expr* expr = NULL;
  if ((expr = parse_sub_factor())){
    // sizeof (<expr>)
    struct Expr* sizeof_expr = alloc_expr(SIZEOF_EXPR, start->start);
    sizeof_expr->expr.sizeof_expr.expr = expr;
    return sizeof_expr;
  }

  // sizeof (<type>)
  if (!consume(OPEN_P)){
    current = start;
    return NULL;
  }

  // parse type
  struct Type* type = parse_local_type();
  if (type == NULL){
    current = start;
    return NULL;
  }

  if (!consume(CLOSE_P)){
    current = start;
    return NULL;
  }

  struct Expr* sizeof_t_expr = alloc_expr(SIZEOF_T_EXPR, start->start);
  sizeof_t_expr->expr.sizeof_t_expr.type = type;
  return sizeof_t_expr;
}

// Parse a parenthesized or otherwise grouped factor.
struct Expr* parse_sub_factor(){
  // same as factor but without casts
  // used because sizeof accepts this as an argument, but not casts
  struct Expr* expr = NULL;
  if ((expr = parse_unary())) return expr;
  else if ((expr = parse_sizeof())) return expr;
  else if ((expr = parse_postfix())) return expr;
  else return NULL;
}

// Parse a primary expression followed by any postfix operations.
struct Expr* parse_factor(){
  struct Expr* expr = NULL;
  if ((expr = parse_cast())) return expr;
  else return parse_sub_factor();
}

// Parse a primary expression or literal.
// Returns an expression node or NULL if parsing fails.
struct Expr* parse_primary_expr(){
  
  struct LitExpr lit_expr = parse_lit_expr();
  if (lit_expr.type != -1){
    struct Expr* expr = alloc_expr(LIT, (current - 1)->start);
    expr->expr.lit_expr = lit_expr;
    return expr;
  }
  
  struct Expr* expr;
  if ((expr = parse_parens())) return expr;
  else if ((expr = parse_var())) return expr;
  else if ((expr = parse_string())) return expr;
  else return NULL;
}

// Map a binary operator to its precedence level.
// Returns a numeric precedence value (higher binds tighter).
static unsigned get_prec(enum BinOp op){
  switch (op){
    case DIV_OP:
    case MUL_OP:
    case MOD_OP:
      return 60;
    case ADD_OP:
    case SUB_OP:
      return 55;
    case BIT_SHL:
    case BIT_SHR:
      return 50;
    case BOOL_LE:
    case BOOL_GE:
    case BOOL_LEQ:
    case BOOL_GEQ:
      return 45;
    case BOOL_EQ:
    case BOOL_NEQ:
      return 40;
    case BIT_AND:
      return 35;
    case BIT_XOR:
      return 30;
    case BIT_OR:
      return 25;
    case BOOL_AND:
      return 20;
    case BOOL_OR:
      return 15;
    case TERNARY_OP:
      return 10;
    case ASSIGN_OP:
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
      return 5;
    case COMMA_OP:
      return 3;
  }
  return 0;
}

// Parse binary and ternary expressions with Pratt parsing.
// Returns an expression tree or NULL on failure.
struct Expr* parse_bin_expr(unsigned min_prec){
  struct Token* old_current = current;
  struct Expr* lhs = parse_factor();

  if (lhs == NULL) return NULL;

  while (current - program < prog_size){ 
    enum BinOp op = consume_binary_op();

    if (op == 0) {
      return lhs; 
    } 

    const char* op_loc = (current - 1)->start;
    unsigned prec = get_prec(op);

    if (prec < min_prec) {
      current--;
      break; // stop expansion if a lower precedence operator is encountered
    }

    if (op == TERNARY_OP){
      // Ternary is parsed as: lhs ? middle : rhs
      struct Expr* middle = parse_expr();
      if (middle == NULL) {
        current = old_current;
        return NULL;
      }
      if (!consume(COLON)){
        return NULL;
      }
      // RHS binds at the same precedence as the ternary operator.
      struct Expr* rhs = parse_bin_expr(prec);
      if (rhs == NULL) {
        current = old_current;
        return NULL;
      }
      struct ConditionalExpr conditional_expr = {lhs, middle, rhs};
      lhs = alloc_expr(CONDITIONAL, op_loc);
      lhs->expr.conditional_expr = conditional_expr;
      continue;
    }

    // Assignment/compound ops are right-associative, everything else is left-associative.
    unsigned next_prec = (ASSIGN_OP <= op && op <= SHR_EQ_OP) ? prec : prec + 1;
    struct Expr* rhs = parse_bin_expr(next_prec);

    if (rhs == NULL){
      current--;
      return NULL;
    }

    if (op == ASSIGN_OP){
      struct AssignExpr assign_expr = {lhs, rhs};
      lhs = alloc_expr(ASSIGN, op_loc);
      lhs->expr.assign_expr = assign_expr;
    } else {
      struct BinaryExpr bin_expr = {op, lhs, rhs};
      lhs = alloc_expr(BINARY, op_loc);
      lhs->expr.bin_expr = bin_expr;
    }
  }

  return lhs;
}

// Parse a full expression, including comma operators.
// Returns an expression tree or NULL on failure.
struct Expr* parse_expr(){
  return parse_bin_expr(0);
}

// Parse an expression but treats commas as separators.
// Returns an expression tree or NULL on failure.
struct Expr* parse_assignment_expr(){
  return parse_bin_expr(4); // comma has precedence 3
}


// Parse a return statement.
// Returns a RETURN_STMT node or NULL on failure.
struct Statement* parse_return_stmt(){
  struct Token* old_current = current;
  if (!consume(RETURN_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  struct Expr* expr = parse_expr();

  // don't check if expr is NULL, as return may not have an expr

  if (!consume(SEMI)){
    current = old_current;
    return NULL;
  }
  struct ReturnStmt ret_stmt = {expr, NULL};
  struct Statement* result = alloc_stmt(RETURN_STMT, stmt_loc);
  result->statement.ret_stmt = ret_stmt;
  return result;
}

// Parse an expression statement.
// Returns an EXPR_STMT node or NULL on failure.
struct Statement* parse_expr_stmt(){
  struct Token* old_current = current;
  struct Expr* expr = parse_expr();
  if (expr == NULL) return NULL;
  if (!consume(SEMI)){
    current = old_current;
    return NULL;
  }
  struct ExprStmt expr_stmt = {expr};
  struct Statement* result = alloc_stmt(EXPR_STMT, expr->loc);
  result->statement.expr_stmt = expr_stmt;
  return result;
}

// Parse an if/else statement.
// Returns an IF_STMT node or NULL on failure.
struct Statement* parse_if_stmt(){
  struct Token* old_current = current;
  if (!consume(IF_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(OPEN_P)){
    current = old_current;
    return NULL;
  }
  struct Expr* condition = parse_expr();
  if (condition == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(CLOSE_P)) {
    current = old_current;
    return NULL;
  }
  struct Statement* left = parse_statement();
  if (left == NULL) {
    current = old_current;
    return NULL;
  }
  struct IfStmt if_stmt = {condition, left, NULL};
  struct Statement* result = alloc_stmt(IF_STMT, stmt_loc);
  result->statement.if_stmt = if_stmt;
  old_current = current;
  if (consume(ELSE_TOK)){
    struct Statement* right = parse_statement();
    if (right == NULL){
      current = old_current;
      return NULL;
    } else {
      result->statement.if_stmt.else_stmt = right;
    }
  }
  return result;
}

// Parse a user-defined label statement.
// Returns a LABELED_STMT node or NULL on failure.
struct Statement* parse_labeled_stmt(){
  struct Token* old_current = current;
  union TokenVariant* data = consume_with_data(IDENT);
  if (data == NULL) return NULL;
  const char* stmt_loc = (current - 1)->start;
  struct Slice* label = data->ident_name;
  if (!consume(COLON)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }

  struct LabeledStmt labeled_stmt = {label, stmt};
  struct Statement* result = alloc_stmt(LABELED_STMT, stmt_loc);
  result->statement.labeled_stmt = labeled_stmt;
  return result;
}

// Parse a goto statement.
// Returns a GOTO_STMT node or NULL on failure.
struct Statement* parse_goto_stmt(){
  struct Token* old_current = current;
  if (!consume(GOTO_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  union TokenVariant* data;
  if ((data = consume_with_data(IDENT)) && consume(SEMI)){
    struct GotoStmt goto_stmt = { data->ident_name };

    struct Statement* result = alloc_stmt(GOTO_STMT, stmt_loc);
    result->statement.goto_stmt = goto_stmt;
    return result;
  } else {
    current = old_current;
    return NULL; 
  }
}

// Allocate a single-node block list holding one item.
static struct Block* alloc_block_node(struct BlockItem* item){
  struct Block* block = arena_alloc(sizeof(struct Block));
  block->item = item;
  block->idents = NULL;
  block->next = NULL;
  return block;
}

// Convert a declaration list into a chain of DCLR_ITEM block nodes, one per
// declaration. The last node is returned through *tail_out.
static struct Block* dclr_list_to_block_items(struct DeclarationList* dclrs,
                                              struct Block** tail_out){
  struct Block* head = NULL;
  struct Block** link = &head;
  struct Block* tail = NULL;
  for (struct DeclarationList* node = dclrs; node != NULL; node = node->next){
    struct BlockItem* item = arena_alloc(sizeof(struct BlockItem));
    item->type = DCLR_ITEM;
    item->item.dclr = &node->dclr;
    tail = alloc_block_node(item);
    *link = tail;
    link = &tail->next;
  }
  *tail_out = tail;
  return head;
}

// Block items are either a statement or a declaration.
// A declaration with several declarators (`int a, b;`) expands into one
// DCLR_ITEM per declarator, so the result is a chain of Block nodes.
// Returns the chain head (its last node through *tail_out) or NULL on failure.
static struct Block* parse_block_item(struct Block** tail_out){
  struct Statement* stmt = parse_statement();
  if (stmt != NULL){
    struct BlockItem* item = arena_alloc(sizeof(struct BlockItem));
    item->type = STMT_ITEM;
    item->item.stmt = stmt;
    *tail_out = alloc_block_node(item);
    return *tail_out;
  }
  struct DeclarationList* dclrs = parse_declaration();
  if (dclrs != NULL){
    return dclr_list_to_block_items(dclrs, tail_out);
  }
  return NULL; 
}

// Parse a { ... } block into a linked list of items.
// Parse a sequence of block items until a closing brace.
// Returns a linked list of Block nodes or NULL.
struct Block* parse_block(bool* success){
  *success = true;
  struct Token* old_current = current;

  if (!consume(OPEN_B)) {
    *success = false;
    return NULL;
  }

  struct Block* block = NULL;
  struct Block** link = &block;
  struct Block* items;
  struct Block* items_tail;
  while ((items = parse_block_item(&items_tail)) != NULL){
    *link = items;
    link = &items_tail->next;
  }

  if (!consume(CLOSE_B)){
    current = old_current;
    *success = false;
    return NULL;
  }
  return block;
}

// Parse a compound statement (block).
// Returns a COMPOUND_STMT node or NULL on failure.
struct Statement* parse_compound_stmt(){
  bool success;
  if ((size_t)(current - program) >= prog_size || current->type != OPEN_B) {
    return NULL;
  }
  const char* stmt_loc = current->start;
  // output parameter because returning NULL could mean failure or empty block
  struct Block* block = parse_block(&success);
  if (!success) return NULL;
  struct CompoundStmt compound_stmt = { block };
  struct Statement* result = alloc_stmt(COMPOUND_STMT, stmt_loc);
  result->statement.compound_stmt = compound_stmt;
  return result;
}

// Parse a break statement.
// Returns a BREAK_STMT node or NULL on failure.
struct Statement* parse_break_stmt(){
  struct Token* old_current = current;
  if (!consume(BREAK_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(SEMI)) {
    current = old_current;
    return NULL;
  }
  struct BreakStmt break_stmt = {NULL};
  struct Statement* result = alloc_stmt(BREAK_STMT, stmt_loc);
  result->statement.break_stmt = break_stmt;
  return result;
}

// Parse a continue statement.
// Returns a CONTINUE_STMT node or NULL on failure.
struct Statement* parse_continue_stmt(){
  struct Token* old_current = current;
  if (!consume(CONTINUE_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(SEMI)) {
    current = old_current;
    return NULL;
  }
  struct ContinueStmt continue_stmt = {NULL};
  struct Statement* result = alloc_stmt(CONTINUE_STMT, stmt_loc);
  result->statement.continue_stmt = continue_stmt;
  return result;
}

// Parse a while loop.
// Returns a WHILE_STMT node or NULL on failure.
struct Statement* parse_while_stmt(){
  struct Token* old_current = current;
  if (!consume(WHILE_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(OPEN_P)){
    current = old_current;
    return NULL;
  }
  struct Expr* condition = parse_expr();
  if (condition == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(CLOSE_P)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }

  struct WhileStmt while_stmt = {condition, stmt, NULL};
  struct Statement* result = alloc_stmt(WHILE_STMT, stmt_loc);
  result->statement.while_stmt = while_stmt;
  return result;
}

// Parse a do-while loop.
// Returns a DO_WHILE_STMT node or NULL on failure.
struct Statement* parse_do_while_stmt(){
  struct Token* old_current = current;
  if (!consume(DO_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(WHILE_TOK)){
    current = old_current;
    return NULL;
  }
  if (!consume(OPEN_P)){
    current = old_current;
    return NULL;
  }
  struct Expr* condition = parse_expr();
  if (condition == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(CLOSE_P) || !consume(SEMI)){
    current = old_current;
    return NULL;
  }

  struct DoWhileStmt do_while_stmt = {stmt, condition, NULL};
  struct Statement* result = alloc_stmt(DO_WHILE_STMT, stmt_loc);
  result->statement.do_while_stmt = do_while_stmt;
  return result;
}

// Return whether the token sequence begins a declaration type specifier.
bool is_type_specifier(enum TokenType type){
  switch (current->type) {
    case INT_TOK:
    case SIGNED_TOK:
    case UNSIGNED_TOK:
    case LONG_TOK:
    case SHORT_TOK:
    case CHAR_TOK:
    case STATIC_TOK:
    case EXTERN_TOK:
    case VOID_TOK:
    case STRUCT_TOK:
    case UNION_TOK:
    case ENUM_TOK:
    case CONST_TOK:
    case VOLATILE_TOK:
    case RESTRICT_TOK:
    case INLINE_TOK:
      return true;
    default:
      return false;
  }
}

static bool merge_cleanup_attrs(struct VarAttributes** attrs,
                                struct VarAttributes* new_attrs);
static struct DeclarationList* parse_init_declarator_list(
    struct Type* base_type, enum StorageClass storage, bool is_inline,
    struct VarAttributes* spec_attrs, bool allow_functions,
    const char* context, struct Token* old_current);

// Parse the declaration form of a for-loop initializer, including its ';'.
// Returns one VAR_DCLR per declarator, or NULL (cursor restored) if the
// initializer is not a variable declaration. Storage classes are accepted
// here and rejected by typechecking.
static struct DeclarationList* parse_for_dclr(){
  struct Token* old_current = current;
  if ((size_t)(current - program) >= prog_size) {
    return NULL;
  }

  // check for attributes
  struct VarAttributes* attrs = NULL;
  if ((attrs = parse_var_attributes()) == NULL) return NULL; // possible attribute location 1

  if (!is_type_specifier(current->type)) {
    return NULL;
  }

  struct Type* base_type = NULL;
  enum StorageClass storage = NONE;
  bool is_inline = false;
  parse_type_and_storage_class(&base_type, &storage, &is_inline);
  if (base_type == NULL) {
    current = old_current;
    return NULL;
  }

  struct VarAttributes* new_attrs = NULL;
  if ((new_attrs = parse_var_attributes()) == NULL) return NULL; // possible attribute location 2
  if (!merge_cleanup_attrs(&attrs, new_attrs)) return NULL;

  return parse_init_declarator_list(base_type, storage, is_inline, attrs, false,
                                    "for-loop initializer", old_current);
}

// Parse for-loop initializer, preferring a declaration when possible.
// Returns a ForInit node or NULL on failure.
static struct ForInit* parse_for_init(){
  struct Token* old_current = current;
  struct DeclarationList* dclrs = parse_for_dclr();
  if (dclrs != NULL){
    // parse_for_dclr only yields VAR_DCLRs.
    struct VarDclrList* vars = NULL;
    struct VarDclrList** link = &vars;
    for (struct DeclarationList* node = dclrs; node != NULL; node = node->next){
      struct VarDclrList* var = arena_alloc(sizeof(struct VarDclrList));
      var->dclr = node->dclr.dclr.var_dclr;
      var->next = NULL;
      *link = var;
      link = &var->next;
    }
    struct ForInit* init = arena_alloc(sizeof(struct ForInit));
    init->type = DCLR_INIT;
    init->init.dclr_init = vars;
    return init;
  } else {
    struct Expr* expr_init = parse_expr();
    if (!consume(SEMI)){
      current = old_current;
      return NULL;
    }
    struct ForInit* init = arena_alloc(sizeof(struct ForInit));
    init->type = EXPR_INIT;
    init->init.expr_init = expr_init;
    return init;
  }
}

// Parse a for loop statement.
// Returns a FOR_STMT node or NULL on failure.
struct Statement* parse_for_stmt(){
  struct Token* old_current = current;
  if (!consume(FOR_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(OPEN_P)){
    current = old_current;
    return NULL;
  }
  struct ForInit* init = parse_for_init();
  if (init == NULL){
    current = old_current;
    return NULL;
  }
  struct Expr* condition = parse_expr();
  if (!consume(SEMI)){
    current = old_current;
    return NULL;
  }
  struct Expr* end = parse_expr();
  if (!consume(CLOSE_P)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }

  struct ForStmt for_stmt = {init, condition, end, stmt, NULL};
  struct Statement* result = alloc_stmt(FOR_STMT, stmt_loc);
  result->statement.for_stmt = for_stmt;
  return result;
}

// Parse a switch statement.
// Returns a SWITCH_STMT node or NULL on failure.
struct Statement* parse_switch_stmt(){
  struct Token* old_current = current;
  if (!consume(SWITCH_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(OPEN_P)){
    current = old_current;
    return NULL;
  }
  struct Expr* condition = parse_expr();
  if (condition == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(CLOSE_P)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }
  struct SwitchStmt switch_stmt = {condition, stmt, NULL, NULL};
  struct Statement* result = alloc_stmt(SWITCH_STMT, stmt_loc);
  result->statement.switch_stmt = switch_stmt;
  return result;
}

// Parse a case label statement.
// Returns a CASE_STMT node or NULL on failure.
struct Statement* parse_case_stmt(){
  struct Token* old_current = current;
  if (!consume(CASE_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  struct Expr* expr = parse_expr();
  if (expr == NULL){
    current = old_current;
    return NULL;
  }
  if (!consume(COLON)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }
  struct CaseStmt case_stmt = {expr, stmt, NULL};
  struct Statement* result = alloc_stmt(CASE_STMT, stmt_loc);
  result->statement.case_stmt = case_stmt;
  return result;
}

// Parse a default label statement.
// Returns a DEFAULT_STMT node or NULL on failure.
struct Statement* parse_default_stmt(){
  struct Token* old_current = current;
  if (!consume(DEFAULT_TOK)) return NULL;
  const char* stmt_loc = (current - 1)->start;
  if (!consume(COLON)){
    current = old_current;
    return NULL;
  }
  struct Statement* stmt = parse_statement();
  if (stmt == NULL){
    current = old_current;
    return NULL;
  }
  struct DefaultStmt default_stmt = {stmt, NULL};
  struct Statement* result = alloc_stmt(DEFAULT_STMT, stmt_loc);
  result->statement.default_stmt = default_stmt;
  return result;
}

// Parse an empty statement.
// Returns a NULL_STMT node or NULL on failure.
struct Statement* parse_null_stmt(){
  if (consume(SEMI)){
    struct NullStmt null_stmt;
    struct Statement* result = alloc_stmt(NULL_STMT, (current - 1)->start);
    result->statement.null_stmt = null_stmt;
    return result;
  } else return NULL;
}

// Statement dispatcher; order matters to resolve ambiguities.
// Parse any statement form.
// Returns a Statement node or NULL on failure.
struct Statement* parse_statement(){
  struct Statement* stmt;
  if ((stmt = parse_return_stmt())) return stmt;
  else if ((stmt = parse_expr_stmt())) return stmt;
  else if ((stmt = parse_if_stmt())) return stmt;
  else if ((stmt = parse_labeled_stmt())) return stmt;
  else if ((stmt = parse_goto_stmt())) return stmt;
  else if ((stmt = parse_compound_stmt())) return stmt;
  else if ((stmt = parse_break_stmt())) return stmt;
  else if ((stmt = parse_continue_stmt())) return stmt;
  else if ((stmt = parse_while_stmt())) return stmt;
  else if ((stmt = parse_do_while_stmt())) return stmt;
  else if ((stmt = parse_for_stmt())) return stmt;
  else if ((stmt = parse_switch_stmt())) return stmt;
  else if ((stmt = parse_case_stmt())) return stmt;
  else if ((stmt = parse_default_stmt())) return stmt;
  else if ((stmt = parse_null_stmt())) return stmt;
  else return NULL;
}

// Parse an initializer without relying on type information.
// Returns an Initializer node or NULL on failure.
// Does not enforce type validity; caller must validate.
static struct Initializer* parse_initializer_any(void) {
  struct Token* old_current = current;

  struct Expr* expr = parse_assignment_expr();
  if (expr != NULL) {
    struct Initializer* init = arena_alloc(sizeof(struct Initializer));
    init->init_type = SINGLE_INIT;
    init->init.single_init = expr;
    init->loc = expr->loc;
    init->type = NULL;
    return init;
  }
  current = old_current;

  if (!consume(OPEN_B)) {
    current = old_current;
    return NULL;
  }

  const char* init_loc = (current - 1)->start;
  struct InitializerList* init_list = NULL;
  struct InitializerList* prev_init = NULL;
  struct Initializer* init = NULL;
  while ((init = parse_initializer_any()) != NULL) {
    struct InitializerList* next_init = arena_alloc(sizeof(struct InitializerList));
    next_init->init = init;
    next_init->next = NULL;
    if (init_list == NULL) {
      init_list = next_init;
    } else {
      prev_init->next = next_init;
    }
    prev_init = next_init;
    if (!consume(COMMA)) break;
  }
  if (init_list == NULL) {
    parse_error_at(init_loc, "initializer list must have at least one element");
    current = old_current;
    return NULL;
  }
  if (!consume(CLOSE_B)) {
    current = old_current;
    return NULL;
  }

  struct Initializer* compound_init = arena_alloc(sizeof(struct Initializer));
  compound_init->init_type = COMPOUND_INIT;
  compound_init->init.compound_init = init_list;
  compound_init->loc = init_loc;
  compound_init->type = NULL;

  return compound_init;
}

// Parse a variable initializer with a known target type.
// Returns an Initializer node or NULL on failure.
struct Initializer* parse_var_init(struct Type* type){
  struct Token* old_current = current;
  struct Initializer* init = parse_initializer_any();
  if (init == NULL) {
    current = old_current;
    return NULL;
  }

  if (init->init_type == COMPOUND_INIT &&
      type->type != ARRAY_TYPE && type->type != STRUCT_TYPE && type->type != UNION_TYPE) {
    parse_error_at(init->loc,
                   "Compound initializers are only supported for array, struct, and union types.");
    current = old_current;
    return NULL;
  }

  init->type = type;
  return init;
}

// Complete the type of a variable declared as an array without a size,
// `T name[] = ...`, from its initializer (C11 6.7.9p22): a brace-enclosed list
// gives one element per item (nested lists are not flattened: an item
// initializes one element), and a string literal gives its characters plus
// the terminating zero. `type` is changed in place, so the initializer, which
// refers to the same type, sees the completed array. Types whose outermost
// array has a size are left alone.
//
// Reports an error and returns false if there is nothing to take the size
// from, or if any other array in the type has no size: only the outermost
// one can be completed this way.
static bool complete_array_from_init(struct Type* type, struct Initializer* init,
                                     enum StorageClass storage, struct Slice* name){
  if (type->type == ARRAY_TYPE &&
      type->type_data.array_type.size == ARRAY_SIZE_UNSPECIFIED){
    if (init == NULL){
      parse_error_at(name->start,
                     "array '%.*s' has no size: write it in the brackets, or give "
                     "the array an initializer to take it from%s",
                     (int)name->len, name->start,
                     storage == EXTERN
                       ? " (an extern declaration of an array needs the size too)"
                       : "");
      return false;
    }
    if (init->init_type == COMPOUND_INIT){
      size_t count = 0;
      for (struct InitializerList* item = init->init.compound_init;
           item != NULL; item = item->next){
        count++;
      }
      type->type_data.array_type.size = count;
    } else if (init->init.single_init->type == STRING){
      // The typechecker rejects a string for an array of anything but chars.
      type->type_data.array_type.size =
          init->init.single_init->expr.string_expr.string->len + 1;
    } else {
      parse_error_at(init->loc,
                     "cannot take the size of array '%.*s' from this initializer: "
                     "expected a brace-enclosed list or, for a char array, a "
                     "string literal",
                     (int)name->len, name->start);
      return false;
    }
  }
  if (type_has_unsized_array(type)){
    if (has_unsized_dimension(type)){
      parse_error_at(name->start,
                     "'%.*s' has an array type that leaves out a size other than "
                     "its first: only the outermost '[]' of an initialized array "
                     "may be empty",
                     (int)name->len, name->start);
    } else {
      parse_error_at(name->start,
                     "the type of '%.*s' refers to an array without a size, as "
                     "a pointer to 'T[]' does: only an initialized array may "
                     "leave its own size out, so write the size in the brackets",
                     (int)name->len, name->start);
    }
    return false;
  }
  return true;
}

// Parse a variable declarator with optional initializer.
// Returns a VariableDclr node or NULL on failure.
struct VariableDclr* parse_var_dclr(struct Type* type, enum StorageClass storage, struct Slice* name){
  struct Token* old_current = current;
  struct Initializer* init = NULL;
  if (consume(EQUALS)) {
    init = parse_var_init(type);
    if (init == NULL){
      current = old_current;
      return NULL;
    }
  }
  if (!complete_array_from_init(type, init, storage, name)){
    current = old_current;
    return NULL;
  }
  struct VariableDclr* var_dclr = arena_alloc(sizeof(struct VariableDclr));
  var_dclr->init = init;
  var_dclr->name = name;
  var_dclr->source_name = name;
  var_dclr->type = type;
  var_dclr->storage = storage;
  var_dclr->attributes.cleanup_func = NULL;
  return var_dclr;
}

// Parse a type or storage-class prefix specifier.
// Returns a DclrPrefix node or NULL if no prefix matches.
struct DclrPrefix* parse_type_or_storage_class(){
  if (consume(STATIC_TOK)){
    struct DclrPrefix* dclr_prefix = arena_alloc(sizeof(struct DclrPrefix));
    dclr_prefix->type = STORAGE_PREFIX;
    dclr_prefix->prefix.storage_class = STATIC;
    return dclr_prefix;
  }
  else if (consume(EXTERN_TOK)){
    struct DclrPrefix* dclr_prefix = arena_alloc(sizeof(struct DclrPrefix));
    dclr_prefix->type = STORAGE_PREFIX;
    dclr_prefix->prefix.storage_class = EXTERN;
    return dclr_prefix;
  }
  else if (consume(INLINE_TOK)){
    struct DclrPrefix* dclr_prefix = arena_alloc(sizeof(struct DclrPrefix));
    dclr_prefix->type = INLINE_PREFIX;
    return dclr_prefix;
  }
  struct TypeSpecifier spec = parse_type_spec();
  if (spec.type != -1){
    struct DclrPrefix* dclr_prefix = arena_alloc(sizeof(struct DclrPrefix));
    dclr_prefix->type = TYPE_PREFIX;
    dclr_prefix->prefix.type_spec = spec;
    return dclr_prefix;
  }
  return NULL;
}

// Collect a sequence of type, storage, and function-specifier keywords.
// `inline` is reported only so callers can reject it on non-functions; it has
// no other effect. Repeating it is permitted (C11 6.7.4p5).
void parse_types_and_storage_classes(struct StorageClassList** storages_result,
                                     struct TypeSpecList** type_specs_result,
                                     bool* is_inline_result){
  struct DclrPrefix* prefix;
  struct TypeSpecList* specs = NULL;
  struct StorageClassList* storages = NULL;
  bool is_inline = false;

  struct TypeSpecList* prev_specs = NULL;
  struct StorageClassList* prev_storages = NULL;
  while ((prefix = parse_type_or_storage_class())){
    switch(prefix->type){
      case STORAGE_PREFIX:
        struct StorageClassList* next_storage = arena_alloc(sizeof(struct StorageClassList));
        next_storage->spec = prefix->prefix.storage_class;
        next_storage->next = NULL;
        if (prev_storages != NULL){
          parse_error_at(parser_error_ptr(), "duplicate storage class specifier");
          exit(BCC_EXIT_PARSE);
        } else {
          storages = next_storage;
        }
        prev_storages = next_storage;
        break;
      case TYPE_PREFIX:
        struct TypeSpecList* next_spec = arena_alloc(sizeof(struct TypeSpecList));
        next_spec->spec = prefix->prefix.type_spec;
        next_spec->next = NULL;
        if (prev_specs != NULL){
          prev_specs->next = next_spec;
        } else {
          specs = next_spec;
        }
        prev_specs = next_spec;
        break;
      case INLINE_PREFIX:
        is_inline = true;
        break;
    }
  }
  *storages_result = storages;
  *type_specs_result = specs;
  *is_inline_result = is_inline;
}

// Validate specifiers and build the base type + storage class.
void parse_type_and_storage_class(struct Type** type, enum StorageClass* class,
                                  bool* is_inline){
  struct StorageClassList* storages = NULL;
  struct TypeSpecList* specs = NULL;
  parse_types_and_storage_classes(&storages, &specs, is_inline);

  *class = (storages == NULL) ? NONE : storages->spec;
  *type = type_spec_to_type(specs);
  return;
}

// Parse a declarator (possibly pointer-qualified).
// Recurses on leading '*' to build nested pointer declarators.
// Parse a declarator with possible pointer and function syntax.
// Returns a Declarator node or NULL on failure.
struct Declarator* parse_declarator(){
  struct Token* old_current = current;
  if (consume(ASTERISK)){
    bool is_const = false;
    bool is_volatile = false;
    while (true) {
      if (consume(CONST_TOK)) {
        is_const = true;
        continue;
      }
      if (consume(VOLATILE_TOK)) {
        is_volatile = true;
        continue;
      }
      // restrict is accepted on pointers but deliberately not recorded: it
      // only licenses optimizations, and the optimizer does not use it yet.
      if (consume(RESTRICT_TOK)) {
        continue;
      }
      break;
    }
    struct Declarator* decl = parse_declarator();
    if (decl != NULL){
      struct Declarator* result = arena_alloc(sizeof(struct Declarator));
      result->type = POINTER_DEC;
      result->declarator.pointer_dec.decl = decl;
      result->declarator.pointer_dec.is_const = is_const;
      result->declarator.pointer_dec.is_volatile = is_volatile;
      return result;
    } else {
      current = old_current;
      return NULL;
    }
  }
  return parse_direct_declarator();
}

// Parse an identifier or parenthesized declarator for grouping.
// Parse a simple declarator (identifier or pointer chain).
// Returns a Declarator node or NULL on failure.
struct Declarator* parse_simple_declarator(){
  struct Token* old_current = current;
  union TokenVariant* data = consume_with_data(IDENT);
  if (data != NULL){
    // function or variable name
    struct Declarator* result = arena_alloc(sizeof(struct Declarator));
    result->type = IDENT_DEC;
    result->declarator.ident_dec.name = data->ident_name;
    return result;
  }
  if (consume(OPEN_P)){
    struct Declarator* result = parse_declarator();
    if (result == NULL){
      current = old_current;
      return NULL;
    }
    if (!consume(CLOSE_P)){
      current = old_current;
      return NULL;
    }
    return result;
  } 
  return NULL;
}

// Parse function parameter list into ParamInfo nodes.
// "(void)" and "()" both map to an empty parameter list sentinel.
// Parse a parameter info list for function declarators.
// Returns a linked list of ParamInfoList nodes or NULL.
struct ParamInfoList* parse_params(){
  struct Token* old_current = current;
  if (!consume(OPEN_P)) return NULL;
  struct Token* before_void = current;
  if (consume(VOID_TOK)){
    if (consume(CLOSE_P)){
      struct ParamInfoList* empty = arena_alloc(sizeof(struct ParamInfoList));
      empty->info.type = NULL;
      empty->info.decl.type = IDENT_DEC;
      empty->info.decl.declarator.ident_dec.name = NULL;
      empty->next = NULL;
      return empty;
    } else {
      current = before_void;
      // not the special case, rewind and see if its a real param
    }
  }
  if (consume(CLOSE_P)){
    struct ParamInfoList* empty = arena_alloc(sizeof(struct ParamInfoList));
    empty->info.type = NULL;
    empty->info.decl.type = IDENT_DEC;
    empty->info.decl.declarator.ident_dec.name = NULL;
    empty->next = NULL;
    return empty;
  }
  struct ParamInfoList* head = NULL;
  struct ParamInfoList** tail = &head;
  while (true){
    struct Type* type_ = parse_param_type();
    if (type_ == NULL){
      current = old_current;
      return NULL;
    }
    struct Declarator* declarator = parse_declarator();
    if (declarator == NULL){
      struct AbstractDeclarator* abstract_decl = parse_abstract_declarator();
      if (abstract_decl == NULL){
        current = old_current;
        return NULL;
      }
      struct Type* derived_type = process_abstract_declarator(abstract_decl, type_);
      if (derived_type != NULL){
        derived_type = adjust_unsized_array_param(derived_type, NULL, parser_error_ptr());
      }
      if (derived_type == NULL){
        current = old_current;
        return NULL;
      }
      struct Declarator* abstract_name = arena_alloc(sizeof(struct Declarator));
      abstract_name->type = IDENT_DEC;
      abstract_name->declarator.ident_dec.name = NULL;
      struct ParamInfoList* node = arena_alloc(sizeof(struct ParamInfoList));
      node->info.type = derived_type;
      node->info.decl = *abstract_name;
      node->next = NULL;
      *tail = node;
      tail = &node->next;
      if (consume(COMMA)) continue;
      if (consume(CLOSE_P)) break;
      current = old_current;
      return NULL;
    }
    struct ParamInfoList* node = arena_alloc(sizeof(struct ParamInfoList));
    node->info.type = type_;
    node->info.decl = *declarator;
    node->next = NULL;
    *tail = node;
    tail = &node->next;
    if (consume(COMMA)) continue;
    if (consume(CLOSE_P)) break;
    current = old_current;
    return NULL;
  }
  return head;
}

// Parse direct declarators and wrap in FUN_DEC when params follow.
// Parse a direct declarator (identifier or function declarator).
// Returns a Declarator node or NULL on failure.
struct Declarator* parse_direct_declarator(){
  struct Token* old_current = current;

  struct Declarator* decl = parse_simple_declarator();
  if (decl == NULL) return NULL;
  struct ParamInfoList* params = parse_params();
  if (params != NULL) {
    // function declarator
    struct FunDec fun_dec = {params, decl};
    struct Declarator* result = arena_alloc(sizeof(struct Declarator));
    result->type = FUN_DEC;
    result->declarator.fun_dec = fun_dec;
    return result;
  }

  bool is_array = false;
  size_t* array_sizes = NULL;
  size_t num_array_sizes = 0;
  size_t array_sizes_capacity = 16;
  while (consume(OPEN_S)) {
    is_array = true;
    if (array_sizes == NULL) {
      array_sizes = malloc(sizeof(size_t) * array_sizes_capacity); // initial capacity
    }
    // array declarator
    if (consume(CLOSE_S)) {
      // `[]`: the size is left out. What that means depends on what is being
      // declared, which the caller knows (see ARRAY_SIZE_UNSPECIFIED).
      array_sizes[num_array_sizes++] = ARRAY_SIZE_UNSPECIFIED;
    } else {
      const char* size_loc = parser_error_ptr();
      struct LitExpr size_expr = parse_lit_expr();
      if (size_expr.type == -1 || !consume(CLOSE_S)) {
        // Backtracking abandons the heap-owned dimensions collected so far.
        free(array_sizes);
        current = old_current;
        return NULL;
      }
      if ((size_t)size_expr.value.uint_val == ARRAY_SIZE_UNSPECIFIED) {
        report_array_size_too_large(size_loc);
        free(array_sizes);
        current = old_current;
        return NULL;
      }
      array_sizes[num_array_sizes++] = size_expr.value.uint_val;
    }
    if (num_array_sizes >= array_sizes_capacity) {
      array_sizes_capacity *= 2;
      size_t* new_array = realloc(array_sizes, sizeof(size_t) * array_sizes_capacity);
      array_sizes = new_array;
    }
  }

  if (is_array) {
    // Build array declarators in source order so outer dimensions wrap last.
    for (size_t i = 0; i < num_array_sizes; i++) {
      struct ArrayDec array_dec = {decl, array_sizes[i]};
      struct Declarator* new_decl = arena_alloc(sizeof(struct Declarator));
      new_decl->type = ARRAY_DEC;
      new_decl->declarator.array_dec = array_dec;
      decl = new_decl;
    }
    free(array_sizes);
    return decl;
  }

  // simple declarator
  return decl;
}

// Build parameter types from a function declarator.
// Top-level const and volatile stay on the parameter object and are omitted from the
// function type, so `void f(volatile int)` and `void f(int)` are the same function type.
struct ParamTypeList* params_to_types(struct ParamList* params){
  struct ParamTypeList* head = NULL;
  struct ParamTypeList* tail = head;
  for (struct ParamList* cur = params; cur != NULL; cur = cur->next){
    struct ParamTypeList* node = arena_alloc(sizeof(struct ParamTypeList));
    // An array parameter is a pointer in the function's type, wherever that
    // type appears. The typechecker only reaches the parameters of a function
    // declaration, so without this `int (*fp)(int[4])` kept an array in its
    // type and did not match a function declared `int f(int a[4])`.
    node->type = unqualify_type(array_param_as_pointer(cur->param.type));
    node->next = NULL;
    if (head == NULL) {
      head = node;
      tail = node;
    } else {
      tail->next = node;
      tail = node;
    }
  }
  return head;
}

// Convert a parameter declarator into a VariableDclr entry.
// Returns true on success and updates output pointers.
static bool process_param_info(struct ParamInfo* param, struct Slice** name_out,
                               struct Type** type_out){
  struct ParamList* ignored_params = NULL;
  return process_declarator(&param->decl, param->type, name_out, type_out,
                            &ignored_params);
}

// Convert a parsed parameter list into VariableDclr nodes.
// Returns true on success and builds a ParamList chain.
bool process_params_info(struct ParamInfoList* params, struct ParamList** params_out){
  if (params == NULL){
    *params_out = NULL;
    return true;
  }
  // Sentinel for empty parameter list produced by parse_params().
  if (params->info.type == NULL &&
      params->info.decl.type == IDENT_DEC &&
      params->info.decl.declarator.ident_dec.name == NULL){
    *params_out = NULL;
    return true;
  }
  struct ParamList* head = NULL;
  struct ParamList* tail = head;
  for (struct ParamInfoList* cur = params; cur != NULL; cur = cur->next){
    struct Slice* name = NULL;
    struct Type* type_ = NULL;
    if (!process_param_info(&cur->info, &name, &type_)){
      return false;
    }
    type_ = adjust_unsized_array_param(type_, name,
                                       name != NULL ? name->start : parser_error_ptr());
    if (type_ == NULL){
      return false;
    }
    struct ParamList* node = arena_alloc(sizeof(struct ParamList));
    node->param.name = name;
    node->param.source_name = name;
    node->param.type = type_;
    node->param.init = NULL;
    node->param.storage = NONE;
    node->param.attributes.cleanup_func = NULL;
    node->next = NULL;
    if (head == NULL){
      head = node;
      tail = node;
    } else {
      tail->next = node;
      tail = node;
    }
  }
  *params_out = head;
  return true;
}

// Apply declarator syntax to a base type.
bool process_declarator(struct Declarator* decl, struct Type* base_type,
                        struct Slice** name_out, struct Type** derived_type_out,
                        struct ParamList** params_out){
  switch (decl->type){
    case IDENT_DEC:
      *name_out = decl->declarator.ident_dec.name;
      *derived_type_out = base_type;
      *params_out = NULL;
      return true;
    case POINTER_DEC: {
      // Build a pointer type and recurse inward for further derivations.
      struct Type* ptr_type = alloc_type(POINTER_TYPE);
      ptr_type->is_const = decl->declarator.pointer_dec.is_const;
      ptr_type->is_volatile = decl->declarator.pointer_dec.is_volatile;
      ptr_type->type_data.pointer_type.referenced_type = base_type;
      return process_declarator(decl->declarator.pointer_dec.decl, ptr_type,
                                name_out, derived_type_out, params_out);
    }
    case FUN_DEC: {
      if (base_type->type == FUN_TYPE) {
        parse_error_at(parser_error_ptr(), "function cannot return function type");
        return false;
      }
      // Function declarators only allow identifiers at the core.
      struct Declarator* inner_decl = decl->declarator.fun_dec.decl;
      struct ParamList* params = NULL;
      if (!process_params_info(decl->declarator.fun_dec.params, &params)){
        return false;
      }
      struct Type* fun_type = alloc_type(FUN_TYPE);
      fun_type->type_data.fun_type.return_type = base_type;
      fun_type->type_data.fun_type.param_types = params_to_types(params);
      if (inner_decl->type == IDENT_DEC){
        *name_out = inner_decl->declarator.ident_dec.name;
        *derived_type_out = fun_type;
        *params_out = params;
        return true;
      }
      *params_out = NULL;
      return process_declarator(inner_decl, fun_type,
                                name_out, derived_type_out, params_out);
    }
    case ARRAY_DEC: {
      // Build an array type and recurse inward for further derivations

      struct Type* array_type = alloc_type(ARRAY_TYPE);
      array_type->type_data.array_type.element_type = base_type;
      array_type->type_data.array_type.size = decl->declarator.array_dec.size;
      return process_declarator(decl->declarator.array_dec.decl, array_type,
                                name_out, derived_type_out, params_out);
    }
  }
  return false;
}

// Build a placeholder block for an empty function body.
// Returns a Block containing a NULL_STMT item.
static struct Block* make_empty_block(const char* loc) {
  struct Statement* null_stmt = arena_alloc(sizeof(struct Statement));
  null_stmt->loc = loc;
  null_stmt->type = NULL_STMT;

  struct BlockItem* item = arena_alloc(sizeof(struct BlockItem));
  item->type = STMT_ITEM;
  item->item.stmt = null_stmt;

  struct Block* block = arena_alloc(sizeof(struct Block));
  block->item = item;
  block->next = NULL;
  return block;
}

// Parse the trailing ';' or function body after a declarator.
// Returns a Block pointer for a function body or NULL for a prototype.
struct Block* parse_end_of_func(bool* success){
  bool success2;
  struct Block* body = parse_block(&success2);
  if (success2){
    *success = true;
    if (body == NULL) {
      return make_empty_block(NULL);
    }
    return body;
  }
  if (consume(SEMI)){
    *success = true;
    return NULL;
  }
  *success = false;
  return NULL;
}

// Build a function prototype node (body NULL) from processed declarator parts.
static struct FunctionDclr* build_function_dclr(struct Type* ret_type, enum StorageClass storage,
                                                struct Slice* name, struct ParamList* params){
  struct Type* fun_type = alloc_type(FUN_TYPE);
  fun_type->type_data.fun_type.return_type = ret_type;
  fun_type->type_data.fun_type.param_types = params_to_types(params);
  struct FunctionDclr* result = arena_alloc(sizeof(struct FunctionDclr));
  result->name = name;
  result->params = params;
  result->storage = storage;
  result->type = fun_type;
  result->body = NULL;
  return result;
}

// Parse a function declaration or definition.
// Returns a FunctionDclr node or NULL on failure.
struct FunctionDclr* parse_function(struct Type* ret_type, enum StorageClass storage, 
                                    struct Slice* name, struct ParamList* params){
  struct FunctionDclr* result = build_function_dclr(ret_type, storage, name, params);
  bool success;
  result->body = parse_end_of_func(&success);
  if (!success){
    return NULL;
  }
  return result;
}

// Parse GNU-style variable attributes, including cleanup callbacks.
struct VarAttributes* parse_var_attributes(){
  // only supports __attribute__((cleanup(...))) for now
  struct VarAttributes* attrs = arena_alloc(sizeof(struct VarAttributes));
  if (!consume(ATTRIBUTE_TOK)){
    attrs->cleanup_func = NULL;
    return attrs;
  }

  if (!consume(OPEN_P) || !consume(OPEN_P)){
    parse_error_at(parser_error_ptr(), "expected '((' after 'attribute'");
    return NULL;
  }

  union TokenVariant* data = consume_with_data(IDENT);
  if (data == NULL){
    parse_error_at(parser_error_ptr(), "expected identifier for attribute");
    return NULL;
  }
  if (!compare_slice_to_pointer(data->ident_name, "cleanup")){
    parse_error_at(parser_error_ptr(), "only 'cleanup' attribute is supported");
    return NULL;
  }
  if (!consume(OPEN_P)){
    parse_error_at(parser_error_ptr(), "expected '(' after 'cleanup'");
    return NULL;
  }
  data = consume_with_data(IDENT);
  if (data == NULL){
    parse_error_at(parser_error_ptr(), "expected identifier for cleanup function");
    return NULL;
  }
  attrs->cleanup_func = data->ident_name;

  if (!consume(CLOSE_P) || !consume(CLOSE_P) || !consume(CLOSE_P)){
    parse_error_at(parser_error_ptr(), "expected ')))' after attribute identifier");
    return NULL;
  }

  return attrs;
}

// Parse the fields of a struct or union until its closing brace.
struct MemberDclr* parse_member_declarations(){
  struct MemberDclr* head = NULL;
  struct MemberDclr** tail = &head;
  while (true){
    struct Type* base_type = NULL;
    enum StorageClass storage = NONE;
    bool is_inline = false;
    // Capture the specifiers' start so the inline error points at them.
    const char* member_start =
        (size_t)(current - program) < prog_size ? current->start : parser_error_ptr();
    parse_type_and_storage_class(&base_type, &storage, &is_inline);
    if (base_type == NULL) break;
    if (is_inline){
      parse_error_at(member_start,
                     "'inline' can only be used on function declarations, "
                     "not on a struct or union member");
      return NULL;
    }
    if (storage != NONE){
      parse_error_at(member_start,
                     "struct or union member cannot have a storage class specifier");
      return NULL;
    }

    struct Declarator* declarator = parse_declarator();
    if (declarator == NULL){
      parse_error_at(parser_error_ptr(), "expected member declarator");
      return NULL;
    }

    struct Slice* name = NULL;
    struct Type* decl_type = NULL;
    struct ParamList* params = NULL;
    if (!process_declarator(declarator, base_type, &name, &decl_type, &params)){
      parse_error_at(parser_error_ptr(), "failed to process member declarator");
      return NULL;
    }
    if (decl_type->type == FUN_TYPE){
      parse_error_at(parser_error_ptr(), "member cannot be a function");
      return NULL;
    }
    if (type_has_unsized_array(decl_type)){
      if (has_unsized_dimension(decl_type)){
        parse_error_at(name->start,
                       "member '%.*s' is an array without a size: flexible array "
                       "members are not supported, so write the size in the brackets",
                       (int)name->len, name->start);
      } else {
        parse_error_at(name->start,
                       "the type of member '%.*s' refers to an array without a "
                       "size, as a pointer to 'T[]' does: write the size in the "
                       "brackets",
                       (int)name->len, name->start);
      }
      return NULL;
    }

    if (!consume(SEMI)){
      parse_error_at(parser_error_ptr(), "expected ';' after member declaration");
      return NULL;
    }

    struct MemberDclr* member = arena_alloc(sizeof(struct MemberDclr));
    member->name = name;
    member->type = decl_type;
    member->next = NULL;
    *tail = member;
    tail = &member->next;
  }
  return head;
}

// Parse enumerators and assign implicit values where needed.
struct EnumMemberDclr* parse_enumerator_list(){
  struct EnumMemberDclr* head = NULL;
  struct EnumMemberDclr** tail = &head;
  unsigned enum_value = 0;
  while (true){
    union TokenVariant* data = consume_with_data(IDENT);
    if (data == NULL){
      break;
    }
    if (consume(EQUALS)){
      struct LitExpr value_expr = parse_lit_expr();
      if (value_expr.type == -1){
        parse_error_at(parser_error_ptr(), "expected constant expression for enumerator value");
        return NULL;
      }
      if (value_expr.value.uint_val < enum_value){
        parse_error_at(parser_error_ptr(), "enumerator value must be increasing");
        return NULL;
      }
      enum_value = value_expr.value.uint_val;
    }
    struct EnumMemberDclr* enumerator = arena_alloc(sizeof(struct EnumMemberDclr));
    enumerator->name = data->ident_name;
    enumerator->value = enum_value;
    enumerator->next = NULL;
    *tail = enumerator;
    tail = &enumerator->next;
    enum_value++;

    if (consume(COMMA)) continue;
    break;
  }
  return head;
}

// Combine cleanup attributes from another attribute position into *attrs.
// Returns false (after reporting) if both specify a cleanup function.
static bool merge_cleanup_attrs(struct VarAttributes** attrs,
                                struct VarAttributes* new_attrs){
  if ((*attrs)->cleanup_func != NULL && new_attrs->cleanup_func != NULL){
    parse_error_at(parser_error_ptr(), "cleanup specified multiple times");
    return false;
  }
  if (new_attrs->cleanup_func != NULL){
    *attrs = new_attrs;
  }
  return true;
}

// Give each declarator its own base type node. Later passes mutate types in
// place (e.g. identifier resolution renames struct tags), so declarators of one
// declaration must not share nodes. Specifier-derived base types are always
// leaf nodes, so a shallow copy is a full copy.
static struct Type* copy_base_type(struct Type* base_type){
  struct Type* copy = alloc_type(base_type->type);
  *copy = *base_type;
  return copy;
}

// Parse the comma-separated declarators that follow a declaration's
// specifiers, through the terminating ';' (or a function body).
//
// Each declarator becomes its own Declaration, so `int a, *b = &a;` yields the
// same AST as `int a; int *b = &a;` and later passes need no changes. The
// storage class and spec_attrs (attributes before the declarator) apply to
// every declarator; an attribute after a declarator applies only to it.
//
// With allow_functions, function declarators become prototypes, and the
// first declarator may instead be a function definition, which must then be
// the only declarator. Without it, a function declarator makes the parse fail.
//
// context names the construct in diagnostics. On failure returns NULL with the
// cursor reset to old_current.
static struct DeclarationList* parse_init_declarator_list(
    struct Type* base_type, enum StorageClass storage, bool is_inline,
    struct VarAttributes* spec_attrs, bool allow_functions,
    const char* context, struct Token* old_current){
  struct DeclarationList* head = NULL;
  struct DeclarationList** link = &head;
  bool first = true;
  while (true){
    struct Declarator* declarator = parse_declarator();
    if (declarator == NULL){
      if (first){
        parse_error_at(parser_error_ptr(), "expected declarator after type specifiers");
      } else {
        parse_error_at(parser_error_ptr(), "expected declarator after ',' in %s", context);
      }
      current = old_current;
      return NULL;
    }

    struct VarAttributes* attrs = spec_attrs;
    struct VarAttributes* new_attrs = NULL;
    if ((new_attrs = parse_var_attributes()) == NULL) return NULL; // possible attribute location 3
    if (!merge_cleanup_attrs(&attrs, new_attrs)) return NULL;

    struct Slice* name = NULL;
    struct Type* decl_type = NULL;
    struct ParamList* params = NULL;
    struct Type* declarator_base = first ? base_type : copy_base_type(base_type);
    if (!process_declarator(declarator, declarator_base, &name, &decl_type, &params)){
      current = old_current;
      return NULL;
    }

    struct DeclarationList* node = arena_alloc(sizeof(struct DeclarationList));
    node->next = NULL;
    if (decl_type->type == FUN_TYPE){
      if (!allow_functions){
        current = old_current;
        return NULL;
      }
      struct Type* ret_type = decl_type->type_data.fun_type.return_type;
      // Parameters were dealt with as they were parsed; what is left can
      // only be in the return type, such as a pointer to `T[]`.
      if (type_has_unsized_array(ret_type)){
        parse_error_at(name->start,
                       "the return type of '%.*s' has an array without a size: "
                       "write the size in the brackets",
                       (int)name->len, name->start);
        current = old_current;
        return NULL;
      }
      if (first && (size_t)(current - program) < prog_size && current->type == OPEN_B){
        struct FunctionDclr* fun_dclr = parse_function(ret_type, storage, name, params);
        if (fun_dclr == NULL){
          current = old_current;
          return NULL;
        }
        if ((size_t)(current - program) < prog_size && current->type == COMMA){
          parse_error_at(parser_error_ptr(),
                         "function definition of '%.*s' must be the only declarator in its declaration",
                         (int)name->len, name->start);
          current = old_current;
          return NULL;
        }
        node->dclr.type = FUN_DCLR;
        node->dclr.dclr.fun_dclr = *fun_dclr;
        return node;
      }
      node->dclr.type = FUN_DCLR;
      node->dclr.dclr.fun_dclr = *build_function_dclr(ret_type, storage, name, params);
    } else {
      // C11 6.7.4p1: function specifiers may only appear on functions. This
      // also rejects function pointers such as `inline void (*fp)(void);`.
      if (is_inline){
        parse_error_at(name->start,
                       "'inline' can only be used on function declarations; "
                       "'%.*s' is not a function",
                       (int)name->len, name->start);
        current = old_current;
        return NULL;
      }
      struct VariableDclr* var_dclr = parse_var_dclr(decl_type, storage, name);
      if (var_dclr == NULL){
        current = old_current;
        return NULL;
      }
      var_dclr->attributes = *attrs;
      node->dclr.type = VAR_DCLR;
      node->dclr.dclr.var_dclr = *var_dclr;
    }
    *link = node;
    link = &node->next;
    first = false;

    if (consume(COMMA)) continue;
    if (!consume(SEMI)){
      current = old_current;
      return NULL;
    }
    return head;
  }
}

// Parse a declaration (function, variable, or struct/union/enum tag) at any
// scope. A declaration with several declarators (`int a, b;`) yields one
// Declaration per declarator, linked in source order.
// Returns the list or NULL on failure.
struct DeclarationList* parse_declaration(){
  struct Token* old_current = current;

  struct DeclarationList* result_node = arena_alloc(sizeof(struct DeclarationList));
  result_node->next = NULL;
  struct Declaration* result = &result_node->dclr;

  // check for struct, union, or enum type declaration
  if (consume(STRUCT_TOK)) {
    union TokenVariant* data = consume_with_data(IDENT);
    if (data == NULL){
      parse_error_at(parser_error_ptr(), "expected identifier after 'struct'");
      return NULL;
    }
    result->type = STRUCT_DCLR;
    result->dclr.struct_dclr.name = data->ident_name;
    result->dclr.struct_dclr.members = NULL;

    if (consume(OPEN_B)){
      // parse member declarations
      struct MemberDclr* members = parse_member_declarations();
      if (members == NULL){
        parse_error_at(parser_error_ptr(), "expected at least one struct member declaration");
        return NULL;
      }
      result->dclr.struct_dclr.members = members;

      if (!consume(CLOSE_B)){
        // for now, require at least one member
        parse_error_at(parser_error_ptr(), "expected '}' after struct member declarations");
        return NULL;
      }
    }

    if (!consume(SEMI)){
      // may be a variable declaration of struct type, so don't error yet
      current = old_current;
    } else {
      // type declaration successfully parsed
      return result_node;
    }
  } else if (consume(UNION_TOK)) {
    union TokenVariant* data = consume_with_data(IDENT);
    if (data == NULL){
      parse_error_at(parser_error_ptr(), "expected identifier after 'union'");
      return NULL;
    }
    result->type = UNION_DCLR;
    result->dclr.union_dclr.name = data->ident_name;
    result->dclr.union_dclr.members = NULL;

    if (consume(OPEN_B)){
      // parse member declarations
      struct MemberDclr* members = parse_member_declarations();
      if (members == NULL){
        parse_error_at(parser_error_ptr(), "expected at least one union member declaration");
        return NULL;
      }
      result->dclr.union_dclr.members = members;
      if (!consume(CLOSE_B)){
        // for now, require at least one member
        parse_error_at(parser_error_ptr(), "expected '}' after union member declarations");
        return NULL;
      }
    }

    if (!consume(SEMI)){
      // may be a variable declaration of union type, so don't error yet
      current = old_current;
    } else {
      // type declaration successfully parsed
      return result_node;
    }
  } else if (consume(ENUM_TOK)) {
    union TokenVariant* data = consume_with_data(IDENT);
    if (data == NULL){
      parse_error_at(parser_error_ptr(), "expected identifier after 'enum'");
      return NULL;
    }
    result->type = ENUM_DCLR;
    result->dclr.enum_dclr.name = data->ident_name;
    result->dclr.enum_dclr.members = NULL;

    if (consume(OPEN_B)){
      // require definition for enum

      // parse enumerator list
      struct EnumMemberDclr* enumerators = parse_enumerator_list();
      if (enumerators == NULL){
        parse_error_at(parser_error_ptr(), "expected at least one enumerator");
        return NULL;
      }
      result->dclr.enum_dclr.members = enumerators;
      if (!consume(CLOSE_B)){
        // for now, require at least one enumerator
        parse_error_at(parser_error_ptr(), "expected '}' after enumerator list");
        return NULL;
      }

      if (!consume(SEMI)){
        // may be a variable declaration of enum type, so don't error yet
        current = old_current;
      } else {
        // type declaration successfully parsed
        return result_node;
      } 
    } else {
      current = old_current;
    }
  }

  struct VarAttributes* attrs = NULL;
  if ((attrs = parse_var_attributes()) == NULL) return NULL; // possible attribute location 1
  if ((size_t)(current - program) >= prog_size) return NULL;
  if (!is_type_specifier(current->type)) return NULL;
  
  struct Type* base_type = NULL;
  enum StorageClass storage = NONE;
  bool is_inline = false;
  parse_type_and_storage_class(&base_type, &storage, &is_inline);
  if (base_type == NULL){
    current = old_current;
    return NULL;
  }
  struct VarAttributes* new_attrs = NULL;
  if ((new_attrs = parse_var_attributes()) == NULL) return NULL; // possible attribute location 2
  if (!merge_cleanup_attrs(&attrs, new_attrs)) return NULL;

  return parse_init_declarator_list(base_type, storage, is_inline, attrs, true,
                                    "declaration", old_current);
}

// Top-level parser entry; consumes all declarations in the token stream.
// Parse the entire token array into a Program node.
// Returns a Program node or NULL on failure.
struct Program* parse_prog(struct TokenArray* arr){
  if (arena == NULL) {
    fprintf(stderr, "Parser requires an arena\n");
    return NULL;
  }

  // parse declarations and put them in a linked list
  program = arr->tokens;
  current = program;
  prog_size = arr->size;
  max_consumed_valid = false;
  max_consumed_index = 0;
  parse_error_reported = false;

  struct Program* prog = arena_alloc(sizeof(struct Program));
  prog->dclrs = NULL;

  // Each parsed declaration may expand to several nodes (`int a, b;`).
  struct DeclarationList** link = &prog->dclrs;
  struct DeclarationList* dclrs;
  while ((dclrs = parse_declaration()) != NULL){
    *link = dclrs;
    while (*link != NULL) link = &(*link)->next;
  }

  // ensure the entire token array has been consumed
  if (current - program != prog_size) {
    print_error();
    return NULL;
  }

  // A declaration can report an error after it has consumed the last token:
  // a file that ends inside a struct's braces, for one. No token is left to
  // fail the check above, so the report itself has to fail the parse, or the
  // compiler prints the error and goes on to write output and exit 0.
  if (parse_error_reported) {
    return NULL;
  }

  return prog;
}
