/* `void items[]` declares an array of void, which no array can be, although
 * the pointer such a parameter becomes would be a fine parameter. */
int count(void items[]) { return items == 0; }
int main(void) { return count(0); }
