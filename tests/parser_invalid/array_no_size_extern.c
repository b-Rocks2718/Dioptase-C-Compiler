/* An extern array declaration needs its size: incomplete array types are not supported. */
extern int table[];
int main(void){ return table[0]; }
