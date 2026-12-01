/* The file ends inside the struct's braces. The parser reports the missing
 * '}' with every token already consumed, so only the report itself can fail
 * the compile: this used to print the error, write output, and exit 0. */
struct Point { int x;
