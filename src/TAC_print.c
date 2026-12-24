#include <inttypes.h>
#include <stdio.h>

#include "TAC.h"
#include "slice.h"
#include "source_location.h"

// Print indentation for TAC output formatting (4 spaces per tab).
static void print_tabs(unsigned tabs) {
  for (unsigned i = 0; i < tabs; ++i) {
    printf("    ");
  }
}

// Print a TAC value (constant or variable).
static void print_tac_val(const struct Val* val) {
  if (val == NULL) {
    printf("<null>");
    return;
  }

  switch (val->val_type) {
    case CONSTANT:
      if (val->type != NULL && is_signed_type(val->type)) {
        printf("Const(%" PRId64 ")", (int64_t)val->val.const_value);
      } else {
        printf("Const(%" PRIu64 ")", (uint64_t)val->val.const_value);
      }
      break;
    case VARIABLE:
      printf("Var(");
      print_slice(val->val.var_name);
      printf(")");
      break;
    default:
      printf("Val(?)");
      break;
  }
}

// Print the address operand of a Load or Store: `[ptr]`, or `[ptr + offset]`
// when the access carries a nonzero byte offset.
static void print_tac_address(const struct Val* ptr, int offset) {
  printf("[");
  print_tac_val(ptr);
  if (offset != 0) {
    printf(" + %d", offset);
  }
  printf("]");
}

// Print a TAC condition mnemonic.
static void print_tac_condition(enum TACCondition cond) {
  switch (cond) {
    case CondE:
      printf("CondE");
      break;
    case CondNE:
      printf("CondNE");
      break;
    case CondG:
      printf("CondG");
      break;
    case CondGE:
      printf("CondGE");
      break;
    case CondL:
      printf("CondL");
      break;
    case CondLE:
      printf("CondLE");
      break;
    case CondA:
      printf("CondA");
      break;
    case CondAE:
      printf("CondAE");
      break;
    case CondB:
      printf("CondB");
      break;
    case CondBE:
      printf("CondBE");
      break;
    default:
      printf("Cond?");
      break;
  }
}

// Print a binary operator mnemonic used in TAC.
static void print_tac_bin_op(enum ALUOp op) {
  switch (op) {
    case ALU_ADD:
      printf("AddOp");
      break;
    case ALU_SUB:
      printf("SubOp");
      break;
    case ALU_SMUL:
      printf("SmulOp");
      break;
    case ALU_SDIV:
      printf("SDivOp");
      break;
    case ALU_SMOD:
      printf("SModOp");
      break;
    case ALU_UMUL:
      printf("UMulOp");
      break;
    case ALU_UDIV:
      printf("UDivOp");
      break;
    case ALU_UMOD:
      printf("UModOp");
      break;
    case ALU_AND:
      printf("AndOp");
      break;
    case ALU_OR:
      printf("OrOp");
      break;
    case ALU_XOR:
      printf("XorOp");
      break;
    case ALU_LSL:
      printf("LslOp");
      break;
    case ALU_LSR:
      printf("LsrOp");
      break;
    case ALU_ASL:
      printf("AslOp");
      break;
    case ALU_ASR:
      printf("AsrOp");
      break;
    case ALU_MOV:
      printf("MovOp");
      break;
    case ALU_SET_E:
      printf("SetEOp");
      break;
    case ALU_SET_NE:
      printf("SetNEOp");
      break;
    case ALU_SET_G:
      printf("SetGOp");
      break;
    case ALU_SET_GE:
      printf("SetGEOp");
      break;
    case ALU_SET_L:
      printf("SetLOp");
      break;
    case ALU_SET_LE:
      printf("SetLEOp");
      break;
    case ALU_SET_A:
      printf("SetAOp");
      break;
    case ALU_SET_AE:
      printf("SetAEOp");
      break;
    case ALU_SET_B:
      printf("SetBOp");
      break;
    case ALU_SET_BE:
      printf("SetBEOp");
      break;
    case ALU_MULH:
      printf("MulhOp");
      break;
    case ALU_MULHU:
      printf("MulhuOp");
      break;
    case ALU_CLZ:
      printf("ClzOp");
      break;
    case ALU_CTZ:
      printf("CtzOp");
      break;
    case ALU_POPCOUNT:
      printf("PopcountOp");
      break;
    default:
      printf("ALUOp?");
      break;
  }
}

// Print a unary operator mnemonic used in TAC.
static void print_tac_un_op(enum UnOp op) {
  switch (op) {
    case COMPLEMENT:
      printf("Complement");
      break;
    case NEGATE:
      printf("Negate");
      break;
    case BOOL_NOT:
      printf("BoolNot");
      break;
    case UNARY_PLUS:
      printf("UnaryPlus");
      break;
    default:
      printf("UnOp?");
      break;
  }
}

// Render a static initializer list with each value's storage type.
void print_static_init(const struct InitList* init) {
  const struct InitList* cur = init;
  bool first = true;
  if (cur == NULL) {
    printf("<no inits>");
    return;
  }
  while (cur != NULL) {
    if (!first) {
      printf(", ");
    }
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
    first = false;
    cur = cur->next;
  }
}

// Print a single TAC instruction at a given indentation level.
void print_tac_instr(const struct TACInstr* instr, unsigned tabs) {
  if (instr == NULL) {
    return;
  }

  print_tabs(tabs);
  switch (instr->type) {
    case TACRETURN:
      printf("Return ");
      if (instr->instr.tac_return.src == NULL) {
        printf("void");
      } else {
        print_tac_val(instr->instr.tac_return.src);
      }
      printf("\n");
      break;
    case TACUNARY:
      printf("Unary ");
      print_tac_un_op(instr->instr.tac_unary.op);
      printf(" ");
      print_tac_val(instr->instr.tac_unary.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_unary.src);
      printf("\n");
      break;
    case TACBINARY:
      printf("Binary ");
      print_tac_bin_op(instr->instr.tac_binary.alu_op);
      printf(" ");
      print_tac_val(instr->instr.tac_binary.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_binary.src1);
      printf(", ");
      print_tac_val(instr->instr.tac_binary.src2);
      printf("\n");
      break;
    case TACCOND_JUMP:
      printf("CondJump ");
      print_tac_condition(instr->instr.tac_cond_jump.condition);
      printf(" ");
      print_tac_val(instr->instr.tac_cond_jump.src1);
      printf(", ");
      print_tac_val(instr->instr.tac_cond_jump.src2);
      printf(", ");
      print_slice(instr->instr.tac_cond_jump.label);
      printf("\n");
      break;
    case TACJUMP:
      printf("Jump ");
      print_slice(instr->instr.tac_jump.label);
      printf("\n");
      break;
    case TACLABEL:
      printf("Label ");
      print_slice(instr->instr.tac_label.label);
      printf("\n");
      break;
    case TACCOPY:
      printf("Copy ");
      print_tac_val(instr->instr.tac_copy.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_copy.src);
      printf("\n");
      break;
    case TACVOLATILE_READ:
      printf("VolatileRead ");
      print_tac_val(instr->instr.tac_copy.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_copy.src);
      printf("\n");
      break;
    case TACVOLATILE_WRITE:
      printf("VolatileWrite ");
      print_tac_val(instr->instr.tac_copy.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_copy.src);
      printf("\n");
      break;
    case TACCALL: {
      printf("Call ");
      print_slice(instr->instr.tac_call.func_name);
      printf(" -> ");
      if (instr->instr.tac_call.dst == NULL) {
        printf("void");
      } else {
        print_tac_val(instr->instr.tac_call.dst);
      }
      printf(" (");
      for (size_t i = 0; i < instr->instr.tac_call.num_args; i++) {
        if (i != 0) {
          printf(", ");
        }
        print_tac_val(&instr->instr.tac_call.args[i]);
      }
      printf(")\n");
      break;
    }
    case TACCALL_INDIRECT: {
      printf("CallIndirect ");
      print_tac_val(instr->instr.tac_call_indirect.func);
      printf(" -> ");
      if (instr->instr.tac_call_indirect.dst == NULL) {
        printf("void");
      } else {
        print_tac_val(instr->instr.tac_call_indirect.dst);
      }
      printf(" (");
      for (size_t i = 0; i < instr->instr.tac_call_indirect.num_args; i++) {
        if (i != 0) {
          printf(", ");
        }
        print_tac_val(&instr->instr.tac_call_indirect.args[i]);
      }
      printf(")\n");
      break;
    }
    case TACTAIL_CALL: {
      // A tail call transfers the caller's result directly to its caller.
      printf("TailCall ");
      print_slice(instr->instr.tac_tail_call.func_name);
      printf(" (");
      for (size_t i = 0; i < instr->instr.tac_tail_call.num_args; i++) {
        if (i != 0) {
          printf(", ");
        }
        print_tac_val(&instr->instr.tac_tail_call.args[i]);
      }
      printf(")\n");
      break;
    }
    case TACTAIL_CALL_INDIRECT: {
      printf("TailCallIndirect ");
      print_tac_val(instr->instr.tac_tail_call_indirect.func);
      printf(" (");
      for (size_t i = 0; i < instr->instr.tac_tail_call_indirect.num_args; i++) {
        if (i != 0) {
          printf(", ");
        }
        print_tac_val(&instr->instr.tac_tail_call_indirect.args[i]);
      }
      printf(")\n");
      break;
    }
    case TACGET_ADDRESS:
      printf("GetAddress ");
      print_tac_val(instr->instr.tac_get_address.dst);
      printf(", &");
      print_tac_val(instr->instr.tac_get_address.src);
      printf("\n");
      break;
    case TACLOAD:
      printf("Load ");
      print_tac_val(instr->instr.tac_load.dst);
      printf(", ");
      print_tac_address(instr->instr.tac_load.src_ptr, instr->instr.tac_load.offset);
      printf("\n");
      break;
    case TACVOLATILE_LOAD:
      printf("VolatileLoad ");
      print_tac_val(instr->instr.tac_load.dst);
      printf(", ");
      print_tac_address(instr->instr.tac_load.src_ptr, instr->instr.tac_load.offset);
      printf("\n");
      break;
    case TACSTORE:
      printf("Store ");
      print_tac_address(instr->instr.tac_store.dst_ptr, instr->instr.tac_store.offset);
      printf(", ");
      print_tac_val(instr->instr.tac_store.src);
      printf("\n");
      break;
    case TACVOLATILE_STORE:
      printf("VolatileStore ");
      print_tac_address(instr->instr.tac_store.dst_ptr, instr->instr.tac_store.offset);
      printf(", ");
      print_tac_val(instr->instr.tac_store.src);
      printf("\n");
      break;
    case TACCOPY_TO_OFFSET:
      printf("CopyToOffset ");
      print_slice(instr->instr.tac_copy_to_offset.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_copy_to_offset.src);
      printf(", %d\n", instr->instr.tac_copy_to_offset.offset);
      break;
    case TACVOLATILE_COPY_TO_OFFSET:
      printf("VolatileCopyToOffset ");
      print_slice(instr->instr.tac_copy_to_offset.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_copy_to_offset.src);
      printf(", %d\n", instr->instr.tac_copy_to_offset.offset);
      break;
    case TACVOLATILE_COPY_FROM_OFFSET:
      printf("VolatileCopyFromOffset ");
      print_tac_val(instr->instr.tac_copy_from_offset.dst);
      printf(", ");
      print_slice(instr->instr.tac_copy_from_offset.src);
      printf(", %d\n", instr->instr.tac_copy_from_offset.offset);
      break;
    case TACCOPY_FROM_OFFSET:
      printf("CopyFromOffset ");
      print_tac_val(instr->instr.tac_copy_from_offset.dst);
      printf(", ");
      print_slice(instr->instr.tac_copy_from_offset.src);
      printf(", %d\n", instr->instr.tac_copy_from_offset.offset);
      break;
    case TACBOUNDARY:
      struct SourceLocation loc = source_location_from_ptr(instr->instr.tac_boundary.loc);
      const char* filename = source_filename_for_ptr(instr->instr.tac_boundary.loc);
      printf("Line %s:%zu:%zu\n", filename, loc.line, loc.column);
      break;
    case TACTRUNC:
      printf("Trunc ");;
      print_tac_val(instr->instr.tac_trunc.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_trunc.src);
      printf(", %zu\n", instr->instr.tac_trunc.target_size);
      break;
    case TACEXTEND:
      printf("Extend ");
      print_tac_val(instr->instr.tac_extend.dst);
      printf(", ");
      print_tac_val(instr->instr.tac_extend.src);
      printf(", %zu\n", instr->instr.tac_extend.src_size);
      break;
    case TACBUILTIN: {
      // The operands an operation has, in this order:
      //   AtomicExchange dst, [addr + offset], value
      //   CrWrite cr3, value
      //   TlbWrite addr, value
      //   Ipi 2
      // `void` stands for the result of an exchange, fetch-add or load that
      // the program does not use; an operation without a result shows none.
      const struct TACBuiltin* builtin = &instr->instr.tac_builtin;
      const char* separator = " ";
      printf("%s", tac_builtin_op_name(builtin->op));
      if (tac_builtin_has_result(builtin->op)) {
        printf("%s", separator);
        if (builtin->dst == NULL) {
          printf("void");
        } else {
          print_tac_val(builtin->dst);
        }
        separator = ", ";
      }
      switch (builtin->op) {
        case TAC_ATOMIC_EXCHANGE:
        case TAC_ATOMIC_FETCH_ADD:
        case TAC_ATOMIC_LOAD:
        case TAC_ATOMIC_STORE:
          printf("%s", separator);
          print_tac_address(builtin->addr, builtin->offset);
          separator = ", ";
          break;
        case TAC_CR_READ:
        case TAC_CR_WRITE:
          printf("%scr%d", separator, builtin->number);
          separator = ", ";
          break;
        case TAC_IPI:
          printf("%s%d", separator, builtin->number);
          separator = ", ";
          break;
        default:
          if (builtin->addr != NULL) {
            printf("%s", separator);
            print_tac_val(builtin->addr);
            separator = ", ";
          }
          break;
      }
      if (builtin->value != NULL) {
        printf("%s", separator);
        print_tac_val(builtin->value);
      }
      printf("\n");
      break;
    }
    default:
      printf("Instr?\n");
      break;
  }
}

// Print a linked list of TAC instructions
void print_tac_instrs(const struct TACInstr* instrs, unsigned tabs) {
  for (const struct TACInstr* cur = instrs; cur != NULL; cur = cur->next) {
    print_tac_instr(cur, tabs);
  }
}

// Print a top-level TAC node (function or static variable)
static void print_tac_top_level(const struct TopLevel* top, unsigned tabs) {
  if (top == NULL) {
    return;
  }

  print_tabs(tabs);
  switch (top->type) {
    case FUNC: {
      printf("Func ");
      print_slice(top->top.tac_func.name);
      printf(top->top.tac_func.global ? " global\n" : " local\n");

      print_tabs(tabs + 1);
      printf("Params: ");
      if (top->top.tac_func.num_params == 0) {
        printf("<none>");
      } else {
        for (size_t i = 0; i < top->top.tac_func.num_params; i++) {
          if (i != 0) {
            printf(", ");
          }
          print_slice(top->top.tac_func.params[i]);
        }
      }
      printf("\n");

      print_tabs(tabs + 1);
      printf("Body:\n");
      print_tac_instrs(top->top.tac_func.body.head, tabs + 2);
      break;
    }
    case STATIC_VAR:
      printf("StaticVar ");
      print_slice(top->top.tac_static_var.name);
      printf(top->top.tac_static_var.global ? " global " : " local ");
      printf("type=");
      if (top->top.tac_static_var.var_type != NULL) {
        print_type(top->top.tac_static_var.var_type);
      } else {
        printf("<null>");
      }
      printf(" ");
      print_static_init(top->top.tac_static_var.init_values);
      printf("\n");
      break;
    case STATIC_CONST:
      printf("StaticConst ");
      print_slice(top->top.tac_static_const.name);
      printf(" ");
      printf("type=");
      if (top->top.tac_static_const.var_type != NULL) {
        print_type(top->top.tac_static_const.var_type);
      } else {
        printf("<null>");
      }
      printf(" ");
      print_static_init(top->top.tac_static_const.init_values);
      printf("\n");
      break;
    default:
      printf("TopLevel?\n");
      break;
  }
}

// Print an entire TAC program for debugging.
void print_tac_prog(struct TACProg* prog) {
  if (prog == NULL) {
    printf("TACProg <null>\n");
    return;
  }

  printf("TACProg\n");
  for (struct TopLevel* cur = prog->statics; cur != NULL; cur = cur->next) {
    print_tac_top_level(cur, 1);
  }
  for (struct TopLevel* cur = prog->head; cur != NULL; cur = cur->next) {
    print_tac_top_level(cur, 1);
  }
}
