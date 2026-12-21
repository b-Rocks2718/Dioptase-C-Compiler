/* An array's elements must have a complete type, in a parameter written
 * `T items[]` as in one written `T items[3]`. */
struct Node;
int count(struct Node items[]);
int main(void) { return 0; }
