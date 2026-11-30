#ifndef TYPES_H
#define TYPES_H

#include <stdbool.h>
#include <stddef.h>

// Enumerate C storage classes tracked by declaration/type checking.
enum StorageClass {
  NONE,
  STATIC,
  EXTERN
};

// Classify primitive, pointer, aggregate, and function types.
enum TypeType {
  CHAR_TYPE,
  SCHAR_TYPE,
  UCHAR_TYPE,
  INT_TYPE,
  LONG_TYPE,
  SHORT_TYPE,
  UINT_TYPE,
  ULONG_TYPE,
  USHORT_TYPE,
  FUN_TYPE,
  POINTER_TYPE,
  ARRAY_TYPE,
  VOID_TYPE,
  STRUCT_TYPE,
  UNION_TYPE,
  ENUM_TYPE,
};

// Describe function parameter types and return type.
struct FunType {
  struct ParamTypeList* param_types;
  struct Type* return_type;
};

// Identify the type referenced by a pointer.
struct PointerType {
  struct Type* referenced_type;
  // Set on the pointer the parser gives a parameter written `T name[]`. Such
  // a parameter was declared as an array of T, so T has to be a type an array
  // can hold, which is more than a pointer asks of its target: `void *p` is
  // a parameter and `void a[]` is not. is_valid_type_specifier checks T for
  // this pointer as it does for the array of a parameter written `T name[3]`.
  bool from_array_param;
};

// The element count the parser records for `[]`, a size left out. It never
// leaves the parser: an object declared that way takes its size from its
// initializer and a parameter declared that way becomes a pointer before the
// declaration is returned, and anywhere else `[]` is reported as an error.
// Later passes therefore only see arrays with a real count. A size that is
// written out and equals this value is rejected as too large, which it is
// for any array, so a written size is never taken for one left out.
#define ARRAY_SIZE_UNSPECIFIED ((size_t)-1)

// Describe an array's element type and element count.
struct ArrayType {
  struct Type* element_type;
  size_t size;
};

// Reference a named struct tag in the type system.
struct StructType {
  struct Slice* name;
  // Set once identifier resolution has renamed the tag to its unique name.
  // Function types share parameter Type objects with their declarator's
  // parameter list, so resolution can reach the same tag twice.
  bool name_resolved;
};

// Reference a named union tag in the type system.
struct UnionType {
  struct Slice* name;
  // Set once identifier resolution has renamed the tag to its unique name.
  // Function types share parameter Type objects with their declarator's
  // parameter list, so resolution can reach the same tag twice.
  bool name_resolved;
};

// Reference a named enum tag in the type system.
struct EnumType {
  struct Slice* name;
  // Set once identifier resolution has renamed the tag to its unique name.
  // Function types share parameter Type objects with their declarator's
  // parameter list, so resolution can reach the same tag twice.
  bool name_resolved;
};

// Select the concrete payload associated with a TypeType value.
union TypeVariant {
  struct FunType fun_type;
  struct PointerType pointer_type;
  struct ArrayType array_type;
  struct StructType struct_type;
  struct UnionType union_type;
  struct EnumType enum_type;
  // no data for other types
};

// Store a type kind, its qualifiers, and its variant-specific payload.
// is_const and is_volatile qualify this type node. A pointer's qualifiers are
// independent of the qualifiers on the type it points at, so `volatile int *`
// and `int * volatile` differ.
struct Type {
  enum TypeType type;
  bool is_const;
  bool is_volatile;
  union TypeVariant type_data;
};

#endif // TYPES_H
