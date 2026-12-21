/* ASCII character classes; see <ctype.h>. */
#include <ctype.h>
#include <string.h>

#define RANGE(c, lo, hi) ((unsigned)(c) - (lo) <= (unsigned)(hi) - (lo))
int isdigit(int c) { return RANGE(c, '0', '9'); }
int islower(int c) { return RANGE(c, 'a', 'z'); }
int isupper(int c) { return RANGE(c, 'A', 'Z'); }
int isalpha(int c) { return RANGE(c | 32, 'a', 'z'); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isascii(int c) { return RANGE(c, 0, 127); }
int isblank(int c) { return c == ' ' || c == '\t'; }
int iscntrl(int c) { return RANGE(c, 0, 31) || c == 127; }
int isgraph(int c) { return RANGE(c, 33, 126); }
int isprint(int c) { return RANGE(c, 32, 126); }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isspace(int c) { return c == ' ' || RANGE(c, '\t', '\r'); }
int isxdigit(int c) { return isdigit(c) || RANGE(c | 32, 'a', 'f'); }
int toascii(int c) { return c & 127; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int toupper(int c) { return islower(c) ? c - 32 : c; }
