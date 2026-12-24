/*
 * char and short values held in registers. With -opt the register allocator
 * gives them registers; without it they live in the frame, and every check
 * below has to hold all the same.
 *
 * A narrow value is its raw bits with zeros above them, and code that widens
 * an unsigned char or short simply reads the whole register. So whatever can
 * set a higher bit must clear it again: arithmetic in place that carries out
 * of the type, a negation, a char sign-extended into a short, a negative
 * constant, a value that arrives as an argument or as the result of a call.
 * Each check writes a narrow value in one of those ways and reads it back
 * through something that would show a stray upper bit: widening to int, an
 * unsigned compare, a right shift, a division, an array index, a truth test.
 *
 * Inputs pass through a volatile read, so nothing is folded. The functions
 * reached through the call_* pointers are never inlined (only direct calls
 * are), so their arguments and results really cross a call in registers.
 *
 * Expected: main returns 0; a failing check returns its number.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

/* Arithmetic in place on a narrow variable, read back widened to int. */
static int uchar_add(unsigned char value, int amount) { value += amount; return value; }
static int uchar_sub(unsigned char value, int amount) { value -= amount; return value; }
static int uchar_mul(unsigned char value, int factor) { value *= factor; return value; }
static int uchar_shl(unsigned char value, int count) { value <<= count; return value; }
static int uchar_inc(unsigned char value) { value++; return value; }
static int uchar_dec(unsigned char value) { --value; return value; }
static int ushort_add(unsigned short value, int amount) { value += amount; return value; }
static int ushort_mul(unsigned short value, int factor) { value *= factor; return value; }
static int ushort_dec(unsigned short value) { value--; return value; }
static int schar_add(signed char value, int amount) { value += amount; return value; }
static int short_sub(short value, int amount) { value -= amount; return value; }
static int short_shl(short value, int count) { value <<= count; return value; }

int marks[2] = {30, 31};

/* The same kind of wrapped value, read back in other ways. */
static int wrapped_below(unsigned char value, int amount, int limit) { value += amount; return value < limit; }
static int wrapped_shifted(unsigned char value, int amount) { value += amount; return value >> 1; }
static int wrapped_halved(unsigned short value, int amount) { value += amount; return value / 2; }
static int wrapped_mark(unsigned char value, int amount) { value += amount; return marks[value]; }
static int wrapped_is_zero(signed char value, int amount) { value += amount; if (value) return 0; return 1; }
static int wrapped_not(short value, int amount) { value += amount; return !value; }

/* Compares, shifts and divisions whose answer depends on the sign of the type. */
static int schar_less(signed char a, signed char b) { return a < b; }
static int uchar_less(unsigned char a, unsigned char b) { return a < b; }
static int short_less(short a, short b) { return a < b; }
static int ushort_less(unsigned short a, unsigned short b) { return a < b; }
static int schar_shr(signed char value, int count) { return value >> count; }
static int uchar_shr(unsigned char value, int count) { return value >> count; }
static int short_shr(short value, int count) { return value >> count; }
static int ushort_shr(unsigned short value, int count) { return value >> count; }
static int schar_div(signed char a, signed char b) { return a / b; }
static int uchar_div(unsigned char a, unsigned char b) { return a / b; }
static int short_mod(short a, short b) { return a % b; }
static int ushort_mod(unsigned short a, unsigned short b) { return a % b; }
static int uchar_div_signed(unsigned char value, signed char divisor) { value /= divisor; return value; }
static int ushort_div_signed(unsigned short value, short divisor) { value /= divisor; return value; }

/* An int stored into a narrow variable and read back. */
static int through_uchar(int value) { unsigned char low = value; return low; }
static int through_schar(int value) { signed char low = value; return low; }
static int through_ushort(int value) { unsigned short low = value; return low; }
static int through_short(int value) { short low = value; return low; }

/* Casts between the signed and unsigned narrow types, and across widths. */
static int schar_as_uchar(signed char value) { return (unsigned char)value; }
static int uchar_as_schar(unsigned char value) { return (signed char)value; }
static int short_as_ushort(short value) { return (unsigned short)value; }
static int ushort_as_short(unsigned short value) { return (short)value; }
static int schar_as_ushort(signed char value) { return (unsigned short)value; }
static int schar_through_short(signed char value) { short wide = value; return (unsigned short)wide; }
static int uchar_through_short(unsigned char value) { short wide = value; return wide; }
static int short_as_uchar(short value) { return (unsigned char)value; }
static int ushort_as_schar(unsigned short value) { return (signed char)value; }

/* A negative constant reaches a narrow variable on one of two paths. */
static int schar_constant(int other) {
  signed char value = -1;
  if (other) value = -2;
  return (unsigned char)value;
}

static int short_constant(int other) {
  short value = -1;
  if (other) value = -300;
  return (unsigned short)value;
}

/* Guarded copies and selects of narrow values, which -opt turns into conditional moves. */
static int uchar_max(unsigned char a, unsigned char b) { if (a < b) a = b; return a; }
static int schar_select(int first, signed char x, signed char y) { signed char picked = first ? x : y; return picked; }
static int short_floor(short value) { if (value < 0) value = 0; return value; }

/* Called only through the pointers below. */
static unsigned char next_uchar(unsigned char value) { return value + 1; }
static signed char next_schar(signed char value) { return value + 1; }
static unsigned short next_ushort(unsigned short value) { return value + 1; }
static short next_short(short value) { return value + 1; }
static signed char minus_one(void) { return -1; }
static short minus_three_hundred(void) { return -300; }
static int low_byte(signed char value) { return (unsigned char)value; }
static int add_mixed(signed char a, unsigned char b, short c, unsigned short d) { return a + b + c + d; }
static int identity(int value) { return value; }
static void add_ten(unsigned char* target) { *target += 10; }

/* The last two arguments are passed on the stack. */
static int add_last_two(int a, int b, int c, int d, int e, int f, int g, int h,
                        signed char i, unsigned short j) {
  return i + j;
}

static unsigned char (*call_next_uchar)(unsigned char);
static signed char (*call_next_schar)(signed char);
static unsigned short (*call_next_ushort)(unsigned short);
static short (*call_next_short)(short);
static signed char (*call_minus_one)(void);
static short (*call_minus_three_hundred)(void);
static int (*call_low_byte)(signed char);
static int (*call_add_mixed)(signed char, unsigned char, short, unsigned short);
static int (*call_identity)(int);
static void (*call_add_ten)(unsigned char*);
static int (*call_add_last_two)(int, int, int, int, int, int, int, int, signed char, unsigned short);

/* Three narrow counters stay live across calls in a loop, and each one wraps. */
static int counters_across_calls(int rounds) {
  unsigned char bytes = 250;
  signed char balance = 120;
  unsigned short words = 65530;
  for (int i = 0; i < rounds; i++) {
    bytes += call_identity(3);
    balance += call_identity(3);
    words += call_identity(3);
  }
  return bytes + balance + words;
}

/* A narrow loop counter that wraps before it reaches its bound. */
static int steps_between(unsigned char start, unsigned char stop) {
  int steps = 0;
  for (unsigned char i = start; i != stop; i++) steps++;
  return steps;
}

/* `local` has its address taken and stays in memory; `twin` gets a register. */
static int address_taken_uchar(int value) {
  unsigned char local = value;
  unsigned char twin = value;
  call_add_ten(&local);
  twin += 10;
  if (local != twin) return -1;
  return local;
}

static int address_taken_short(int value) {
  short local = value;
  short* alias = &local;
  *alias -= 1;
  local -= 1;
  return *alias;
}

struct Cell {
  signed char dx;
  unsigned char kind;
  short height;
  unsigned short flags;
  int count;
};

struct Cell grid[3] = {{-1, 255, -2, 65535, 1}, {1, 1, 1, 1, 1}, {-128, 128, -32768, 32768, 0}};

/* Narrow members updated in place through a pointer. */
static void cell_step(struct Cell* cell) {
  cell->dx--;
  cell->kind += 100;
  cell->height -= 1;
  cell->flags <<= 4;
  cell->count += cell->kind;
}

static int stepped_cell(int member) {
  struct Cell cell = {-128, 200, -32768, 0xF00F, 5};
  cell_step(&cell);
  switch (member) {
    case 0: return cell.dx;
    case 1: return cell.kind;
    case 2: return cell.height;
    case 3: return cell.flags;
    default: return cell.count;
  }
}

/* Narrow members of a local struct, written from an int and updated in place. */
static int local_cell(int seed) {
  struct Cell cell;
  cell.dx = seed;
  cell.kind = seed;
  cell.height = seed;
  cell.flags = seed;
  cell.count = seed;
  cell.dx++;
  cell.kind += 1;
  cell.height--;
  cell.flags += 1;
  return cell.dx + cell.kind + cell.height + cell.flags + cell.count;
}

/* Narrow members read into registers and widened, under a narrow index. */
static int cells_sum(struct Cell* cells, unsigned char count) {
  int total = 0;
  for (unsigned char i = 0; i < count; i++) {
    total += cells[i].dx + cells[i].kind + cells[i].height + cells[i].flags + cells[i].count;
  }
  return total;
}

int main(void) {
  call_next_uchar = next_uchar;
  call_next_schar = next_schar;
  call_next_ushort = next_ushort;
  call_next_short = next_short;
  call_minus_one = minus_one;
  call_minus_three_hundred = minus_three_hundred;
  call_low_byte = low_byte;
  call_add_mixed = add_mixed;
  call_identity = identity;
  call_add_ten = add_ten;
  call_add_last_two = add_last_two;

  if (uchar_add(runtime(250), runtime(10)) != 4) return 1;
  if (uchar_sub(runtime(3), runtime(5)) != 254) return 2;
  if (uchar_mul(runtime(100), runtime(3)) != 44) return 3;
  if (uchar_shl(runtime(0x81), runtime(1)) != 0x02) return 4;
  if (uchar_inc(runtime(255)) != 0) return 5;
  if (uchar_dec(runtime(0)) != 255) return 6;
  if (ushort_add(runtime(65530), runtime(10)) != 4) return 7;
  if (ushort_mul(runtime(300), runtime(300)) != 90000 - 65536) return 8;
  if (ushort_dec(runtime(0)) != 65535) return 9;
  if (schar_add(runtime(120), runtime(10)) != -126) return 10;
  if (short_sub(runtime(-32768), runtime(1)) != 32767) return 11;
  if (short_shl(runtime(0x4000), runtime(1)) != -32768) return 12;

  if (wrapped_below(runtime(250), runtime(10), runtime(5)) != 1) return 13;
  if (wrapped_shifted(runtime(250), runtime(10)) != 2) return 14;
  if (wrapped_halved(runtime(65530), runtime(10)) != 2) return 15;
  if (wrapped_mark(runtime(255), runtime(2)) != 31) return 16;
  if (wrapped_is_zero(runtime(-1), runtime(1)) != 1) return 17;
  if (wrapped_not(runtime(-1), runtime(1)) != 1) return 18;

  if (schar_less(runtime(-1), runtime(1)) != 1) return 19;
  if (uchar_less(runtime(255), runtime(1)) != 0) return 20;
  if (short_less(runtime(-32768), runtime(32767)) != 1) return 21;
  if (ushort_less(runtime(32768), runtime(32767)) != 0) return 22;
  if (schar_shr(runtime(-128), runtime(3)) != -16) return 23;
  if (uchar_shr(runtime(128), runtime(3)) != 16) return 24;
  if (short_shr(runtime(-32768), runtime(4)) != -2048) return 25;
  if (ushort_shr(runtime(32768), runtime(4)) != 2048) return 26;
  if (schar_div(runtime(-100), runtime(7)) != -14) return 27;
  if (uchar_div(runtime(156), runtime(7)) != 22) return 28;
  if (short_mod(runtime(-30000), runtime(7)) != -5) return 29;
  if (ushort_mod(runtime(35536), runtime(7)) != 4) return 30;
  if (uchar_div_signed(runtime(200), runtime(-3)) != 256 - 66) return 31;
  if (ushort_div_signed(runtime(50000), runtime(-7)) != 65536 - 7142) return 32;

  if (through_uchar(runtime(0x12345)) != 0x45) return 33;
  if (through_schar(runtime(0x1F0)) != -16) return 34;
  if (through_ushort(runtime(-2)) != 65534) return 35;
  if (through_short(runtime(0x18001)) != -32767) return 36;

  if (schar_as_uchar(runtime(-2)) != 254) return 37;
  if (uchar_as_schar(runtime(254)) != -2) return 38;
  if (short_as_ushort(runtime(-2)) != 65534) return 39;
  if (ushort_as_short(runtime(65534)) != -2) return 40;
  if (schar_as_ushort(runtime(-2)) != 65534) return 41;
  if (schar_through_short(runtime(-2)) != 65534) return 42;
  if (uchar_through_short(runtime(200)) != 200) return 43;
  if (short_as_uchar(runtime(-2)) != 254) return 44;
  if (ushort_as_schar(runtime(0x1280)) != -128) return 45;

  if (schar_constant(runtime(0)) != 255) return 46;
  if (schar_constant(runtime(1)) != 254) return 47;
  if (short_constant(runtime(0)) != 65535) return 48;
  if (short_constant(runtime(1)) != 65536 - 300) return 49;

  if (uchar_max(runtime(200), runtime(100)) != 200) return 50;
  if (uchar_max(runtime(100), runtime(200)) != 200) return 51;
  if (schar_select(runtime(1), runtime(-5), runtime(7)) != -5) return 52;
  if (schar_select(runtime(0), runtime(-5), runtime(7)) != 7) return 53;
  if (short_floor(runtime(-300)) != 0) return 54;
  if (short_floor(runtime(300)) != 300) return 55;

  if (call_next_uchar(runtime(255)) != 0) return 56;
  if (call_next_schar(runtime(127)) != -128) return 57;
  if (call_next_ushort(runtime(65535)) != 0) return 58;
  if (call_next_short(runtime(32767)) != -32768) return 59;
  if ((unsigned char)call_minus_one() != 255) return 60;
  if ((unsigned short)call_minus_three_hundred() != 65536 - 300) return 61;
  /* The caller hands over the constant as -1 in a whole register. */
  if (call_low_byte(-1) != 255) return 62;
  if (call_add_mixed(runtime(-1), runtime(255), runtime(-2), runtime(65535)) != -1 + 255 + -2 + 65535) return 63;
  if (call_add_last_two(1, 2, 3, 4, 5, 6, 7, 8, runtime(-3), runtime(65000)) != -3 + 65000) return 64;

  if (counters_across_calls(runtime(4)) != 6 + -124 + 6) return 65;
  if (steps_between(runtime(250), runtime(4)) != 10) return 66;
  if (address_taken_uchar(runtime(250)) != 4) return 67;
  if (address_taken_short(runtime(-32767)) != 32767) return 68;

  if (stepped_cell(runtime(0)) != 127) return 69;
  if (stepped_cell(runtime(1)) != 44) return 70;
  if (stepped_cell(runtime(2)) != 32767) return 71;
  if (stepped_cell(runtime(3)) != 0x00F0) return 72;
  if (stepped_cell(runtime(4)) != 5 + 44) return 73;
  if (local_cell(runtime(0x1FFFF)) != 0 + 0 + -2 + 0 + 0x1FFFF) return 74;
  if (cells_sum(grid, runtime(3)) != (-1 + 255 + -2 + 65535 + 1) + 5 + 0) return 75;
  return 0;
}
