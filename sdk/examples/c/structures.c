/* Structures, unions, bit fields, function pointers, variable arguments. */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int year, month, day; } Date;
typedef struct {
    char name[16];
    Date born;
    double height;
} Person;

/* Three colour channels in 16 bits, and the same bits as one number. */
typedef union {
    struct { unsigned short blue : 5, green : 6, red : 5; };
    unsigned short all;
} Color;

/* Kinds of shapes with their own functions. */
typedef struct Shape Shape;
struct Shape {
    const char *kind;
    double (*area)(const Shape *shape);
    union {
        struct { double width, height; } box;
        double radius;
    };
};

static double box_area(const Shape *shape) { return shape->box.width * shape->box.height; }
static double circle_area(const Shape *shape) { return 3.14159265 * shape->radius * shape->radius; }

static Date next_year(Date date)            /* structures are values */
{
    date.year++;
    return date;
}

static int by_name(const void *a, const void *b)
{
    return strcmp(((const Person *)a)->name, ((const Person *)b)->name);
}
static int by_birthday(const void *a, const void *b)
{
    const Date *x = &((const Person *)a)->born, *y = &((const Person *)b)->born;
    return x->year != y->year ? x->year - y->year : x->month != y->month ? x->month - y->month : x->day - y->day;
}

static void list(const char *title, const Person *people, size_t count)
{
    printf("%s:", title);
    for (size_t i = 0; i < count; i++) printf(" %s %d", people[i].name, people[i].born.year);
    printf("\n");
}

/* join(3, "a", "b", "c") returns "a, b, c"; free() it. */
static char *join(int count, ...)
{
    va_list arguments;
    size_t length = 1;
    char *result;

    va_start(arguments, count);
    for (int i = 0; i < count; i++) length += strlen(va_arg(arguments, const char *)) + 2;
    va_end(arguments);

    result = malloc(length);
    if (!result) return NULL;
    *result = 0;
    va_start(arguments, count);
    for (int i = 0; i < count; i++) {
        if (i) strcat(result, ", ");
        strcat(result, va_arg(arguments, const char *));
    }
    va_end(arguments);
    return result;
}

int main(void)
{
    Person people[] = {
        { "Olena", { 1979, 5, 17 }, 1.70 },
        { .name = "Bohdan", .born = { 1985, 11, 2 }, .height = 1.82 },
        { "Marta", { .year = 1990, .month = 2, .day = 28 }, 1.65 },
    };
    const size_t count = sizeof(people) / sizeof(people[0]);

    qsort(people, count, sizeof(Person), by_name);
    list("by name", people, count);
    qsort(people, count, sizeof(Person), by_birthday);
    list("by birthday", people, count);
    Date later = next_year(people[0].born);
    printf("%s: %04d-%02d-%02d, then %d\n", people[0].name, people[0].born.year, people[0].born.month,
           people[0].born.day, later.year);

    Color color = { .all = 0 };
    color.red = 31, color.green = 32, color.blue = 1;
    printf("color %04x, %d bytes: ", color.all, (int)sizeof(color));
    color.all = 0x07e0;
    printf("%d %d %d\n", color.red, color.green, color.blue);

    Shape shapes[] = {
        { "box", box_area, .box = { 3, 4 } },
        { "circle", circle_area, .radius = 2 },
    };
    for (int i = 0; i < 2; i++) printf("%s: %.2f\n", shapes[i].kind, shapes[i].area(&shapes[i]));

    char *names = join(3, people[0].name, people[1].name, people[2].name);
    if (!names) return 1;
    printf("%s; born is at offset %d of %d\n", names, (int)offsetof(Person, born), (int)sizeof(people[0].name));
    free(names);
    return 0;
}
