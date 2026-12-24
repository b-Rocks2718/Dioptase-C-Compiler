/*
Where the static objects of a user program are written. An object of at least
256 bytes that starts out as zeros is only a size in .bss, whether the zeros
come from having no initializer or from one that spells them out. Smaller
objects, and objects holding a value or an address anywhere, are data. There
are no functions, so the expected file changes only with the data layout.
*/

struct Cell {
  char tag;
  int value;
};

int counter;
int nearly[63];
int table[64];
static short words[128] = {0, 0};
char text[300] = "";
struct Cell cells[32] = {{0, 0}};

int primes[64] = {2, 3};
short tail[128] = {0, 0, 1};
char letters[300] = "\0b";
char* names[64] = {"n"};
