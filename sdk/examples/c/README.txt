C examples for MiniOS

Copy a file to your home directory, compile it with cc and run it:

    cp /Developer/examples/c/hello.c .
    cc -o hello hello.c
    ./hello

or let the compiler run it at once:

    cc -run /Developer/examples/c/hello.c

hello.c        the smallest program
formats.c      printf() with every kind of value, 64-bit numbers
numbers.c      floating point and the functions of <math.h>
structures.c   structures, bit fields, function pointers, variable arguments
files.c        writes, reads and lists files and directories
words.c        counts the words of a text: malloc(), a hash table, qsort()
threads.c      threads, mutexes and thread-local values of <pthread.h>
json.c         checks and formats JSON: a program of about 300 lines
system.c       processor, memory and processes, with <minios.h>
calculator/    a program of several files:
                   cc -o calculator main.c parser.c functions.c

The headers are in /Developer/include, the C library is /Developer/lib/libc.a.
"cc -h" shows the options of the compiler.
