/*
With -far-data a global is read and written through its address (adpc, then a
load or store with that register as the base) in every shape an access takes:
scalars of each width, a member, a constant index, a value that is only copied
from one global to another, and an update in place. The address of a value to be
stored never takes the register the value is in. An access through a pointer and
taking an address are what they always were.
*/

struct Pair {
  int first;
  int second;
};

int word;
static short half = 3;
static char byte = 4;
extern struct Pair pair;
extern int row[4];

int read_all(void) {
  return word + half + byte + pair.second + row[3];
}

void write_all(int value) {
  word = value;
  half = value;
  byte = value;
  pair.second = value;
  row[3] = 0;
}

void copy(void) {
  word = pair.first;
}

void update(void) {
  word += pair.second;
}

int through(int* p) {
  return *p;
}

int* where(void) {
  return &pair.second;
}
