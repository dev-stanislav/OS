/* minimp3 (third_party/minimp3), float output, no file access of its own. */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_NO_STDIO
#define MINIMP3_SCAN_LIMIT (256 * 1024)     /* not MP3 without a frame up to there */
#pragma clang diagnostic ignored "-Wunused-function"
#include "third_party/minimp3/minimp3_ex.h"
