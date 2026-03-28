#include <stdio.h>
#include <string.h>
#include "util.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "ir.h"
#include "lower.h"
#include "emit_nasm.h"
#include "emit_elf.h"
#include "opt.h"
#include "debug.h"
#include "module.h"

static void usage(void) {
    fprintf(stderr, "Usage: hatoba <source.htb> [-o output] [--emit-asm] [--dump-ast] [--dump-ir] [--check] [--fmt] [-O0] [-O1]\n");
    exit(1);
}

static int ends_with(const char *s, const char *suffix) {
    int slen = strlen(s), sufflen = strlen(suffix);
    return slen >= sufflen && strcmp(s + slen - sufflen, suffix) == 0;
}

int main(int argc, char *argv[]) {
    if (argc < 2) usage();

    const char *input  = NULL;
    const char *output = NULL;
    int dump_ast = 0;
    int dump_ir  = 0;
    int opt_level = 0;
    int emit_asm = 0;
    int check_only = 0;
    int fmt_only = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (++i >= argc) usage();
            output = argv[i];
        } else if (strcmp(argv[i], "--dump-ast") == 0) {
            dump_ast = 1;
        } else if (strcmp(argv[i], "--dump-ir") == 0) {
            dump_ir = 1;
        } else if (strcmp(argv[i], "--emit-asm") == 0) {
            emit_asm = 1;
        } else if (strcmp(argv[i], "--check") == 0) {
            check_only = 1;
        } else if (strcmp(argv[i], "--fmt") == 0) {
            fmt_only = 1;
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

    /* default output: strip .htb extension (no extension = binary) */
    char *out_buf = NULL;
    if (!output) {
        int len = strlen(input);
        out_buf = malloc(len + 5);
        strcpy(out_buf, input);
        char *dot = strrchr(out_buf, '.');
        if (dot && strcmp(dot, ".htb") == 0) {
            if (emit_asm)
                strcpy(dot, ".asm");
            else
                *dot = '\0';
        } else if (emit_asm) {
            strcat(out_buf, ".asm");
        }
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

    /* resolve imports */
    process_imports(ast, input, argv[0], &errors);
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

    /* format source if requested */
    if (fmt_only) {
        ast_format(ast, 0, stdout);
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

    /* check-only mode: report OK and exit */
    if (check_only) {
        printf("OK\n");
        ast_free(ast);
        token_array_free(&tokens);
        free(out_buf);
        free(source);
        return 0;
    }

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

    /* emit output */
    int want_asm = emit_asm || ends_with(output, ".asm");

    if (want_asm) {
        /* NASM text output */
        emit_nasm(ir, output);
        printf("compiled %s -> %s\n", input, output);
    } else {
        /* Direct ELF64 binary output */
        emit_elf(ir, output);
        printf("compiled %s -> %s\n", input, output);
    }

    ir_free(ir);
    ast_free(ast);
    token_array_free(&tokens);
    free(out_buf);
    free(source);
    return 0;
}
