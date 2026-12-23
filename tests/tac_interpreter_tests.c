#include "TAC.h"
#include "arena.h"
#include "call_graph.h"
#include "tac_cfg.h"
#include "optimization.h"
#include "slice.h"
#include "constant_fold.h"
#include "common_subexpr.h"
#include "inlining.h"
#include "loop_rotation.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/*
Construct TAC programs directly to verify interpreter, graph-analysis, and
optimization behavior.
*/

static struct Type kTestIntType = { .type = INT_TYPE };
static struct Type kTestUintType = { .type = UINT_TYPE };
static struct Type kTestCharType = { .type = CHAR_TYPE };
static struct Type kTestScharType = { .type = SCHAR_TYPE };
static struct Type kTestUshortType = { .type = USHORT_TYPE };
static struct Type kTestPtrType = {
  .type = POINTER_TYPE,
  .type_data.pointer_type = { .referenced_type = &kTestIntType },
};
static struct Type kTestUintPtrType = {
  .type = POINTER_TYPE,
  .type_data.pointer_type = { .referenced_type = &kTestUintType },
};

// Build a Slice from a string literal for test data.
// Returns a Slice referencing the literal.
static struct Slice tac_slice_literal(const char* text) {
  struct Slice slice;
  slice.start = text;
  slice.len = strlen(text);
  return slice;
}

// Build a constant TAC value for test data.
// Returns a Val tagged as CONSTANT.
static struct Val tac_val_const(int value, struct Type* type) {
  struct Val val;
  val.val_type = CONSTANT;
  val.val.const_value = (uint64_t)(int64_t)value;
  val.type = type;
  return val;
}

// Build a constant TAC value from an exact 64-bit bit pattern.
// Returns a Val tagged as CONSTANT.
static struct Val tac_val_const_bits(uint64_t value, struct Type* type) {
  struct Val val;
  val.val_type = CONSTANT;
  val.val.const_value = value;
  val.type = type;
  return val;
}

// Build a variable TAC value for test data.
// Returns a Val tagged as VARIABLE.
// name must outlive the test execution.
static struct Val tac_val_var(struct Slice* name, struct Type* type) {
  struct Val val;
  val.val_type = VARIABLE;
  val.val.var_name = name;
  val.type = type;
  return val;
}

// Initialize a TAC instruction node for tests.
// Clears the node and sets its type, empty reaching-copy list, and links.
static void tac_init_instr(struct TACInstr* instr, enum TACInstrType type) {
  memset(instr, 0, sizeof(*instr));
  instr->type = type;
  instr->next = NULL;
}

// Initialize a TAC function top-level node for tests.
// Clears the node and fills the function variant.
static void tac_init_func(struct TopLevel* top,
                          struct Slice* name,
                          struct TACInstr* body_head,
                          struct TACInstr* body_last,
                          struct Slice** params,
                          size_t num_params) {
  memset(top, 0, sizeof(*top));
  top->type = FUNC;
  top->top.tac_func.name = name;
  top->top.tac_func.global = true;
  top->top.tac_func.body.head = body_head;
  top->top.tac_func.body.last = body_last;
  top->top.tac_func.params = params;
  top->top.tac_func.num_params = num_params;
  top->next = NULL;
}

// Link two TAC instruction nodes in a test list.
static void tac_link_instr(struct TACInstr* first, struct TACInstr* second) {
  first->next = second;
}

// Compare interpreter output against an expected value.
// Returns true on success and prints a failure message otherwise.
static bool tac_expect_result(const char* name, int got, int expected) {
  if (got == expected) {
    return true;
  }
  printf("TAC interpreter test %s failed: expected %d, got %d\n", name, expected, got);
  return false;
}

/*
Verify that TACRETURN propagates the constant 7 from main.

Readable TAC:
  func main:
    return 7
*/
static bool tac_test_return_const(void) {
  const int kReturnValue = 7;
  struct Slice main_name = tac_slice_literal("main");
  struct Val ret_val = tac_val_const(kReturnValue, &kTestIntType);

  struct TACInstr ret_instr;
  tac_init_instr(&ret_instr, TACRETURN);
  ret_instr.instr.tac_return.src = &ret_val;

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &ret_instr, &ret_instr, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("return_const", result, kReturnValue);
}

/*
Verify that TACCOPY and TACBINARY evaluate an arithmetic chain to 14.

Readable TAC:
  func main:
    a = 3
    b = 4
    t0 = a + b
    t1 = t0 * 2
    return t1
*/
static bool tac_test_arithmetic(void) {
  const int kFirst = 3;
  const int kSecond = 4;
  const int kMultiplier = 2;
  const int kExpected = 14;
  struct Slice main_name = tac_slice_literal("main");
  struct Slice a_name = tac_slice_literal("a");
  struct Slice b_name = tac_slice_literal("b");
  struct Slice t0_name = tac_slice_literal("t0");
  struct Slice t1_name = tac_slice_literal("t1");

  struct Val a_val = tac_val_var(&a_name, &kTestIntType);
  struct Val b_val = tac_val_var(&b_name, &kTestIntType);
  struct Val t0_val = tac_val_var(&t0_name, &kTestIntType);
  struct Val t1_val = tac_val_var(&t1_name, &kTestIntType);
  struct Val const_3 = tac_val_const(kFirst, &kTestIntType);
  struct Val const_4 = tac_val_const(kSecond, &kTestIntType);
  struct Val const_2 = tac_val_const(kMultiplier, &kTestIntType);

  struct TACInstr copy_a;
  struct TACInstr copy_b;
  struct TACInstr add_instr;
  struct TACInstr mul_instr;
  struct TACInstr ret_instr;
  tac_init_instr(&copy_a, TACCOPY);
  tac_init_instr(&copy_b, TACCOPY);
  tac_init_instr(&add_instr, TACBINARY);
  tac_init_instr(&mul_instr, TACBINARY);
  tac_init_instr(&ret_instr, TACRETURN);

  copy_a.instr.tac_copy.dst = &a_val;
  copy_a.instr.tac_copy.src = &const_3;
  copy_b.instr.tac_copy.dst = &b_val;
  copy_b.instr.tac_copy.src = &const_4;

  add_instr.instr.tac_binary.alu_op = ALU_ADD;
  add_instr.instr.tac_binary.dst = &t0_val;
  add_instr.instr.tac_binary.src1 = &a_val;
  add_instr.instr.tac_binary.src2 = &b_val;

  mul_instr.instr.tac_binary.alu_op = ALU_SMUL;
  mul_instr.instr.tac_binary.dst = &t1_val;
  mul_instr.instr.tac_binary.src1 = &t0_val;
  mul_instr.instr.tac_binary.src2 = &const_2;

  ret_instr.instr.tac_return.src = &t1_val;

  tac_link_instr(&copy_a, &copy_b);
  tac_link_instr(&copy_b, &add_instr);
  tac_link_instr(&add_instr, &mul_instr);
  tac_link_instr(&mul_instr, &ret_instr);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &copy_a, &ret_instr, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("arithmetic", result, kExpected);
}

/*
Verify that TACCOND_JUMP compares both operands and selects the taken result.

Readable TAC:
  func main:
    if 5 LT 10 goto L_then
    return 2
  L_then:
    return 1
*/
static bool tac_test_cond_jump(void) {
  const int kLeft = 5;
  const int kRight = 10;
  const int kFalseValue = 2;
  const int kTrueValue = 1;
  const int kExpected = 1;
  struct Slice main_name = tac_slice_literal("main");
  struct Slice then_label = tac_slice_literal("L_then");
  struct Val const_5 = tac_val_const(kLeft, &kTestIntType);
  struct Val const_10 = tac_val_const(kRight, &kTestIntType);
  struct Val const_1 = tac_val_const(kTrueValue, &kTestIntType);
  struct Val const_2 = tac_val_const(kFalseValue, &kTestIntType);

  struct TACInstr cond_jump;
  struct TACInstr ret_false;
  struct TACInstr label;
  struct TACInstr ret_true;
  tac_init_instr(&cond_jump, TACCOND_JUMP);
  tac_init_instr(&ret_false, TACRETURN);
  tac_init_instr(&label, TACLABEL);
  tac_init_instr(&ret_true, TACRETURN);

  cond_jump.instr.tac_cond_jump.src1 = &const_5;
  cond_jump.instr.tac_cond_jump.src2 = &const_10;
  cond_jump.instr.tac_cond_jump.condition = CondL;
  cond_jump.instr.tac_cond_jump.label = &then_label;
  ret_false.instr.tac_return.src = &const_2;
  label.instr.tac_label.label = &then_label;
  ret_true.instr.tac_return.src = &const_1;

  tac_link_instr(&cond_jump, &ret_false);
  tac_link_instr(&ret_false, &label);
  tac_link_instr(&label, &ret_true);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &cond_jump, &ret_true, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("cond_jump", result, kExpected);
}

/*
Verify that TACCALL passes two parameters and returns their sum from a callee.

Readable TAC:
  func add(p, q):
    t0 = p + q
    return t0
  func main:
    t1 = call add(6, 7)
    return t1
*/
static bool tac_test_call(void) {
  const int kArg0 = 6;
  const int kArg1 = 7;
  const int kExpected = 13;
  enum { kArgCount = 2 };
  struct Slice add_name = tac_slice_literal("add");
  struct Slice p_name = tac_slice_literal("p");
  struct Slice q_name = tac_slice_literal("q");
  struct Slice t0_name = tac_slice_literal("t0");
  struct Slice main_name = tac_slice_literal("main");
  struct Slice t1_name = tac_slice_literal("t1");

  struct Val p_val = tac_val_var(&p_name, &kTestIntType);
  struct Val q_val = tac_val_var(&q_name, &kTestIntType);
  struct Val t0_val = tac_val_var(&t0_name, &kTestIntType);
  struct Val t1_val = tac_val_var(&t1_name, &kTestIntType);

  struct TACInstr add_bin;
  struct TACInstr add_ret;
  tac_init_instr(&add_bin, TACBINARY);
  tac_init_instr(&add_ret, TACRETURN);
  add_bin.instr.tac_binary.alu_op = ALU_ADD;
  add_bin.instr.tac_binary.dst = &t0_val;
  add_bin.instr.tac_binary.src1 = &p_val;
  add_bin.instr.tac_binary.src2 = &q_val;
  add_ret.instr.tac_return.src = &t0_val;
  tac_link_instr(&add_bin, &add_ret);

  struct Slice* add_params[kArgCount] = { &p_name, &q_name };
  struct TopLevel add_func;
  tac_init_func(&add_func, &add_name, &add_bin, &add_ret, add_params, kArgCount);

  struct Val call_args[kArgCount];
  call_args[0] = tac_val_const(kArg0, &kTestIntType);
  call_args[1] = tac_val_const(kArg1, &kTestIntType);

  struct TACInstr call_instr;
  struct TACInstr main_ret;
  tac_init_instr(&call_instr, TACCALL);
  tac_init_instr(&main_ret, TACRETURN);
  call_instr.instr.tac_call.func_name = &add_name;
  call_instr.instr.tac_call.dst = &t1_val;
  call_instr.instr.tac_call.args = call_args;
  call_instr.instr.tac_call.num_args = kArgCount;
  main_ret.instr.tac_return.src = &t1_val;
  tac_link_instr(&call_instr, &main_ret);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &call_instr, &main_ret, NULL, 0);

  add_func.next = &main_func;

  struct TACProg prog = {0};
  prog.head = &add_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("call", result, kExpected);
}

/*
Verify that address-of, store, and load round-trip the value 42 through memory.

Readable TAC:
  func main:
    x = 10
    p = &x
    store [p], 42
    t0 = load [p]
    return t0
*/
static bool tac_test_memory_ops(void) {
  const int kInitialValue = 10;
  const int kStoredValue = 42;
  const int kExpected = 42;
  struct Slice main_name = tac_slice_literal("main");
  struct Slice x_name = tac_slice_literal("x");
  struct Slice p_name = tac_slice_literal("p");
  struct Slice t0_name = tac_slice_literal("t0");

  struct Val x_val = tac_val_var(&x_name, &kTestIntType);
  struct Val p_val = tac_val_var(&p_name, &kTestPtrType);
  struct Val t0_val = tac_val_var(&t0_name, &kTestIntType);
  struct Val const_10 = tac_val_const(kInitialValue, &kTestIntType);
  struct Val const_42 = tac_val_const(kStoredValue, &kTestIntType);

  struct TACInstr copy_x;
  struct TACInstr addr_of;
  struct TACInstr store;
  struct TACInstr load;
  struct TACInstr ret_instr;
  tac_init_instr(&copy_x, TACCOPY);
  tac_init_instr(&addr_of, TACGET_ADDRESS);
  tac_init_instr(&store, TACSTORE);
  tac_init_instr(&load, TACLOAD);
  tac_init_instr(&ret_instr, TACRETURN);

  copy_x.instr.tac_copy.dst = &x_val;
  copy_x.instr.tac_copy.src = &const_10;
  addr_of.instr.tac_get_address.dst = &p_val;
  addr_of.instr.tac_get_address.src = &x_val;
  store.instr.tac_store.dst_ptr = &p_val;
  store.instr.tac_store.src = &const_42;
  load.instr.tac_load.dst = &t0_val;
  load.instr.tac_load.src_ptr = &p_val;
  ret_instr.instr.tac_return.src = &t0_val;

  tac_link_instr(&copy_x, &addr_of);
  tac_link_instr(&addr_of, &store);
  tac_link_instr(&store, &load);
  tac_link_instr(&load, &ret_instr);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &copy_x, &ret_instr, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("memory_ops", result, kExpected);
}

/*
Verify that TACUNARY implements C negation, complement, and logical-not semantics.

Readable TAC:
  func main:
    a = 5
    neg = -a
    comp = ~a
    bnot = !a
    t0 = neg + comp
    t1 = t0 + bnot
    return t1
*/
static bool tac_test_unary_ops(void) {
  const int kInput = 5; // Non-zero input ensures BOOL_NOT yields 0.
  const int kExpected = (-kInput) + (~kInput) + (!kInput);
  struct Slice main_name = tac_slice_literal("main");
  struct Slice a_name = tac_slice_literal("a");
  struct Slice neg_name = tac_slice_literal("neg");
  struct Slice comp_name = tac_slice_literal("comp");
  struct Slice bnot_name = tac_slice_literal("bnot");
  struct Slice t0_name = tac_slice_literal("t0");
  struct Slice t1_name = tac_slice_literal("t1");

  struct Val a_val = tac_val_var(&a_name, &kTestIntType);
  struct Val neg_val = tac_val_var(&neg_name, &kTestIntType);
  struct Val comp_val = tac_val_var(&comp_name, &kTestIntType);
  struct Val bnot_val = tac_val_var(&bnot_name, &kTestIntType);
  struct Val t0_val = tac_val_var(&t0_name, &kTestIntType);
  struct Val t1_val = tac_val_var(&t1_name, &kTestIntType);
  struct Val const_input = tac_val_const(kInput, &kTestIntType);

  struct TACInstr copy_a;
  struct TACInstr unary_neg;
  struct TACInstr unary_comp;
  struct TACInstr unary_not;
  struct TACInstr add_0;
  struct TACInstr add_1;
  struct TACInstr ret_instr;
  tac_init_instr(&copy_a, TACCOPY);
  tac_init_instr(&unary_neg, TACUNARY);
  tac_init_instr(&unary_comp, TACUNARY);
  tac_init_instr(&unary_not, TACUNARY);
  tac_init_instr(&add_0, TACBINARY);
  tac_init_instr(&add_1, TACBINARY);
  tac_init_instr(&ret_instr, TACRETURN);

  copy_a.instr.tac_copy.dst = &a_val;
  copy_a.instr.tac_copy.src = &const_input;

  unary_neg.instr.tac_unary.op = NEGATE;
  unary_neg.instr.tac_unary.dst = &neg_val;
  unary_neg.instr.tac_unary.src = &a_val;

  unary_comp.instr.tac_unary.op = COMPLEMENT;
  unary_comp.instr.tac_unary.dst = &comp_val;
  unary_comp.instr.tac_unary.src = &a_val;

  unary_not.instr.tac_unary.op = BOOL_NOT;
  unary_not.instr.tac_unary.dst = &bnot_val;
  unary_not.instr.tac_unary.src = &a_val;

  add_0.instr.tac_binary.alu_op = ALU_ADD;
  add_0.instr.tac_binary.dst = &t0_val;
  add_0.instr.tac_binary.src1 = &neg_val;
  add_0.instr.tac_binary.src2 = &comp_val;

  add_1.instr.tac_binary.alu_op = ALU_ADD;
  add_1.instr.tac_binary.dst = &t1_val;
  add_1.instr.tac_binary.src1 = &t0_val;
  add_1.instr.tac_binary.src2 = &bnot_val;

  ret_instr.instr.tac_return.src = &t1_val;

  tac_link_instr(&copy_a, &unary_neg);
  tac_link_instr(&unary_neg, &unary_comp);
  tac_link_instr(&unary_comp, &unary_not);
  tac_link_instr(&unary_not, &add_0);
  tac_link_instr(&add_0, &add_1);
  tac_link_instr(&add_1, &ret_instr);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &copy_a, &ret_instr, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("unary_ops", result, kExpected);
}

/*
Verify that TACJUMP finds its label and skips the intervening return.

Readable TAC:
  func main:
    jmp L1
    return 0
  L1:
    return 9
*/
static bool tac_test_jump(void) {
  const int kSkipped = 0;
  const int kReturned = 9;
  const int kExpected = 9;
  struct Slice main_name = tac_slice_literal("main");
  struct Slice label_name = tac_slice_literal("L1");

  struct Val const_0 = tac_val_const(kSkipped, &kTestIntType);
  struct Val const_9 = tac_val_const(kReturned, &kTestIntType);

  struct TACInstr jump_instr;
  struct TACInstr ret_false;
  struct TACInstr label_instr;
  struct TACInstr ret_true;
  tac_init_instr(&jump_instr, TACJUMP);
  tac_init_instr(&ret_false, TACRETURN);
  tac_init_instr(&label_instr, TACLABEL);
  tac_init_instr(&ret_true, TACRETURN);

  jump_instr.instr.tac_jump.label = &label_name;
  ret_false.instr.tac_return.src = &const_0;
  label_instr.instr.tac_label.label = &label_name;
  ret_true.instr.tac_return.src = &const_9;

  tac_link_instr(&jump_instr, &ret_false);
  tac_link_instr(&ret_false, &label_instr);
  tac_link_instr(&label_instr, &ret_true);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &jump_instr, &ret_true, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("jump", result, kExpected);
}

/*
Verify that CopyToOffset and pointer arithmetic load from the selected byte offset.

Readable TAC:
  func main:
    arr0 = 0
    p = &arr0
    copy_to_offset arr0, 99, 1
    addr2 = p + 1
    t0 = load [addr2]
    return t0
*/
static bool tac_test_copy_to_offset(void) {
  const int kInitialValue = 0;
  const int kStoredValue = 99;
  const int kOffsetBytes = 1; // Byte offset; validates byte-addressed semantics.
  const int kExpected = 99;
  struct Slice main_name = tac_slice_literal("main");
  struct Slice arr0_name = tac_slice_literal("arr0");
  struct Slice p_name = tac_slice_literal("p");
  struct Slice addr2_name = tac_slice_literal("addr2");
  struct Slice t0_name = tac_slice_literal("t0");

  struct Val arr0_val = tac_val_var(&arr0_name, &kTestIntType);
  struct Val p_val = tac_val_var(&p_name, &kTestPtrType);
  struct Val addr2_val = tac_val_var(&addr2_name, &kTestPtrType);
  struct Val t0_val = tac_val_var(&t0_name, &kTestIntType);
  struct Val const_init = tac_val_const(kInitialValue, &kTestIntType);
  struct Val const_store = tac_val_const(kStoredValue, &kTestIntType);
  struct Val const_offset = tac_val_const(kOffsetBytes, &kTestIntType);

  struct TACInstr copy_arr0;
  struct TACInstr addr_of;
  struct TACInstr copy_offset;
  struct TACInstr add_addr;
  struct TACInstr load;
  struct TACInstr ret_instr;
  tac_init_instr(&copy_arr0, TACCOPY);
  tac_init_instr(&addr_of, TACGET_ADDRESS);
  tac_init_instr(&copy_offset, TACCOPY_TO_OFFSET);
  tac_init_instr(&add_addr, TACBINARY);
  tac_init_instr(&load, TACLOAD);
  tac_init_instr(&ret_instr, TACRETURN);

  copy_arr0.instr.tac_copy.dst = &arr0_val;
  copy_arr0.instr.tac_copy.src = &const_init;
  addr_of.instr.tac_get_address.dst = &p_val;
  addr_of.instr.tac_get_address.src = &arr0_val;
  copy_offset.instr.tac_copy_to_offset.dst = &arr0_name;
  copy_offset.instr.tac_copy_to_offset.src = &const_store;
  copy_offset.instr.tac_copy_to_offset.offset = kOffsetBytes;
  add_addr.instr.tac_binary.alu_op = ALU_ADD;
  add_addr.instr.tac_binary.dst = &addr2_val;
  add_addr.instr.tac_binary.src1 = &p_val;
  add_addr.instr.tac_binary.src2 = &const_offset;
  load.instr.tac_load.dst = &t0_val;
  load.instr.tac_load.src_ptr = &addr2_val;
  ret_instr.instr.tac_return.src = &t0_val;

  tac_link_instr(&copy_arr0, &addr_of);
  tac_link_instr(&addr_of, &copy_offset);
  tac_link_instr(&copy_offset, &add_addr);
  tac_link_instr(&add_addr, &load);
  tac_link_instr(&load, &ret_instr);

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &copy_arr0, &ret_instr, NULL, 0);

  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  int result = tac_interpret_prog(&prog);
  return tac_expect_result("copy_to_offset", result, kExpected);
}

/*
Verify the four atomic builtins in the interpreter: what each returns, what it
leaves in memory, that the displacement selects the word, that a builtin
without a destination still writes, and that a fetch-add keeps all 32 bits of
the sum when its value has a narrower unsigned type (TAC passes an unsigned
short where an int is expected without converting it).

Readable TAC, run once for each variable returned:
  func main:
    copy_to_offset pair, 10, 0
    copy_to_offset pair, 7, 4
    p = &pair
    old = AtomicExchange [p + 0], 42
    prev = AtomicFetchAdd [p + 4], old
    seen = AtomicLoad [p + 4]
    AtomicFetchAdd void, [p + 0], seen
    AtomicFetchAdd void, [p + 0], 65535 (unsigned short)
    AtomicStore [p + 4], 3
    first = AtomicLoad [p + 0]
    second = load [p + 4]
    return <one of old, prev, seen, first, second>
*/
static bool tac_test_atomic_builtins(void) {
  struct Slice main_name = tac_slice_literal("main");
  struct Slice pair_name = tac_slice_literal("pair");
  struct Slice p_name = tac_slice_literal("p");
  struct Slice old_name = tac_slice_literal("old");
  struct Slice prev_name = tac_slice_literal("prev");
  struct Slice seen_name = tac_slice_literal("seen");
  struct Slice first_name = tac_slice_literal("first");
  struct Slice second_name = tac_slice_literal("second");

  struct Val p_val = tac_val_var(&p_name, &kTestPtrType);
  struct Val pair_val = tac_val_var(&pair_name, &kTestIntType);
  struct Val old_val = tac_val_var(&old_name, &kTestIntType);
  struct Val prev_val = tac_val_var(&prev_name, &kTestIntType);
  struct Val seen_val = tac_val_var(&seen_name, &kTestIntType);
  struct Val first_val = tac_val_var(&first_name, &kTestIntType);
  struct Val second_val = tac_val_var(&second_name, &kTestIntType);
  struct Val const_10 = tac_val_const(10, &kTestIntType);
  struct Val const_7 = tac_val_const(7, &kTestIntType);
  struct Val const_42 = tac_val_const(42, &kTestIntType);
  struct Val const_3 = tac_val_const(3, &kTestIntType);
  struct Val const_narrow = tac_val_const(65535, &kTestUshortType);

  enum { kInstrCount = 12 };
  struct TACInstr body[kInstrCount];
  tac_init_instr(&body[0], TACCOPY_TO_OFFSET);
  body[0].instr.tac_copy_to_offset.dst = &pair_name;
  body[0].instr.tac_copy_to_offset.src = &const_10;
  body[0].instr.tac_copy_to_offset.offset = 0;
  tac_init_instr(&body[1], TACCOPY_TO_OFFSET);
  body[1].instr.tac_copy_to_offset.dst = &pair_name;
  body[1].instr.tac_copy_to_offset.src = &const_7;
  body[1].instr.tac_copy_to_offset.offset = 4;
  tac_init_instr(&body[2], TACGET_ADDRESS);
  body[2].instr.tac_get_address.dst = &p_val;
  body[2].instr.tac_get_address.src = &pair_val;

  struct TACBuiltin builtins[] = {
    { TAC_ATOMIC_EXCHANGE, &old_val, &p_val, &const_42, 0 },
    { TAC_ATOMIC_FETCH_ADD, &prev_val, &p_val, &old_val, 4 },
    { TAC_ATOMIC_LOAD, &seen_val, &p_val, NULL, 4 },
    { TAC_ATOMIC_FETCH_ADD, NULL, &p_val, &seen_val, 0 },
    { TAC_ATOMIC_FETCH_ADD, NULL, &p_val, &const_narrow, 0 },
    { TAC_ATOMIC_STORE, NULL, &p_val, &const_3, 4 },
    { TAC_ATOMIC_LOAD, &first_val, &p_val, NULL, 0 },
  };
  size_t next = 3;
  for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
    tac_init_instr(&body[next], TACBUILTIN);
    body[next++].instr.tac_builtin = builtins[i];
  }

  // A plain load must see what the atomic store left behind.
  tac_init_instr(&body[next], TACLOAD);
  body[next].instr.tac_load.dst = &second_val;
  body[next].instr.tac_load.src_ptr = &p_val;
  body[next++].instr.tac_load.offset = 4;
  tac_init_instr(&body[next], TACRETURN);
  for (size_t i = 0; i + 1 < kInstrCount; i++) {
    tac_link_instr(&body[i], &body[i + 1]);
  }

  struct TopLevel main_func;
  tac_init_func(&main_func, &main_name, &body[0], &body[kInstrCount - 1], NULL, 0);
  struct TACProg prog = {0};
  prog.head = &main_func;
  prog.tail = &main_func;

  struct {
    const char* name;
    struct Val* returned;
    int expected;
  } cases[] = {
    { "atomic exchange returns the old word", &old_val, 10 },
    { "atomic fetch-add returns the old word", &prev_val, 7 },
    { "atomic load sees the sum", &seen_val, 7 + 10 },
    { "atomic fetch-add without a result adds, all 32 bits", &first_val, 42 + 7 + 10 + 65535 },
    { "atomic store writes the word", &second_val, 3 },
  };
  bool ok = true;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    body[kInstrCount - 1].instr.tac_return.src = cases[i].returned;
    ok = tac_expect_result(cases[i].name, tac_interpret_prog(&prog), cases[i].expected) && ok;
  }
  return ok;
}

// Check a constant-folding replacement and its typed result.
// expected_dst/type/value describe the required TACCOPY.
// Returns true when all replacement fields match.
static bool tac_expect_folded_constant(const char* name,
                                       struct TACInstr* instr,
                                       struct Val* expected_dst,
                                       struct Type* expected_type,
                                       uint64_t expected_value) {
  struct TACInstr* folded = constant_fold(tac_instr_list(instr)).head;
  if (folded != NULL && folded != instr && folded->type == TACCOPY &&
      folded->instr.tac_copy.dst == expected_dst &&
      folded->instr.tac_copy.src != NULL &&
      folded->instr.tac_copy.src->val_type == CONSTANT &&
      folded->instr.tac_copy.src->type == expected_type &&
      folded->instr.tac_copy.src->val.const_value == expected_value) {
    return true;
  }

  printf("constant-folding test %s failed: expected a typed constant copy "
         "with value 0x%016llx\n",
         name, (unsigned long long)expected_value);
  return false;
}

/*
Verify constant folding for operand selection, integer signedness,
truncation, sign extension, and fused conditional jumps.
Constants use TAC's raw-bit representation when checking the folded forms.
*/
static bool tac_test_constant_folding(void) {
  struct Type long_type = { .type = LONG_TYPE };
  struct Type uint_type = { .type = UINT_TYPE };
  struct Type uchar_type = { .type = UCHAR_TYPE };
  struct Type schar_type = { .type = SCHAR_TYPE };
  struct Slice dst_name = tac_slice_literal("fold.dst");
  struct Slice right_name = tac_slice_literal("fold.right");
  struct Slice target_name = tac_slice_literal("fold.target");
  struct Val int_dst = tac_val_var(&dst_name, &kTestIntType);
  struct Val long_dst = tac_val_var(&dst_name, &long_type);
  struct Val uchar_dst = tac_val_var(&dst_name, &uchar_type);
  struct Val variable_right = tac_val_var(&right_name, &kTestIntType);
  struct Val one = tac_val_const(1, &kTestIntType);
  struct Val two = tac_val_const(2, &kTestIntType);
  struct Val minus_seven_bits =
      tac_val_const_bits(UINT64_C(0xfffffff9), &kTestIntType);
  struct Val minus_twenty_thousand_bits =
      tac_val_const_bits(UINT64_C(0xffffb1e0), &kTestIntType);
  struct Val int_min_bits =
      tac_val_const_bits(UINT64_C(0x80000000), &kTestIntType);
  struct Val minus_one_bits =
      tac_val_const_bits(UINT64_C(0xffffffff), &kTestIntType);
  struct Val uint_max = tac_val_const_bits(UINT64_C(0xffffffff), &uint_type);
  struct Val uint_zero = tac_val_const_bits(UINT64_C(0), &uint_type);
  struct Val all_bits = tac_val_const_bits(UINT64_MAX, &long_type);
  struct Val signed_byte_min = tac_val_const_bits(UINT64_C(0x80), &schar_type);
  struct TACInstr instr;
  bool ok = true;

  arena_init(1024);

  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_MOV;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &one;
  instr.instr.tac_binary.src2 = &variable_right;
  struct TACInstr* folded_move = constant_fold(tac_instr_list(&instr)).head;
  if (folded_move == NULL || folded_move == &instr ||
      folded_move->type != TACCOPY ||
      folded_move->instr.tac_copy.dst != &int_dst ||
      folded_move->instr.tac_copy.src != &variable_right) {
    printf("constant-folding test ALU_MOV failed: expected the second operand "
           "to be copied\n");
    ok = false;
  }

  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_SDIV;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &minus_seven_bits;
  instr.instr.tac_binary.src2 = &two;
  ok = tac_expect_folded_constant("signed division", &instr, &int_dst,
                                  &kTestIntType, UINT64_MAX - UINT64_C(2)) && ok;

  // `int /= long` is lowered as an int-typed SDiv with a long divisor; C
  // divides in long, so 2147483647 / -34359738367 is 0. Narrowing the divisor
  // to int first would divide by 1 and leave the dividend unchanged.
  struct Val int_max = tac_val_const(2147483647, &kTestIntType);
  struct Val wide_divisor = tac_val_const_bits((uint64_t)(int64_t)-34359738367LL, &long_type);
  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_SDIV;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &int_max;
  instr.instr.tac_binary.src2 = &wide_divisor;
  ok = tac_expect_folded_constant("division by a wider operand", &instr, &int_dst,
                                  &kTestIntType, 0) && ok;

  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_ASR;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &minus_twenty_thousand_bits;
  instr.instr.tac_binary.src2 = &two;
  ok = tac_expect_folded_constant("arithmetic right shift", &instr, &int_dst,
                                  &kTestIntType,
                                  (uint64_t)(int64_t)-5000) && ok;

  tac_init_instr(&instr, TACTRUNC);
  instr.instr.tac_trunc.dst = &int_dst;
  instr.instr.tac_trunc.src = &all_bits;
  instr.instr.tac_trunc.target_size = sizeof(uint32_t);
  ok = tac_expect_folded_constant("signed truncation", &instr, &int_dst,
                                  &kTestIntType, UINT64_MAX) && ok;

  tac_init_instr(&instr, TACTRUNC);
  instr.instr.tac_trunc.dst = &uchar_dst;
  instr.instr.tac_trunc.src = &all_bits;
  instr.instr.tac_trunc.target_size = sizeof(uint8_t);
  ok = tac_expect_folded_constant("unsigned truncation", &instr, &uchar_dst,
                                  &uchar_type, UINT64_C(0xff)) && ok;

  tac_init_instr(&instr, TACEXTEND);
  instr.instr.tac_extend.dst = &long_dst;
  instr.instr.tac_extend.src = &signed_byte_min;
  instr.instr.tac_extend.src_size = sizeof(uint8_t);
  ok = tac_expect_folded_constant("sign extension", &instr, &long_dst,
                                  &long_type,
                                  (uint64_t)(int64_t)-128) && ok;

  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_SDIV;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &one;
  struct Val zero = tac_val_const(0, &kTestIntType);
  instr.instr.tac_binary.src2 = &zero;
  if (constant_fold(tac_instr_list(&instr)).head != &instr) {
    printf("constant-folding test division by zero failed: undefined "
           "operation must remain unfolded\n");
    ok = false;
  }

  tac_init_instr(&instr, TACBINARY);
  instr.instr.tac_binary.alu_op = ALU_SDIV;
  instr.instr.tac_binary.dst = &int_dst;
  instr.instr.tac_binary.src1 = &int_min_bits;
  instr.instr.tac_binary.src2 = &minus_one_bits;
  if (constant_fold(tac_instr_list(&instr)).head != &instr) {
    printf("constant-folding test signed division overflow failed: undefined "
           "operation must remain unfolded\n");
    ok = false;
  }

  tac_init_instr(&instr, TACCOND_JUMP);
  instr.instr.tac_cond_jump.src1 = &minus_one_bits;
  instr.instr.tac_cond_jump.src2 = &zero;
  instr.instr.tac_cond_jump.condition = CondL;
  instr.instr.tac_cond_jump.label = &target_name;
  struct TACInstr* folded_jump = constant_fold(tac_instr_list(&instr)).head;
  if (folded_jump == NULL || folded_jump == &instr ||
      folded_jump->type != TACJUMP ||
      folded_jump->instr.tac_jump.label != &target_name) {
    printf("constant-folding test signed conditional jump failed: expected "
           "an unconditional jump\n");
    ok = false;
  }

  struct TACInstr return_after_jump;
  tac_init_instr(&instr, TACCOND_JUMP);
  tac_init_instr(&return_after_jump, TACRETURN);
  instr.instr.tac_cond_jump.src1 = &uint_max;
  instr.instr.tac_cond_jump.src2 = &uint_zero;
  instr.instr.tac_cond_jump.condition = CondB;
  instr.instr.tac_cond_jump.label = &target_name;
  return_after_jump.instr.tac_return.src = &one;
  tac_link_instr(&instr, &return_after_jump);
  struct TACInstrList fallthrough_body = {&instr, &return_after_jump};
  struct TACInstrList folded_fallthrough = constant_fold(fallthrough_body);
  if (folded_fallthrough.head != &return_after_jump ||
      folded_fallthrough.last != &return_after_jump) {
    printf("constant-folding test unsigned conditional jump failed: expected "
           "the never-taken jump to be removed, leaving the return as both "
           "head and tail\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

// Check one expected result from TAC body comparison.
// Returns true when compare_bodies produces expected.
static bool tac_expect_body_comparison(const char* name, struct TACInstr* left,
                                       struct TACInstr* right, bool expected) {
  bool actual = compare_bodies(left, right);
  if (actual == expected) {
    return true;
  }
  printf("TAC comparison test %s failed: expected %s, got %s\n",
         name, expected ? "equal" : "different", actual ? "equal" : "different");
  return false;
}

/*
Verify equality for every TAC instruction payload by changing each field in
turn. TAC references intentionally compare by pointer identity.
*/
static bool tac_test_compare_bodies(void) {
  const size_t kFirstCount = 1;
  const size_t kSecondCount = 2;
  const int kFirstOffset = 4;
  const int kSecondOffset = 8;
  const size_t kFirstSize = 2;
  const size_t kSecondSize = 4;
  struct Slice first_name = tac_slice_literal("first");
  struct Slice second_name = tac_slice_literal("second");
  struct Val first_val = tac_val_var(&first_name, &kTestIntType);
  struct Val second_val = tac_val_var(&second_name, &kTestIntType);
  struct Val first_args[1] = { first_val };
  struct Val second_args[1] = { second_val };
  char first_loc;
  char second_loc;
  struct TACInstr left;
  struct TACInstr right;
  struct TACInstr extra;
  bool ok = true;

#define EXPECT_MATCH() do {                                                        \
    right = left;                                                                 \
    ok = tac_expect_body_comparison("identical payload", &left, &right, true)     \
         && ok;                                                                   \
  } while (false)
#define EXPECT_FIELD_DIFFERENT(FIELD, VALUE) do {                                 \
    right = left;                                                                 \
    right.FIELD = (VALUE);                                                        \
    ok = tac_expect_body_comparison(#FIELD, &left, &right, false) && ok;          \
  } while (false)

  ok = tac_expect_body_comparison("empty bodies", NULL, NULL, true) && ok;

  tac_init_instr(&left, TACRETURN);
  left.instr.tac_return.src = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_return.src, &second_val);

  tac_init_instr(&left, TACUNARY);
  left.instr.tac_unary.op = NEGATE;
  left.instr.tac_unary.dst = &first_val;
  left.instr.tac_unary.src = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_unary.op, BOOL_NOT);
  EXPECT_FIELD_DIFFERENT(instr.tac_unary.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_unary.src, &second_val);

  tac_init_instr(&left, TACBINARY);
  left.instr.tac_binary.alu_op = ALU_ADD;
  left.instr.tac_binary.dst = &first_val;
  left.instr.tac_binary.src1 = &first_val;
  left.instr.tac_binary.src2 = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_binary.alu_op, ALU_SUB);
  EXPECT_FIELD_DIFFERENT(instr.tac_binary.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_binary.src1, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_binary.src2, &second_val);

  tac_init_instr(&left, TACCOND_JUMP);
  left.instr.tac_cond_jump.src1 = &first_val;
  left.instr.tac_cond_jump.src2 = &first_val;
  left.instr.tac_cond_jump.condition = CondE;
  left.instr.tac_cond_jump.label = &first_name;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_cond_jump.src1, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_cond_jump.src2, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_cond_jump.condition, CondNE);
  EXPECT_FIELD_DIFFERENT(instr.tac_cond_jump.label, &second_name);

  tac_init_instr(&left, TACJUMP);
  left.instr.tac_jump.label = &first_name;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_jump.label, &second_name);

  tac_init_instr(&left, TACLABEL);
  left.instr.tac_label.label = &first_name;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_label.label, &second_name);

  tac_init_instr(&left, TACCOPY);
  left.instr.tac_copy.dst = &first_val;
  left.instr.tac_copy.src = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_copy.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy.src, &second_val);

  tac_init_instr(&left, TACCALL);
  left.instr.tac_call.func_name = &first_name;
  left.instr.tac_call.dst = &first_val;
  left.instr.tac_call.args = first_args;
  left.instr.tac_call.num_args = kFirstCount;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_call.func_name, &second_name);
  EXPECT_FIELD_DIFFERENT(instr.tac_call.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_call.args, second_args);
  EXPECT_FIELD_DIFFERENT(instr.tac_call.num_args, kSecondCount);

  tac_init_instr(&left, TACCALL_INDIRECT);
  left.instr.tac_call_indirect.func = &first_val;
  left.instr.tac_call_indirect.dst = &first_val;
  left.instr.tac_call_indirect.args = first_args;
  left.instr.tac_call_indirect.num_args = kFirstCount;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_call_indirect.func, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_call_indirect.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_call_indirect.args, second_args);
  EXPECT_FIELD_DIFFERENT(instr.tac_call_indirect.num_args, kSecondCount);

  tac_init_instr(&left, TACGET_ADDRESS);
  left.instr.tac_get_address.dst = &first_val;
  left.instr.tac_get_address.src = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_get_address.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_get_address.src, &second_val);

  tac_init_instr(&left, TACLOAD);
  left.instr.tac_load.dst = &first_val;
  left.instr.tac_load.src_ptr = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_load.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_load.src_ptr, &second_val);

  tac_init_instr(&left, TACSTORE);
  left.instr.tac_store.dst_ptr = &first_val;
  left.instr.tac_store.src = &first_val;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_store.dst_ptr, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_store.src, &second_val);

  tac_init_instr(&left, TACCOPY_TO_OFFSET);
  left.instr.tac_copy_to_offset.dst = &first_name;
  left.instr.tac_copy_to_offset.src = &first_val;
  left.instr.tac_copy_to_offset.offset = kFirstOffset;
  left.instr.tac_copy_to_offset.dst_type = &kTestIntType;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_to_offset.dst, &second_name);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_to_offset.src, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_to_offset.offset, kSecondOffset);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_to_offset.dst_type, &kTestPtrType);

  tac_init_instr(&left, TACCOPY_FROM_OFFSET);
  left.instr.tac_copy_from_offset.dst = &first_val;
  left.instr.tac_copy_from_offset.src = &first_name;
  left.instr.tac_copy_from_offset.offset = kFirstOffset;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_from_offset.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_from_offset.src, &second_name);
  EXPECT_FIELD_DIFFERENT(instr.tac_copy_from_offset.offset, kSecondOffset);

  tac_init_instr(&left, TACBOUNDARY);
  left.instr.tac_boundary.loc = &first_loc;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_boundary.loc, &second_loc);

  tac_init_instr(&left, TACTRUNC);
  left.instr.tac_trunc.dst = &first_val;
  left.instr.tac_trunc.src = &first_val;
  left.instr.tac_trunc.target_size = kFirstSize;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_trunc.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_trunc.src, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_trunc.target_size, kSecondSize);

  tac_init_instr(&left, TACEXTEND);
  left.instr.tac_extend.dst = &first_val;
  left.instr.tac_extend.src = &first_val;
  left.instr.tac_extend.src_size = kFirstSize;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_extend.dst, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_extend.src, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_extend.src_size, kSecondSize);

  tac_init_instr(&left, TACBUILTIN);
  left.instr.tac_builtin.op = TAC_ATOMIC_EXCHANGE;
  left.instr.tac_builtin.dst = &first_val;
  left.instr.tac_builtin.addr = &first_val;
  left.instr.tac_builtin.value = &first_val;
  left.instr.tac_builtin.offset = kFirstOffset;
  EXPECT_MATCH();
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.op, TAC_ATOMIC_FETCH_ADD);
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.dst, &second_val);
  // A result that became unused is a change the optimizer must see.
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.dst, NULL);
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.addr, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.value, &second_val);
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.offset, kSecondOffset);
  // The control register or core of a privileged builtin.
  EXPECT_FIELD_DIFFERENT(instr.tac_builtin.number, 3);

  tac_init_instr(&right, TACRETURN);
  ok = tac_expect_body_comparison("instruction type", &left, &right, false) && ok;
  tac_init_instr(&extra, TACRETURN);
  left.next = &extra;
  ok = tac_expect_body_comparison("body length", &left, &right, false) && ok;

#undef EXPECT_FIELD_DIFFERENT
#undef EXPECT_MATCH

  return ok;
}

/*
Verify that TAC-to-CFG-to-TAC round trips are idempotent and that
CFG-to-TAC rebuilding is repeatable and non-destructive.
Two complete round trips must equal the input, keep valid tail links, and leave
each CFG block independently terminated. build_cfg preserves TAC layout order.
*/
static bool tac_test_cfg_rebuild(void) {
  const unsigned kExpectedNodeCount = 5;
  const unsigned kExpectedInstrCount = 5;
  const size_t kArenaBlockSize = 1024;
  struct Slice target_name = tac_slice_literal("target");
  struct Val zero = tac_val_const(0, &kTestIntType);
  struct Val one = tac_val_const(1, &kTestIntType);
  struct Val condition = tac_val_const(1, &kTestIntType);
  struct TACInstr cond_jump;
  struct TACInstr return_false;
  struct TACInstr label;
  struct TACInstr copy;
  struct TACInstr return_true;
  bool ok = true;

  arena_init(kArenaBlockSize);

  tac_init_instr(&copy, TACCOPY);
  copy.instr.tac_copy.dst = &condition;
  copy.instr.tac_copy.src = &one;
  tac_init_instr(&cond_jump, TACCOND_JUMP);
  cond_jump.instr.tac_cond_jump.src1 = &condition;
  cond_jump.instr.tac_cond_jump.src2 = &zero;
  cond_jump.instr.tac_cond_jump.condition = CondNE;
  cond_jump.instr.tac_cond_jump.label = &target_name;
  tac_init_instr(&return_false, TACRETURN);
  return_false.instr.tac_return.src = &zero;
  tac_init_instr(&label, TACLABEL);
  label.instr.tac_label.label = &target_name;
  tac_init_instr(&return_true, TACRETURN);
  return_true.instr.tac_return.src = &one;

  copy.next = &cond_jump;
  cond_jump.next = &return_false;
  return_false.next = &label;
  label.next = &return_true;

  struct CFG* cfg = build_cfg(&copy);
  if (cfg == NULL || cfg->num_nodes != kExpectedNodeCount) {
    printf("CFG rebuild test setup failed: expected %u CFG nodes\n",
           kExpectedNodeCount);
    arena_destroy();
    return false;
  }

  struct TACInstrList first_list = rebuild_body(cfg);
  struct TACInstr* first = first_list.head;
  struct TACInstr* second = rebuild_body(cfg).head;
  if (!compare_bodies(&copy, first) || !compare_bodies(first, second)) {
    printf("CFG rebuild test failed: repeated rebuilds changed TAC instruction order\n");
    ok = false;
  }
  if (first == second || first == cfg->nodes[1]->body.head) {
    printf("CFG rebuild test failed: rebuilt TAC must use detached instruction copies\n");
    ok = false;
  }

  struct CFG* second_cfg = build_cfg(first);
  struct TACInstr* second_round_trip = rebuild_body(second_cfg).head;
  if (!compare_bodies(first, second_round_trip)) {
    printf("CFG rebuild test failed: a second TAC-to-CFG-to-TAC round trip "
           "changed the body\n");
    ok = false;
  }
  if (second_round_trip == first) {
    printf("CFG rebuild test failed: the second round trip reused its input list\n");
    ok = false;
  }

  unsigned instr_count = 0;
  struct TACInstr* rebuilt_tail = NULL;
  for (struct TACInstr* instr = first; instr != NULL; instr = instr->next) {
    rebuilt_tail = instr;
    instr_count++;
  }
  if (instr_count != kExpectedInstrCount || first == NULL ||
      rebuilt_tail == NULL || rebuilt_tail->next != NULL ||
      first_list.last != rebuilt_tail) {
    printf("CFG rebuild test failed: expected %u instructions in a well-formed list\n",
           kExpectedInstrCount);
    ok = false;
  }

  for (unsigned i = 1; i + 1 < cfg->num_nodes; i++) {
    struct CFGNode* block = cfg->nodes[i];
    if (block->body.last == NULL || block->body.last->next != NULL) {
      printf("CFG rebuild test failed: rebuilding mutated basic block %u\n", i);
      ok = false;
    }
  }

  arena_destroy();
  return ok;
}

/*
Verify that TAC instruction-copy helpers allocate independent instruction and
list links while preserving the shared operand pointers of a shallow copy.
*/
static bool tac_test_copy_instr_list(void) {
  const size_t kArenaBlockSize = 1024;
  struct Val zero = tac_val_const(0, &kTestIntType);
  struct Val one = tac_val_const(1, &kTestIntType);
  struct TACInstr first;
  struct TACInstr second;
  bool ok = true;

  tac_init_instr(&first, TACCOPY);
  first.instr.tac_copy.dst = &zero;
  first.instr.tac_copy.src = &one;
  tac_init_instr(&second, TACRETURN);
  second.instr.tac_return.src = &zero;
  tac_link_instr(&first, &second);

  arena_init(kArenaBlockSize);

  struct TACInstr* first_copy = copy_instr(&first);
  if (first_copy == &first || first_copy->next != NULL ||
      first_copy->type != first.type ||
      first_copy->instr.tac_copy.dst != first.instr.tac_copy.dst ||
      first_copy->instr.tac_copy.src != first.instr.tac_copy.src) {
    printf("TAC instruction copy test failed: expected a detached shallow copy\n");
    ok = false;
  }

  struct TACInstrList source = {&first, &second};
  struct TACInstrList list_copy = copy_instr_list(source);
  if (list_copy.head == NULL || list_copy.last == NULL ||
      list_copy.head == &first || list_copy.last == &second ||
      list_copy.head->next != list_copy.last || list_copy.last->next != NULL ||
      list_copy.head->instr.tac_copy.dst != &zero ||
      list_copy.head->instr.tac_copy.src != &one ||
      list_copy.last->instr.tac_return.src != &zero ||
      first.next != &second || second.next != NULL) {
    printf("TAC instruction-list copy test failed: expected independent links "
           "and shared operands\n");
    ok = false;
  }

  struct TACInstrList empty_copy = copy_instr_list(tac_instr_list(NULL));
  if (empty_copy.head != NULL || empty_copy.last != NULL) {
    printf("TAC instruction-list copy test failed: expected an empty copy\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

/*
Verify that copying a TAC value allocates a distinct value while retaining the
shared type and variable-name pointers of a shallow copy.
*/
static bool tac_test_copy_val(void) {
  const size_t kArenaBlockSize = 1024;
  struct Slice name = tac_slice_literal("source");
  struct Val source = tac_val_var(&name, &kTestIntType);
  bool ok = true;

  arena_init(kArenaBlockSize);
  struct Val* copy = copy_val(&source);
  if (copy == NULL || copy == &source || copy->val_type != VARIABLE ||
      copy->val.var_name != source.val.var_name || copy->type != source.type) {
    printf("TAC value copy test failed: expected an allocated shallow copy\n");
    ok = false;
  }
  if (copy_val(NULL) != NULL) {
    printf("TAC value copy test failed: expected NULL input to return NULL\n");
    ok = false;
  }
  arena_destroy();
  return ok;
}

/*
Classify names by symbol-table storage: static vars are true,
locals, static consts, functions, and missing names are false.
*/
static bool tac_test_is_static_var(void) {
  const size_t kSymbolBuckets = 8;
  struct Slice static_name = tac_slice_literal("static_x");
  struct Slice local_name = tac_slice_literal("local_x");
  struct Slice const_name = tac_slice_literal("const_x");
  struct Slice fun_name = tac_slice_literal("fun_x");
  struct Slice missing_name = tac_slice_literal("missing_x");
  struct IdentAttr static_attrs = {STATIC_ATTR, true, STATIC, {NO_INIT, NULL}, NULL};
  struct IdentAttr local_attrs = {LOCAL_ATTR, true, NONE, {NO_INIT, NULL}, NULL};
  struct IdentAttr const_attrs = {CONST_ATTR, true, STATIC, {NO_INIT, NULL}, NULL};
  struct IdentAttr fun_attrs = {FUN_ATTR, true, NONE, {NO_INIT, NULL}, NULL};
  struct SymbolTable* saved_table = global_symbol_table;
  bool ok = true;

  arena_init(1024);
  global_symbol_table = create_symbol_table(kSymbolBuckets);
  symbol_table_insert(global_symbol_table, &static_name, &kTestIntType, &static_attrs);
  symbol_table_insert(global_symbol_table, &local_name, &kTestIntType, &local_attrs);
  symbol_table_insert(global_symbol_table, &const_name, &kTestIntType, &const_attrs);
  symbol_table_insert(global_symbol_table, &fun_name, &kTestIntType, &fun_attrs);

  if (!is_static_var(&static_name)) {
    printf("is_static_var test failed: STATIC_ATTR variable should be static\n");
    ok = false;
  }
  if (is_static_var(&local_name)) {
    printf("is_static_var test failed: LOCAL_ATTR variable should not be static\n");
    ok = false;
  }
  if (is_static_var(&const_name)) {
    printf("is_static_var test failed: CONST_ATTR symbol should not be a static variable\n");
    ok = false;
  }
  if (is_static_var(&fun_name)) {
    printf("is_static_var test failed: function symbol should not be a static variable\n");
    ok = false;
  }
  if (is_static_var(&missing_name)) {
    printf("is_static_var test failed: missing symbol should not be static\n");
    ok = false;
  }
  if (is_static_var(NULL)) {
    printf("is_static_var test failed: NULL should not be static\n");
    ok = false;
  }

  global_symbol_table = saved_table;
  arena_destroy();
  return ok;
}

/*
Verify SliceList append, equality-based membership, and node copy sharing.
*/
static bool tac_test_slice_list(void) {
  struct Slice first = tac_slice_literal("first");
  struct Slice second = tac_slice_literal("second");
  struct Slice first_again = tac_slice_literal("first");
  struct Slice missing = tac_slice_literal("missing");
  struct SliceList list = {0};
  bool ok = true;

  arena_init(1024);
  slice_list_add(&list, &first);
  slice_list_add(&list, &second);
  slice_list_add(&list, NULL);

  if (list.head == NULL || list.last == NULL || list.head->next != list.last ||
      list.last->next != NULL) {
    printf("slice_list test failed: expected two linked nodes after two adds\n");
    ok = false;
  }
  if (!slice_list_contains(list, &first) || !slice_list_contains(list, &first_again) ||
      !slice_list_contains(list, &second)) {
    printf("slice_list test failed: added slices should be found by equality\n");
    ok = false;
  }
  if (slice_list_contains(list, &missing) || slice_list_contains(list, NULL)) {
    printf("slice_list test failed: missing and NULL slices should not be found\n");
    ok = false;
  }

  struct SliceList copied = copy_slice_list(list);
  if (copied.head == NULL || copied.head == list.head || copied.head->slice != list.head->slice ||
      !slice_list_contains(copied, &second)) {
    printf("slice_list test failed: copy should duplicate nodes and share slice pointers\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

/*
Copy recording is type-safe for identical types, char/signed char, and
constant 0 (including null pointers). Signedness-only matches such as
int vs unsigned or unsigned vs pointer are not safe.
*/
static bool tac_test_copy_is_type_safe(void) {
  struct Slice x_name = tac_slice_literal("x");
  struct Slice y_name = tac_slice_literal("y");
  struct Val int_x = tac_val_var(&x_name, &kTestIntType);
  struct Val int_y = tac_val_var(&y_name, &kTestIntType);
  struct Val uint_x = tac_val_var(&x_name, &kTestUintType);
  struct Val char_x = tac_val_var(&x_name, &kTestCharType);
  struct Val schar_y = tac_val_var(&y_name, &kTestScharType);
  struct Val int_ptr = tac_val_var(&x_name, &kTestPtrType);
  struct Val uint_ptr = tac_val_var(&y_name, &kTestUintPtrType);
  struct Val zero_int = tac_val_const(0, &kTestIntType);
  struct Val five_int = tac_val_const(5, &kTestIntType);
  bool ok = true;

  if (!copy_is_type_safe(&int_y, &int_x)) {
    printf("copy_is_type_safe test failed: identical int types should be safe\n");
    ok = false;
  }
  if (copy_is_type_safe(&int_y, &uint_x)) {
    printf("copy_is_type_safe test failed: int to unsigned must not be recorded\n");
    ok = false;
  }
  if (!copy_is_type_safe(&char_x, &schar_y)) {
    printf("copy_is_type_safe test failed: char and signed char should be safe\n");
    ok = false;
  }
  if (copy_is_type_safe(&int_ptr, &uint_x)) {
    printf("copy_is_type_safe test failed: pointer to unsigned must not be recorded\n");
    ok = false;
  }
  if (copy_is_type_safe(&int_ptr, &uint_ptr)) {
    printf("copy_is_type_safe test failed: pointers to different types must not be recorded\n");
    ok = false;
  }
  if (!copy_is_type_safe(&zero_int, &int_ptr)) {
    printf("copy_is_type_safe test failed: constant 0 to a pointer should be safe\n");
    ok = false;
  }
  if (copy_is_type_safe(&five_int, &int_ptr)) {
    printf("copy_is_type_safe test failed: nonzero int to a pointer must not be recorded\n");
    ok = false;
  }
  if (copy_is_type_safe(NULL, &int_x) || copy_is_type_safe(&int_y, NULL)) {
    printf("copy_is_type_safe test failed: NULL operands should not be safe\n");
    ok = false;
  }
  return ok;
}

/*
Aliased vars include statics and address-taken locals, with each name once.
A second GetAddress of the same local, and GetAddress of a static already
taken from the symbol table, must not create duplicates. Locals that are
not address-taken stay out of the list.
*/
static bool tac_test_get_aliased_vars(void) {
  const size_t kSymbolBuckets = 8;
  struct Slice static_name = tac_slice_literal("static_x");
  struct Slice local_name = tac_slice_literal("local_x");
  struct Slice other_local = tac_slice_literal("other_local");
  struct IdentAttr static_attrs = {STATIC_ATTR, true, STATIC, {NO_INIT, NULL}, NULL};
  struct IdentAttr local_attrs = {LOCAL_ATTR, true, NONE, {NO_INIT, NULL}, NULL};
  struct Val local_val = tac_val_var(&local_name, &kTestIntType);
  struct Val static_val = tac_val_var(&static_name, &kTestIntType);
  struct Val ptr_val = tac_val_var(&other_local, &kTestPtrType);
  struct TACInstr get_local;
  struct TACInstr get_local_again;
  struct TACInstr get_static;
  struct SymbolTable* saved_table = global_symbol_table;
  bool ok = true;

  arena_init(1024);
  global_symbol_table = create_symbol_table(kSymbolBuckets);
  symbol_table_insert(global_symbol_table, &static_name, &kTestIntType, &static_attrs);
  symbol_table_insert(global_symbol_table, &local_name, &kTestIntType, &local_attrs);
  symbol_table_insert(global_symbol_table, &other_local, &kTestPtrType, &local_attrs);

  tac_init_instr(&get_local, TACGET_ADDRESS);
  get_local.instr.tac_get_address.dst = &ptr_val;
  get_local.instr.tac_get_address.src = &local_val;
  tac_init_instr(&get_local_again, TACGET_ADDRESS);
  get_local_again.instr.tac_get_address.dst = &ptr_val;
  get_local_again.instr.tac_get_address.src = &local_val;
  tac_init_instr(&get_static, TACGET_ADDRESS);
  get_static.instr.tac_get_address.dst = &ptr_val;
  get_static.instr.tac_get_address.src = &static_val;
  tac_link_instr(&get_local, &get_local_again);
  tac_link_instr(&get_local_again, &get_static);

  struct SliceList aliased = get_aliased_vars(&get_local, get_static_vars());
  unsigned count = 0;
  for (struct SliceListNode* node = aliased.head; node != NULL; node = node->next) {
    count++;
  }

  if (count != 2) {
    printf("get_aliased_vars test failed: expected 2 unique names, got %u\n", count);
    ok = false;
  }
  if (!slice_list_contains(aliased, &static_name)) {
    printf("get_aliased_vars test failed: static variables must be treated as aliased\n");
    ok = false;
  }
  if (!slice_list_contains(aliased, &local_name)) {
    printf("get_aliased_vars test failed: address-taken locals must be treated as aliased\n");
    ok = false;
  }
  if (slice_list_contains(aliased, &other_local)) {
    printf("get_aliased_vars test failed: locals that are not address-taken should not be aliased\n");
    ok = false;
  }

  global_symbol_table = saved_table;
  arena_destroy();
  return ok;
}

/*
Copy propagation must rewrite call arguments copy-on-write.

CFG instructions are shallow copies, so a call's argument array is shared
with the body the CFG was built from. The optimizer's fixed-point check
compares argument arrays by pointer, so rewriting the shared array in place
both corrupts the earlier body and hides the change from that check.

TAC:
  x = a
  r = f(x)
  return r
After copy propagation the CFG call must read f(a) through a new array while
the original array still holds x.
*/
static bool tac_test_copy_prop_args_copy_on_write(void) {
  struct Slice a_name = tac_slice_literal("a");
  struct Slice x_name = tac_slice_literal("x");
  struct Slice r_name = tac_slice_literal("r");
  struct Slice f_name = tac_slice_literal("f");
  struct Val a_val = tac_val_var(&a_name, &kTestIntType);
  struct Val x_val = tac_val_var(&x_name, &kTestIntType);
  struct Val r_val = tac_val_var(&r_name, &kTestIntType);
  struct Val args[1];
  args[0] = x_val;
  struct TACInstr copy_instr;
  struct TACInstr call_instr;
  struct TACInstr ret_instr;
  struct SliceList no_aliased = {NULL, NULL};
  bool ok = true;

  arena_init(1024);
  tac_init_instr(&copy_instr, TACCOPY);
  copy_instr.instr.tac_copy.dst = &x_val;
  copy_instr.instr.tac_copy.src = &a_val;
  tac_init_instr(&call_instr, TACCALL);
  call_instr.instr.tac_call.func_name = &f_name;
  call_instr.instr.tac_call.dst = &r_val;
  call_instr.instr.tac_call.args = args;
  call_instr.instr.tac_call.num_args = 1;
  tac_init_instr(&ret_instr, TACRETURN);
  ret_instr.instr.tac_return.src = &r_val;
  tac_link_instr(&copy_instr, &call_instr);
  tac_link_instr(&call_instr, &ret_instr);

  struct CFG* cfg = copy_prop(build_cfg(&copy_instr), no_aliased);
  struct TACInstr* rewritten = NULL;
  for (unsigned i = 0; i < cfg->num_nodes; i++) {
    for (struct TACInstr* instr = cfg->nodes[i]->body.head; instr != NULL; instr = instr->next) {
      if (instr->type == TACCALL) {
        rewritten = instr;
      }
    }
  }

  if (!compare_slice_to_slice(args[0].val.var_name, &x_name)) {
    printf("copy_prop args test failed: the shared argument array was modified in place; "
           "earlier bodies and the fixed-point check would see the rewrite\n");
    ok = false;
  }
  if (rewritten == NULL) {
    printf("copy_prop args test failed: the call instruction disappeared from the CFG\n");
    ok = false;
  } else if (rewritten->instr.tac_call.args == args) {
    printf("copy_prop args test failed: a rewritten call must use a new argument array "
           "so compare_instrs detects the change\n");
    ok = false;
  } else if (!compare_slice_to_slice(rewritten->instr.tac_call.args[0].val.var_name, &a_name)) {
    printf("copy_prop args test failed: x = a reaches the call, so f(x) should become f(a)\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

// Make instr the Binary `dst = src1 + src2` and link it after prev.
static void tac_init_add(struct TACInstr* instr, struct TACInstr* prev,
                         struct Val* dst, struct Val* src1, struct Val* src2) {
  tac_init_instr(instr, TACBINARY);
  instr->instr.tac_binary.alu_op = ALU_ADD;
  instr->instr.tac_binary.dst = dst;
  instr->instr.tac_binary.src1 = src1;
  instr->instr.tac_binary.src2 = src2;
  if (prev != NULL) {
    tac_link_instr(prev, instr);
  }
}

/*
Common-subexpression elimination must not reuse a result that has been
assigned since it was computed, or one that holds the expression as another
type.

Compiled C never has these shapes on one straight-line path (a temporary is
assigned once, and every Val of a variable carries the variable's type), so
tests/exec/common_subexpr.c cannot reach them and the TAC is built by hand.

TAC (n is a char; c is read as an int except where marked):
  t = a + b
  t = 0
  u = a + b        t no longer holds a + b: stays a Binary
  n = a + c
  v = a + c        n holds only a byte of a + c: stays a Binary
  w = b + c
  x = b + (char)c  a different value from b + c: stays a Binary
  y = a + b        u still holds a + b: becomes Copy y, u
  return y
*/
static bool tac_test_common_subexpr_stale_results(void) {
  struct Slice a_name = tac_slice_literal("a");
  struct Slice b_name = tac_slice_literal("b");
  struct Slice c_name = tac_slice_literal("c");
  struct Slice t_name = tac_slice_literal("t");
  struct Slice u_name = tac_slice_literal("u");
  struct Slice n_name = tac_slice_literal("n");
  struct Slice v_name = tac_slice_literal("v");
  struct Slice w_name = tac_slice_literal("w");
  struct Slice x_name = tac_slice_literal("x");
  struct Slice y_name = tac_slice_literal("y");
  struct Val a = tac_val_var(&a_name, &kTestIntType);
  struct Val b = tac_val_var(&b_name, &kTestIntType);
  struct Val c = tac_val_var(&c_name, &kTestIntType);
  struct Val c_as_char = tac_val_var(&c_name, &kTestCharType);
  struct Val t = tac_val_var(&t_name, &kTestIntType);
  struct Val u = tac_val_var(&u_name, &kTestIntType);
  struct Val n = tac_val_var(&n_name, &kTestCharType);
  struct Val v = tac_val_var(&v_name, &kTestIntType);
  struct Val w = tac_val_var(&w_name, &kTestIntType);
  struct Val x = tac_val_var(&x_name, &kTestIntType);
  struct Val y = tac_val_var(&y_name, &kTestIntType);
  struct Val zero = tac_val_const(0, &kTestIntType);
  enum { kNumInstrs = 9 };
  struct TACInstr instrs[kNumInstrs];
  struct SliceList no_aliased = {NULL, NULL};
  bool ok = true;

  arena_init(1024);
  tac_init_add(&instrs[0], NULL, &t, &a, &b);
  tac_init_instr(&instrs[1], TACCOPY);
  instrs[1].instr.tac_copy.dst = &t;
  instrs[1].instr.tac_copy.src = &zero;
  tac_link_instr(&instrs[0], &instrs[1]);
  tac_init_add(&instrs[2], &instrs[1], &u, &a, &b);
  tac_init_add(&instrs[3], &instrs[2], &n, &a, &c);
  tac_init_add(&instrs[4], &instrs[3], &v, &a, &c);
  tac_init_add(&instrs[5], &instrs[4], &w, &b, &c);
  tac_init_add(&instrs[6], &instrs[5], &x, &b, &c_as_char);
  tac_init_add(&instrs[7], &instrs[6], &y, &a, &b);
  tac_init_instr(&instrs[8], TACRETURN);
  instrs[8].instr.tac_return.src = &y;
  tac_link_instr(&instrs[7], &instrs[8]);

  struct CFG* cfg = common_subexpr_elim(build_cfg(&instrs[0]), no_aliased);
  struct TACInstr* out[kNumInstrs] = {NULL};
  size_t num_out = 0;
  for (unsigned i = 0; i < cfg->num_nodes; i++) {
    for (struct TACInstr* instr = cfg->nodes[i]->body.head; instr != NULL; instr = instr->next) {
      if (num_out < kNumInstrs) {
        out[num_out] = instr;
      }
      num_out++;
    }
  }

  if (num_out != kNumInstrs) {
    printf("common_subexpr test failed: the pass must keep all %d instructions, found %zu\n",
           kNumInstrs, num_out);
    arena_destroy();
    return false;
  }
  if (out[2]->type != TACBINARY) {
    printf("common_subexpr test failed: u = a + b was taken from t, "
           "but t was assigned 0 after it held a + b\n");
    ok = false;
  }
  if (out[4]->type != TACBINARY) {
    printf("common_subexpr test failed: the int v = a + c was taken from the char n, "
           "which holds only the low byte of the sum\n");
    ok = false;
  }
  if (out[6]->type != TACBINARY) {
    printf("common_subexpr test failed: b + c with c read as a char was taken from "
           "the result of b + c with c read as an int\n");
    ok = false;
  }
  if (out[7]->type != TACCOPY ||
      !compare_slice_to_slice(out[7]->instr.tac_copy.src->val.var_name, &u_name)) {
    printf("common_subexpr test failed: y = a + b should become Copy y, u, "
           "because u still holds a + b\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

/*
Loop rotation must leave a loop alone while a label stands between the top of
the loop and its exit test, and must rotate the same loop without that label.

Something else may jump to such a label, so the instructions around it are not
one run that can be copied to the bottom, and a copy of the label would define
it twice. Rotation works on what the lowering of C produces, which never puts
a label there, so tests/exec/loop_rotation.c cannot reach this shape and the
TAC is built by hand.

TAC:
  Label top
  x = x + one
  Label inside            removed for the second call
  CondJump x == n, done
  Jump top
  Label done
  Return x
*/
static bool tac_test_loop_rotation_label_in_test(void) {
  struct Slice func_name = tac_slice_literal("f");
  struct Slice top_name = tac_slice_literal("top");
  struct Slice inside_name = tac_slice_literal("inside");
  struct Slice done_name = tac_slice_literal("done");
  struct Slice x_name = tac_slice_literal("x");
  struct Slice n_name = tac_slice_literal("n");
  struct Val x = tac_val_var(&x_name, &kTestIntType);
  struct Val n = tac_val_var(&n_name, &kTestIntType);
  struct Val one = tac_val_const(1, &kTestIntType);
  struct TACInstr top, step, inside, test, jump, done, ret;
  bool ok = true;

  arena_init(1024);
  tac_init_instr(&top, TACLABEL);
  top.instr.tac_label.label = &top_name;
  tac_init_add(&step, &top, &x, &x, &one);
  tac_init_instr(&inside, TACLABEL);
  inside.instr.tac_label.label = &inside_name;
  tac_link_instr(&step, &inside);
  tac_init_instr(&test, TACCOND_JUMP);
  test.instr.tac_cond_jump.condition = CondE;
  test.instr.tac_cond_jump.src1 = &x;
  test.instr.tac_cond_jump.src2 = &n;
  test.instr.tac_cond_jump.label = &done_name;
  tac_link_instr(&inside, &test);
  tac_init_instr(&jump, TACJUMP);
  jump.instr.tac_jump.label = &top_name;
  tac_link_instr(&test, &jump);
  tac_init_instr(&done, TACLABEL);
  done.instr.tac_label.label = &done_name;
  tac_link_instr(&jump, &done);
  tac_init_instr(&ret, TACRETURN);
  ret.instr.tac_return.src = &x;
  tac_link_instr(&done, &ret);

  rotate_loops(&top, &func_name);
  if (test.next != &jump || jump.type != TACJUMP || jump.next != &done) {
    printf("loop_rotation test failed: the loop was rotated although a label "
           "stands between its top and its exit test\n");
    ok = false;
  }

  // Without the label the jump back becomes x = x + one; CondJump x != n to
  // a new label placed after the test.
  tac_link_instr(&step, &test);
  rotate_loops(&top, &func_name);
  struct TACInstr* body_label = test.next;
  struct TACInstr* stay = jump.next;
  if (body_label == NULL || body_label->type != TACLABEL || body_label->next != &jump ||
      jump.type != TACBINARY || jump.instr.tac_binary.dst != &x ||
      stay == NULL || stay->type != TACCOND_JUMP || stay->next != &done) {
    printf("loop_rotation test failed: without the label, the jump back should become "
           "a copy of x = x + one and a conditional jump, in front of Label done\n");
    ok = false;
  } else if (stay->instr.tac_cond_jump.condition != CondNE ||
             !compare_slice_to_slice(stay->instr.tac_cond_jump.label,
                                     body_label->instr.tac_label.label)) {
    printf("loop_rotation test failed: the copied test must branch on x != n "
           "to the new label after the original test\n");
    ok = false;
  }

  arena_destroy();
  return ok;
}

/*
Inlining must remap operands without changing the retained callee body.

copy_instr is intentionally shallow, so this covers both pointer operands and
the separately allocated argument array embedded in a copied call. The callee
contains a nested external call to ensure its argument and result operands are
also copied before renaming.
*/
static bool tac_test_inlining_operands_copy_on_write(void) {
  const size_t kSymbolBuckets = 8;
  struct Slice helper_name = tac_slice_literal("helper");
  struct Slice external_name = tac_slice_literal("external");
  struct Slice main_name = tac_slice_literal("main");
  struct Slice param_name = tac_slice_literal("param");
  struct Slice sum_name = tac_slice_literal("sum");
  struct Slice nested_result_name = tac_slice_literal("nested_result");
  struct Slice main_result_name = tac_slice_literal("main_result");
  struct Slice* helper_params[] = {&param_name};
  struct Val param = tac_val_var(&param_name, &kTestIntType);
  struct Val sum = tac_val_var(&sum_name, &kTestIntType);
  struct Val nested_result = tac_val_var(&nested_result_name, &kTestIntType);
  struct Val main_result = tac_val_var(&main_result_name, &kTestIntType);
  struct Val one = tac_val_const(1, &kTestIntType);
  struct Val three = tac_val_const(3, &kTestIntType);
  struct Val external_args[] = {sum};
  struct Val helper_args[] = {three};
  struct TACInstr add;
  struct TACInstr external_call;
  struct TACInstr helper_return;
  struct TACInstr helper_call;
  struct TACInstr main_return;
  struct TopLevel helper;
  struct TopLevel main_func;
  struct IdentAttr local_attrs =
      {LOCAL_ATTR, true, NONE, {NO_INIT, NULL}, NULL};
  struct SymbolTable* saved_table = global_symbol_table;
  bool ok = true;

  tac_init_instr(&add, TACBINARY);
  add.instr.tac_binary.alu_op = ALU_ADD;
  add.instr.tac_binary.dst = &sum;
  add.instr.tac_binary.src1 = &param;
  add.instr.tac_binary.src2 = &one;
  tac_init_instr(&external_call, TACCALL);
  external_call.instr.tac_call.func_name = &external_name;
  external_call.instr.tac_call.dst = &nested_result;
  external_call.instr.tac_call.args = external_args;
  external_call.instr.tac_call.num_args = 1;
  tac_init_instr(&helper_return, TACRETURN);
  helper_return.instr.tac_return.src = &nested_result;
  tac_link_instr(&add, &external_call);
  tac_link_instr(&external_call, &helper_return);

  tac_init_instr(&helper_call, TACCALL);
  helper_call.instr.tac_call.func_name = &helper_name;
  helper_call.instr.tac_call.dst = &main_result;
  helper_call.instr.tac_call.args = helper_args;
  helper_call.instr.tac_call.num_args = 1;
  tac_init_instr(&main_return, TACRETURN);
  main_return.instr.tac_return.src = &main_result;
  tac_link_instr(&helper_call, &main_return);

  tac_init_func(&helper, &helper_name, &add, &helper_return,
                helper_params, 1);
  tac_init_func(&main_func, &main_name, &helper_call, &main_return, NULL, 0);
  helper.next = &main_func;

  struct TACProg prog = {0};
  prog.head = &helper;
  prog.tail = &main_func;

  arena_init(1024);
  global_symbol_table = create_symbol_table(kSymbolBuckets);
  symbol_table_insert(global_symbol_table, &param_name, &kTestIntType,
                      &local_attrs);
  symbol_table_insert(global_symbol_table, &sum_name, &kTestIntType,
                      &local_attrs);
  symbol_table_insert(global_symbol_table, &nested_result_name,
                      &kTestIntType, &local_attrs);
  struct CallGraph call_graph = build_call_graph(&prog);
  perform_inlining(&call_graph);

  if (add.instr.tac_binary.dst != &sum ||
      !compare_slice_to_slice(sum.val.var_name, &sum_name) ||
      add.instr.tac_binary.src1 != &param ||
      !compare_slice_to_slice(param.val.var_name, &param_name)) {
    printf("inlining copy test failed: remapping the copied binary instruction "
           "changed the retained callee operands\n");
    ok = false;
  }
  if (external_call.instr.tac_call.dst != &nested_result ||
      !compare_slice_to_slice(nested_result.val.var_name, &nested_result_name) ||
      external_call.instr.tac_call.args != external_args ||
      !compare_slice_to_slice(external_args[0].val.var_name, &sum_name)) {
    printf("inlining copy test failed: remapping the copied call changed the "
           "retained callee call operands\n");
    ok = false;
  }

  struct TACInstr* copied_call = NULL;
  for (struct TACInstr* instr = main_func.top.tac_func.body.head;
       instr != NULL; instr = instr->next) {
    if (instr->type == TACCALL &&
        compare_slice_to_slice(instr->instr.tac_call.func_name,
                               &external_name)) {
      copied_call = instr;
      break;
    }
  }
  if (copied_call == NULL) {
    printf("inlining copy test failed: copied external call is missing\n");
    ok = false;
  } else if (copied_call->instr.tac_call.dst == &nested_result ||
             copied_call->instr.tac_call.args == external_args ||
             compare_slice_to_slice(
                 copied_call->instr.tac_call.dst->val.var_name,
                 &nested_result_name) ||
             compare_slice_to_slice(
                 copied_call->instr.tac_call.args[0].val.var_name,
                 &sum_name)) {
    printf("inlining copy test failed: inlined call operands were not detached "
           "and renamed independently\n");
    ok = false;
  }

  global_symbol_table = saved_table;
  arena_destroy();
  return ok;
}

// Find a node in a call graph built by a test.
static struct CallGraphNode* tac_test_find_call_graph_node(
    const struct CallGraph* call_graph, const struct Slice* name) {
  for (struct CallGraphEntry* entry = call_graph->nodes.head;
       entry != NULL;
       entry = entry->next) {
    if (compare_slice_to_slice(entry->node->func->name, name)) {
      return entry->node;
    }
  }
  return NULL;
}

/*
The documented callee limit is inclusive: a function with exactly
MAX_INLINE_CALLEE_INSTRS instructions is eligible, while one additional
instruction makes it ineligible.
*/
static bool tac_test_call_graph_inline_size_limit(void) {
  struct Slice at_limit_name = tac_slice_literal("at_limit");
  struct Slice over_limit_name = tac_slice_literal("over_limit");
  struct TACInstr at_limit_body[MAX_INLINE_CALLEE_INSTRS];
  struct TACInstr over_limit_body[MAX_INLINE_CALLEE_INSTRS + 1];
  struct TopLevel at_limit;
  struct TopLevel over_limit;
  bool ok = true;

  for (size_t i = 0; i < MAX_INLINE_CALLEE_INSTRS; i++) {
    tac_init_instr(&at_limit_body[i], TACBOUNDARY);
    if (i + 1 < MAX_INLINE_CALLEE_INSTRS) {
      tac_link_instr(&at_limit_body[i], &at_limit_body[i + 1]);
    }
  }
  for (size_t i = 0; i < MAX_INLINE_CALLEE_INSTRS + 1; i++) {
    tac_init_instr(&over_limit_body[i], TACBOUNDARY);
    if (i + 1 < MAX_INLINE_CALLEE_INSTRS + 1) {
      tac_link_instr(&over_limit_body[i], &over_limit_body[i + 1]);
    }
  }

  tac_init_func(&at_limit, &at_limit_name, &at_limit_body[0],
                &at_limit_body[MAX_INLINE_CALLEE_INSTRS - 1], NULL, 0);
  tac_init_func(&over_limit, &over_limit_name, &over_limit_body[0],
                &over_limit_body[MAX_INLINE_CALLEE_INSTRS], NULL, 0);
  at_limit.next = &over_limit;

  struct TACProg prog = {0};
  prog.head = &at_limit;
  prog.tail = &over_limit;

  arena_init(1024);
  struct CallGraph call_graph = build_call_graph(&prog);
  struct CallGraphNode* at_limit_node =
      tac_test_find_call_graph_node(&call_graph, &at_limit_name);
  struct CallGraphNode* over_limit_node =
      tac_test_find_call_graph_node(&call_graph, &over_limit_name);

  if (at_limit_node == NULL || !at_limit_node->consider_inlining) {
    printf("call graph inline-limit test failed: a %d-instruction callee "
           "should be eligible\n",
           MAX_INLINE_CALLEE_INSTRS);
    ok = false;
  }
  if (over_limit_node == NULL || over_limit_node->consider_inlining) {
    printf("call graph inline-limit test failed: a %d-instruction callee "
           "should be ineligible\n",
           MAX_INLINE_CALLEE_INSTRS + 1);
    ok = false;
  }

  arena_destroy();
  return ok;
}

/*
Verify SCC-based recursion classification across a DFS forest.

The isolated function deliberately precedes every cycle: it catches discovery
indices being reused for disconnected roots. cycle_a also has a one-way edge to
an acyclic chain, which must not pull that chain into its SCC. other_a/other_b
form a second disconnected SCC, and self verifies the single-node self-edge
case.
*/
static bool tac_test_call_graph_sccs(void) {
  struct Slice isolated_name = tac_slice_literal("isolated");
  struct Slice cycle_a_name = tac_slice_literal("cycle_a");
  struct Slice cycle_b_name = tac_slice_literal("cycle_b");
  struct Slice other_a_name = tac_slice_literal("other_a");
  struct Slice other_b_name = tac_slice_literal("other_b");
  struct Slice self_name = tac_slice_literal("self");
  struct Slice dag_root_name = tac_slice_literal("dag_root");
  struct Slice dag_leaf_name = tac_slice_literal("dag_leaf");

  struct TACInstr cycle_a_to_b;
  struct TACInstr cycle_a_to_dag;
  struct TACInstr cycle_b_to_a;
  struct TACInstr other_a_to_b;
  struct TACInstr other_b_to_a;
  struct TACInstr self_to_self;
  struct TACInstr dag_root_to_leaf;
  tac_init_instr(&cycle_a_to_b, TACCALL);
  cycle_a_to_b.instr.tac_call.func_name = &cycle_b_name;
  tac_init_instr(&cycle_a_to_dag, TACCALL);
  cycle_a_to_dag.instr.tac_call.func_name = &dag_root_name;
  tac_link_instr(&cycle_a_to_b, &cycle_a_to_dag);
  tac_init_instr(&cycle_b_to_a, TACCALL);
  cycle_b_to_a.instr.tac_call.func_name = &cycle_a_name;
  tac_init_instr(&other_a_to_b, TACCALL);
  other_a_to_b.instr.tac_call.func_name = &other_b_name;
  tac_init_instr(&other_b_to_a, TACCALL);
  other_b_to_a.instr.tac_call.func_name = &other_a_name;
  tac_init_instr(&self_to_self, TACCALL);
  self_to_self.instr.tac_call.func_name = &self_name;
  tac_init_instr(&dag_root_to_leaf, TACCALL);
  dag_root_to_leaf.instr.tac_call.func_name = &dag_leaf_name;

  struct TopLevel isolated;
  struct TopLevel cycle_a;
  struct TopLevel cycle_b;
  struct TopLevel other_a;
  struct TopLevel other_b;
  struct TopLevel self;
  struct TopLevel dag_root;
  struct TopLevel dag_leaf;
  tac_init_func(&isolated, &isolated_name, NULL, NULL, NULL, 0);
  tac_init_func(&cycle_a, &cycle_a_name, &cycle_a_to_b, &cycle_a_to_dag,
                NULL, 0);
  tac_init_func(&cycle_b, &cycle_b_name, &cycle_b_to_a, &cycle_b_to_a,
                NULL, 0);
  tac_init_func(&other_a, &other_a_name, &other_a_to_b, &other_a_to_b,
                NULL, 0);
  tac_init_func(&other_b, &other_b_name, &other_b_to_a, &other_b_to_a,
                NULL, 0);
  tac_init_func(&self, &self_name, &self_to_self, &self_to_self, NULL, 0);
  tac_init_func(&dag_root, &dag_root_name, &dag_root_to_leaf,
                &dag_root_to_leaf, NULL, 0);
  tac_init_func(&dag_leaf, &dag_leaf_name, NULL, NULL, NULL, 0);

  isolated.next = &cycle_a;
  cycle_a.next = &cycle_b;
  cycle_b.next = &other_a;
  other_a.next = &other_b;
  other_b.next = &self;
  self.next = &dag_root;
  dag_root.next = &dag_leaf;

  struct TACProg prog = {0};
  prog.head = &isolated;
  prog.tail = &dag_leaf;

  struct {
    struct Slice* name;
    bool can_recurse;
    const char* reason;
  } expectations[] = {
    {&isolated_name, false, "an isolated function cannot recurse"},
    {&cycle_a_name, true, "both members of a mutual cycle can recurse"},
    {&cycle_b_name, true, "both members of a mutual cycle can recurse"},
    {&other_a_name, true, "a disconnected mutual cycle must be detected"},
    {&other_b_name, true, "a disconnected mutual cycle must be detected"},
    {&self_name, true, "a direct self-call is recursive"},
    {&dag_root_name, false, "an acyclic caller cannot recurse"},
    {&dag_leaf_name, false, "an acyclic leaf cannot recurse"},
  };

  arena_init(1024);
  struct CallGraph call_graph = build_call_graph(&prog);
  bool ok = true;
  for (size_t i = 0; i < sizeof(expectations) / sizeof(expectations[0]); i++) {
    struct CallGraphNode* node =
        tac_test_find_call_graph_node(&call_graph, expectations[i].name);
    if (node == NULL) {
      printf("call graph SCC test failed: function ");
      print_slice(expectations[i].name);
      printf(" is missing from the graph\n");
      ok = false;
    } else if (node->can_recurse != expectations[i].can_recurse) {
      printf("call graph SCC test failed for ");
      print_slice(expectations[i].name);
      printf(": %s; expected can_recurse=%s, got %s\n",
             expectations[i].reason,
             expectations[i].can_recurse ? "true" : "false",
             node->can_recurse ? "true" : "false");
      ok = false;
    }
  }
  arena_destroy();
  return ok;
}

// Run all TAC interpreter tests.
// Returns 0 on success and non-zero on failure.
int main(void) {
  bool ok = true;
  printf("- tac_test_copy_is_type_safe\n");
  ok = tac_test_copy_is_type_safe() && ok;
  printf("- tac_test_copy_prop_args_copy_on_write\n");
  ok = tac_test_copy_prop_args_copy_on_write() && ok;
  printf("- tac_test_common_subexpr_stale_results\n");
  ok = tac_test_common_subexpr_stale_results() && ok;
  printf("- tac_test_loop_rotation_label_in_test\n");
  ok = tac_test_loop_rotation_label_in_test() && ok;
  printf("- tac_test_inlining_operands_copy_on_write\n");
  ok = tac_test_inlining_operands_copy_on_write() && ok;
  printf("- tac_test_call_graph_inline_size_limit\n");
  ok = tac_test_call_graph_inline_size_limit() && ok;
  printf("- tac_test_call_graph_sccs\n");
  ok = tac_test_call_graph_sccs() && ok;
  printf("- tac_test_get_aliased_vars\n");
  ok = tac_test_get_aliased_vars() && ok;
  printf("- tac_test_slice_list\n");
  ok = tac_test_slice_list() && ok;
  printf("- tac_test_is_static_var\n");
  ok = tac_test_is_static_var() && ok;
  printf("- tac_test_return_const\n");
  ok = tac_test_return_const() && ok;
  printf("- tac_test_arithmetic\n");
  ok = tac_test_arithmetic() && ok;
  printf("- tac_test_cond_jump\n");
  ok = tac_test_cond_jump() && ok;
  printf("- tac_test_call\n");
  ok = tac_test_call() && ok;
  printf("- tac_test_memory_ops\n");
  ok = tac_test_memory_ops() && ok;
  printf("- tac_test_unary_ops\n");
  ok = tac_test_unary_ops() && ok;
  printf("- tac_test_jump\n");
  ok = tac_test_jump() && ok;
  printf("- tac_test_copy_to_offset\n");
  ok = tac_test_copy_to_offset() && ok;
  printf("- tac_test_atomic_builtins\n");
  ok = tac_test_atomic_builtins() && ok;
  printf("- tac_test_constant_folding\n");
  ok = tac_test_constant_folding() && ok;
  printf("- tac_test_compare_bodies\n");
  ok = tac_test_compare_bodies() && ok;
  printf("- tac_test_cfg_rebuild\n");
  ok = tac_test_cfg_rebuild() && ok;
  printf("- tac_test_copy_instr_list\n");
  ok = tac_test_copy_instr_list() && ok;
  printf("- tac_test_copy_val\n");
  ok = tac_test_copy_val() && ok;

  if (ok) {
    printf("TAC interpreter tests passed. ");
    return 0;
  }
  return 1;
}
