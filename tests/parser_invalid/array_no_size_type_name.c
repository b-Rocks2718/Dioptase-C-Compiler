/* A type named in sizeof (or a cast) must be complete. */
int main(void){ return sizeof(int[]); }
