#ifndef UTIL_H
#define UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

/* Print error message with line number and exit */
void error(int line, const char *fmt, ...);

/* Print error message (no line) and exit */
void die(const char *fmt, ...);

/* Read entire file into malloc'd string */
char *read_file(const char *path);

/* strdup / strndup wrappers */
char *str_dup(const char *s);
char *str_ndup(const char *s, int n);

#endif
