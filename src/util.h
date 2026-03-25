#ifndef UTIL_H
#define UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

/* Print error message with line number and exit (fatal only) */
void error(int line, const char *fmt, ...);

/* Print error message (no line) and exit (fatal only) */
void die(const char *fmt, ...);

/* Read entire file into malloc'd string */
char *read_file(const char *path);

/* strdup / strndup wrappers */
char *str_dup(const char *s);
char *str_ndup(const char *s, int n);

/* ------------------------------------------------------------------ */
/*  Error accumulation                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    int   line;
    char *message;
} Error;

typedef struct {
    Error *items;
    int    count;
    int    capacity;
} ErrorList;

void error_list_init(ErrorList *el);
void error_add(ErrorList *el, int line, const char *fmt, ...);
void error_list_print(const ErrorList *el, FILE *out);
void error_list_free(ErrorList *el);

#endif
