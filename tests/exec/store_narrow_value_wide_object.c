/*
 * Stores through a pointer whose value is an unsigned char or short and whose
 * object is wider: an int array element, an int reached through a pointer, a
 * wider struct member. TAC does not convert such a value, it only reads it
 * wider, and the store took its width from the value: `ints[i] = byte` wrote
 * one byte and left the other three as they were.
 * Every object starts as all ones so that bytes the store missed show.
 * Expected: main returns 0; a failing check returns its number.
 */

struct Record {
  unsigned short id;
  int total;
};

unsigned char small = 209;
unsigned short medium = 40000;
int ints[4] = {-1, -1, -1, -1};
unsigned short shorts[4] = {65535, 65535, 65535, 65535};
struct Record record = {65535, -1};

static void put_int(int* slot, unsigned char value) { *slot = value; }
static void put_short(unsigned short* slot, unsigned char value) { *slot = value; }
static void put_total(struct Record* into, unsigned short value) { into->total = value; }

int main(void) {
  int index = small & 1;
  ints[index] = small;
  if (ints[1] != 209) return 1;
  ints[index + 1] = medium;
  if (ints[2] != 40000) return 2;
  shorts[index] = small;
  if (shorts[1] != 209) return 3;

  int* int_slot = &ints[3];
  *int_slot = medium;
  if (ints[3] != 40000) return 4;
  struct Record* into = &record;
  into->id = small;
  if (record.id != 209) return 5;
  into->total = small;
  if (record.total != 209) return 6;

  int local = -1;
  unsigned short local_short = 65535;
  put_int(&local, small);
  if (local != 209) return 7;
  put_short(&local_short, small);
  if (local_short != 209) return 8;
  record.total = -1;
  put_total(&record, medium);
  if (record.total != 40000) return 9;
  return 0;
}
