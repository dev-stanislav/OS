#include "functions.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static double maximum(double a, double b) { return a > b ? a : b; }
static double minimum(double a, double b) { return a < b ? a : b; }

static const Function functions[] = {
    { "sqrt", 1, { sqrt } }, { "sin", 1, { sin } },   { "cos", 1, { cos } },     { "tan", 1, { tan } },
    { "ln", 1, { log } },    { "log", 1, { log10 } }, { "exp", 1, { exp } },     { "abs", 1, { fabs } },
    { "floor", 1, { floor } }, { "ceil", 1, { ceil } }, { "round", 1, { round } },
    { "max", 2, { .two = maximum } }, { "min", 2, { .two = minimum } }, { "hypot", 2, { .two = hypot } },
};

const Function *find_function(const char *name)
{
    for (size_t i = 0; i < sizeof(functions) / sizeof(functions[0]); i++)
        if (!strcmp(functions[i].name, name)) return &functions[i];
    return NULL;
}

typedef struct Variable {
    struct Variable *next;
    double value;
    char name[NAME_LENGTH + 1];
} Variable;

static Variable e = { NULL, 2.71828182845904523536, "e" };
static Variable pi = { &e, 3.14159265358979323846, "pi" };
static Variable *variables = &pi;

double *variable(const char *name, int create)
{
    for (Variable *v = variables; v; v = v->next)
        if (!strcmp(v->name, name)) return &v->value;
    Variable *v = create ? calloc(1, sizeof(*v)) : NULL;
    if (!v) return NULL;
    strncpy(v->name, name, NAME_LENGTH);
    v->next = variables;
    variables = v;
    return &v->value;
}
