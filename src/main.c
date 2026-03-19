#include <stdio.h>
#include <string.h>
#include "util.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "codegen.h"

static void usage(void) {
    fprintf(stderr, "Usage: hatoba <source.htb> [-o output.asm]\n");
    exit(1);
}

int main(int argc, char *argv[]) {
    if (argc < 2) usage();

    const char *input  = NULL;
    const char *output = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (++i >= argc) usage();
            output = argv[i];
        } else if (!input) {
            input = argv[i];
        } else {
            usage();
        }
    }
    if (!input) usage();

    /* default output: replace .htb extension with .asm */
    char out_buf[512];
    if (!output) {
        strncpy(out_buf, input, sizeof(out_buf) - 5);
        char *dot = strrchr(out_buf, '.');
        if (dot) strcpy(dot, ".asm");
        else     strcat(out_buf, ".asm");
        output = out_buf;
    }

    /* read source */
    char *source = read_file(input);

    /* lex */
    TokenArray tokens = lex(source);

    /* parse */
    Node *ast = parse(tokens);

    /* semantic check */
    semantic_check(ast);

    /* code generation */
    codegen(ast, output);

    printf("compiled %s -> %s\n", input, output);
    free(source);
    return 0;
}
