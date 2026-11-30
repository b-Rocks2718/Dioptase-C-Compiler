/* The largest value a size can hold stands for a size left out, and no array
 * is that long: written out, it is an error, not an array without a size. */
int main(void){ return sizeof(char[0xFFFFFFFFFFFFFFFF]) != 0; }
