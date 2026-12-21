/* Functions and variables of the calculator. */
#ifndef FUNCTIONS_H
#define FUNCTIONS_H

#define NAME_LENGTH 15

typedef struct {
    const char *name;
    int parameters;
    union {
        double (*one)(double);
        double (*two)(double, double);
    };
} Function;

const Function *find_function(const char *name);

/* The value of a variable; NULL if there is none and create is 0. */
double *variable(const char *name, int create);

#endif
