#include <stdio.h>
#include <string.h>
#include "util.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "ir.h"
#include "lower.h"
#include "emit_nasm.h"
#include "opt.h"
#include "debug.h"

static void usage(void) {
    fprintf(stderr, "Usage: hatoba <source.htb> [-o output.asm] [--dump-ast] [--dump-ir] [-O0] [-O1]\n");
    exit(1);
}

int main(int argc, char *argv[]) {
    if (argc < 2) usage();

    const char *input  = NULL;
    const char *output = NULL;
    int dump_ast = 0;
    int dump_ir  = 0;
    int opt_level = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (++i >= argc) usage();
            output = argv[i];
        } else if (strcmp(argv[i], "--dump-ast") == 0) {
            dump_ast = 1;
        } else if (strcmp(argv[i], "--dump-ir") == 0) {
            dump_ir = 1;
        } else if (strcmp(argv[i], "-O0") == 0) {
            opt_level = 0;
        } else if (strcmp(argv[i], "-O1") == 0) {
            opt_level = 1;
        } else if (!input) {
            input = argv[i];
        } else {
            usage();
        }
    }
    if (!input) usage();

    /* default output: replace .htb extension with .asm */
    char *out_buf = NULL;
    if (!output) {
        int len = strlen(input);
        out_buf = malloc(len + 5);  /* room for ".asm\0" */
        strcpy(out_buf, input);
        char *dot = strrchr(out_buf, '.');
        if (dot) strcpy(dot, ".asm");
        else     strcat(out_buf, ".asm");
        output = out_buf;
    }

    /* read source */
    char *source = read_file(input);

    /* error accumulation across all phases */
    ErrorList errors;
    error_list_init(&errors);

    /* lex */
    TokenArray tokens = lex(source, &errors);
    if (errors.count > 0) {
        error_list_print(&errors, stderr);
        token_array_free(&tokens);
        error_list_free(&errors);
        free(out_buf);
        free(source);
        return 1;
    }

    /* parse */
    Node *ast = parse(tokens, &errors);
    if (errors.count > 0) {
        error_list_print(&errors, stderr);
        ast_free(ast);
        token_array_free(&tokens);
        error_list_free(&errors);
        free(out_buf);
        free(source);
        return 1;
    }

    /* dump AST if requested */
    if (dump_ast) {
        ast_dump(ast, 0);
        ast_free(ast);
        token_array_free(&tokens);
        error_list_free(&errors);
        free(out_buf);
        free(source);
        return 0;
    }

    /* semantic check */
    semantic_check(ast, &errors);
    if (errors.count > 0) {
        error_list_print(&errors, stderr);
        ast_free(ast);
        token_array_free(&tokens);
        error_list_free(&errors);
        free(out_buf);
        free(source);
        return 1;
    }
    error_list_free(&errors);

    /* lower AST to IR */
    IRProg *ir = lower(ast);

    /* optimization passes */
    if (opt_level >= 1) {
        for (int i = 0; i < ir->func_count; i++) {
            opt_fold_propagate(&ir->funcs[i]);
            opt_dce(&ir->funcs[i]);
        }
    }

    /* dump IR if requested */
    if (dump_ir) {
        ir_dump(ir);
        ir_free(ir);
        ast_free(ast);
        token_array_free(&tokens);
        free(out_buf);
        free(source);
        return 0;
    }

    /* emit NASM assembly from IR */
    emit_nasm(ir, output);

    printf("compiled %s -> %s\n", input, output);
    ir_free(ir);
    ast_free(ast);
    token_array_free(&tokens);
    free(out_buf);
    free(source);
    return 0;
}
