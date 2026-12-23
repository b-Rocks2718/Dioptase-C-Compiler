/*
Static objects that start out as zeros. A user program keeps the large ones in
.bss, where the output file has no bytes for them, so a wrong size or section
would show here: every object must be zeros before it is written, no two may
share storage, short and int objects must be aligned, and objects that only
begin with zeros must keep their values. The sizes lie on both sides of the 256
bytes from which an object goes to .bss.
Expected: main returns 0.
*/

struct Cell {
  char tag;
  int value;
};

char below[255];
char at[256];
static short words[129];
int ints[64] = {0};
static char text[256] = "";
struct Cell cells[32];

int late[100] = {0, 0, 7};
char letters[300] = "\0b";
char* names[70] = {"n"};

// How many of the `size` bytes at `bytes` are not zero.
int count_set(char* bytes, int size) {
  int set = 0;
  for (int i = 0; i < size; ++i) {
    if (bytes[i] != 0) {
      set += 1;
    }
  }
  return set;
}

// Counts its calls per slot in a static local that is large enough for .bss.
int tally(int slot) {
  static int calls[80];
  calls[slot] += 1;
  return calls[slot];
}

int main(void) {
  // Each object gets its own mark at both ends, added to the zero that must be
  // there. Where two objects shared storage, an end of one would lie inside
  // the other, which then holds a third mark or a changed one.
  below[0] += 1;
  below[254] += 1;
  at[0] += 2;
  at[255] += 2;
  words[0] += 3;
  words[128] += 3;
  ints[0] += 4;
  ints[63] += 4;
  text[0] += 5;
  text[255] += 5;
  cells[0].tag += 6;
  cells[31].value += 6;
  if (below[0] != 1 || below[254] != 1 || count_set(below, sizeof(below)) != 2) return 1;
  if (at[0] != 2 || at[255] != 2 || count_set(at, sizeof(at)) != 2) return 2;
  if (words[0] != 3 || words[128] != 3 || count_set((char*)words, sizeof(words)) != 2) return 3;
  if (ints[0] != 4 || ints[63] != 4 || count_set((char*)ints, sizeof(ints)) != 2) return 4;
  if (text[0] != 5 || text[255] != 5 || count_set(text, sizeof(text)) != 2) return 5;
  if (cells[0].tag != 6 || cells[31].value != 6 || count_set((char*)cells, sizeof(cells)) != 2) return 6;

  if (((unsigned)&words[0]) % 2 != 0) return 7;
  if (((unsigned)&ints[0]) % 4 != 0) return 8;
  if (((unsigned)&cells[0].value) % 4 != 0) return 9;

  if (late[1] != 0 || late[2] != 7 || late[99] != 0) return 10;
  if (letters[0] != 0 || letters[1] != 'b' || letters[299] != 0) return 11;
  if (names[0][0] != 'n' || names[69] != 0) return 12;

  if (tally(3) != 1 || tally(79) != 1 || tally(3) != 2) return 13;
  return 0;
}
