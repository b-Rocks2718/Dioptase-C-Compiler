/* The same for an incomplete struct in a block-scope function pointer. */
struct Node;
int main(void) {
  int (*visit)(struct Node items[2]);
  return 0;
}
