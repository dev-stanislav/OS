/* The calculator: expressions with variables and functions. */
#ifndef PARSER_H
#define PARSER_H

/* Computes an expression such as "x = 2 * sin(pi / 4) ^ 2".  Returns NULL and
 * the result, or a message and the position of the mistake. */
const char *calculate(const char *text, double *result, int *position);

#endif
