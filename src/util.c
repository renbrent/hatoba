#include "util.h"

void error(int line, const char *fmt, ...) {
    fprintf(stderr, "error [line %d]: ", line);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    exit(1);
}

void die(const char *fmt, ...) {
    fprintf(stderr, "error: ");
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    exit(1);
}

char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) die("cannot open file: %s", path);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    char *buf = malloc(size + 1);
    if (!buf) die("out of memory");
    fread(buf, 1, size, f);
    buf[size] = '\0';
    fclose(f);
    return buf;
}

char *str_dup(const char *s) {
    int len = strlen(s);
    char *d = malloc(len + 1);
    memcpy(d, s, len + 1);
    return d;
}

char *str_ndup(const char *s, int n) {
    char *d = malloc(n + 1);
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

/* ------------------------------------------------------------------ */
/*  Error accumulation                                                 */
/* ------------------------------------------------------------------ */

void error_list_init(ErrorList *el) {
    el->items    = NULL;
    el->count    = 0;
    el->capacity = 0;
}

void error_add(ErrorList *el, int line, const char *fmt, ...) {
    if (el->count >= el->capacity) {
        el->capacity = el->capacity ? el->capacity * 2 : 8;
        el->items = realloc(el->items, el->capacity * sizeof(Error));
    }
    /* Format the message into a heap-allocated string */
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *msg = malloc(len + 1);
    va_start(ap, fmt);
    vsnprintf(msg, len + 1, fmt, ap);
    va_end(ap);

    el->items[el->count].line    = line;
    el->items[el->count].message = msg;
    el->count++;
}

void error_list_print(const ErrorList *el, FILE *out) {
    for (int i = 0; i < el->count; i++) {
        if (el->items[i].line > 0)
            fprintf(out, "error [line %d]: %s\n",
                    el->items[i].line, el->items[i].message);
        else
            fprintf(out, "error: %s\n", el->items[i].message);
    }
}

void error_list_free(ErrorList *el) {
    for (int i = 0; i < el->count; i++)
        free(el->items[i].message);
    free(el->items);
    el->items    = NULL;
    el->count    = 0;
    el->capacity = 0;
}
