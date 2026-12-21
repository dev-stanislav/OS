/* A recursive descent parser: one function for each level of the grammar.
 *
 *   assignment = [name "="] sum
 *   sum        = product {("+" | "-") product}
 *   product    = sign {("*" | "/" | "%") sign}
 *   sign       = ["-" | "+"] sign | power
 *   power      = primary ["^" sign]
 *   primary    = number | name | name "(" sum {"," sum} ")" | "(" sum ")"
 */
#include "parser.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

#include "functions.h"

static const char *start, *at, *error;
static int error_position;

static double sum(void);
static double sign(void);

static void fail(const char *message)
{
    if (error) return;                      /* only the first mistake counts */
    error = message;
    error_position = (int)(at - start);
}
static int accept(char c)
{
    while (isspace((unsigned char)*at)) at++;
    if (*at != c) return 0;
    at++;
    return 1;
}
static void read_name(char name[NAME_LENGTH + 1])
{
    int length = 0;
    while (isalnum((unsigned char)*at) || *at == '_') {
        if (length < NAME_LENGTH) name[length++] = *at;
        at++;
    }
    name[length] = 0;
}

static double primary(void)
{
    if (accept('(')) {
        double value = sum();
        if (!accept(')')) fail("expected ')'");
        return value;
    }
    if (isdigit((unsigned char)*at) || *at == '.') {
        char *end;
        double value = strtod(at, &end);
        if (end == at) fail("bad number");
        at = end;
        return value;
    }
    if (!isalpha((unsigned char)*at)) {
        fail(*at ? "expected a number or a name" : "the expression is not complete");
        return 0;
    }
    char name[NAME_LENGTH + 1];
    const char *name_start = at;
    read_name(name);
    const Function *function = find_function(name);
    if (function) {
        double a, b = 0;
        if (!accept('(')) fail("expected '('");
        a = sum();
        if (function->parameters == 2) {
            if (!accept(',')) fail("expected ','");
            b = sum();
        }
        if (!accept(')')) fail("expected ')'");
        if (error) return 0;
        return function->parameters == 2 ? function->two(a, b) : function->one(a);
    }
    const double *value = variable(name, 0);
    if (!value) {
        at = name_start;
        fail("unknown name");
    }
    return value ? *value : 0;
}
static double power(void)
{
    double value = primary();
    return accept('^') ? pow(value, sign()) : value;
}
static double sign(void)
{
    if (accept('-')) return -sign();
    if (accept('+')) return sign();
    return power();
}
static double product(void)
{
    double value = sign();
    while (!error) {
        if (accept('*')) {
            value *= sign();
        } else if (accept('/') || accept('%')) {
            char operator = at[-1];
            double divisor = sign();
            if (divisor == 0) fail("division by zero");
            value = operator == '/' ? value / divisor : fmod(value, divisor);
        } else {
            break;
        }
    }
    return value;
}
static double sum(void)
{
    double value = product();
    while (!error) {
        if (accept('+')) value += product();
        else if (accept('-')) value -= product();
        else break;
    }
    return value;
}

const char *calculate(const char *text, double *result, int *position)
{
    char name[NAME_LENGTH + 1] = "";
    start = at = text;
    error = NULL;

    accept(' ');
    if (isalpha((unsigned char)*at)) {
        read_name(name);
        if (!accept('=')) name[0] = 0, at = text;
    }
    *result = sum();
    accept(' ');
    if (*at) fail("unexpected text");
    *position = error_position;
    if (!error && name[0]) {
        if (find_function(name)) return *position = 0, "this is the name of a function";
        double *value = variable(name, 1);
        if (value) *value = *result;
    }
    return error;
}
