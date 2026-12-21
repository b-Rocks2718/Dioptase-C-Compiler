/*
 * Octal escapes, `\` followed by one to three octal digits, in character and
 * string literals, and string literals that end in an escaped backslash.
 *
 * bcc used to read `\0` alone and leave the digits after it in the string, so
 * "A\001B" was the five bytes 65, 0, '0', '1', 66 with no diagnostic; any
 * other first digit ('\101') was a lexer error, and so was "a\\", whose
 * closing quote was taken for an escaped one.
 *
 * Expected: main returns 0. Each check returns its own number on failure.
 */

int main(void) {
  char* glyphs = "A\001B";
  if (sizeof("A\001B") != 4) return 1;
  if (glyphs[0] != 'A' || glyphs[1] != 1 || glyphs[2] != 'B' || glyphs[3] != 0) return 2;

  if ('\101' != 'A') return 3;
  if ('\0' != 0 || '\7' != 7 || '\77' != 63) return 4;

  /* At most three digits belong to the escape: "\0123" is "\012" and '3'.
   * The bytes are read as unsigned char so that \377 is 255. */
  unsigned char* mixed = (unsigned char*)"\12\0123\7x\377";
  if (sizeof("\12\0123\7x\377") != 7) return 5;
  if (mixed[0] != 10 || mixed[1] != 10 || mixed[2] != '3') return 6;
  if (mixed[3] != 7 || mixed[4] != 'x') return 7;
  if (mixed[5] != 255 || mixed[6] != 0) return 8;

  /* A zero in the middle does not end the array. */
  char* halves = "ab\0cd";
  if (sizeof("ab\0cd") != 6 || halves[2] != 0 || halves[3] != 'c') return 9;

  /* An escape ends at the end of its own literal: "\1" "2" is 1 and '2'. */
  char* joined = "\1" "2";
  if (joined[0] != 1 || joined[1] != '2' || joined[2] != 0) return 10;

  char* trailing = "a\\";
  if (trailing[0] != 'a' || trailing[1] != '\\' || trailing[2] != 0) return 11;

  char* quoted = "\\\"\\";
  if (quoted[0] != '\\' || quoted[1] != '"' || quoted[2] != '\\' || quoted[3] != 0) return 12;

  return 0;
}
