#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "module.h"
#include "lexer.h"
#include "parser.h"
#include "debug.h"
#include <libgen.h>
#include <limits.h>
#include <unistd.h>
#include <stdlib.h>

/* ------------------------------------------------------------------ */
/*  Loaded-module tracking (prevents circular / duplicate imports)      */
/* ------------------------------------------------------------------ */

static char **loaded_paths;
static int    loaded_count;
static int    loaded_cap;

static void loaded_init(void) {
    loaded_paths = NULL;
    loaded_count = 0;
    loaded_cap   = 0;
}

static void loaded_free(void) {
    for (int i = 0; i < loaded_count; i++)
        free(loaded_paths[i]);
    free(loaded_paths);
    loaded_paths = NULL;
    loaded_count = 0;
    loaded_cap   = 0;
}

/* Returns 1 if `path` was already loaded.  If not, records it. */
static int loaded_check_and_add(const char *path) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved))
        return 0;  /* file doesn't exist; caller will report error */

    for (int i = 0; i < loaded_count; i++) {
        if (strcmp(loaded_paths[i], resolved) == 0)
            return 1;  /* already loaded */
    }

    if (loaded_count >= loaded_cap) {
        loaded_cap = loaded_cap ? loaded_cap * 2 : 8;
        loaded_paths = realloc(loaded_paths, loaded_cap * sizeof(char *));
    }
    loaded_paths[loaded_count++] = str_dup(resolved);
    return 0;
}

/* ------------------------------------------------------------------ */
/*  Module resolution                                                   */
/* ------------------------------------------------------------------ */

/* Try to open `path`; returns 1 if it exists. */
static int file_exists(const char *path) {
    return access(path, F_OK) == 0;
}

/*
 * Resolve module name to a .htb file path.
 * Search order:
 *   1. lib/<name>.htb relative to the source file's directory
 *   2. lib/<name>.htb relative to the compiler binary (argv[0])
 *
 * Returns a heap-allocated path, or NULL if not found.
 */
static char *module_resolve(const char *module_name,
                            const char *source_path,
                            const char *argv0) {
    char buf[PATH_MAX];

    /* 1. Relative to the source file directory */
    {
        /* dirname may modify its argument, so copy */
        char *src_copy = str_dup(source_path);
        const char *dir = dirname(src_copy);
        snprintf(buf, sizeof(buf), "%s/lib/%s.htb", dir, module_name);
        free(src_copy);
        if (file_exists(buf))
            return str_dup(buf);
    }

    /* 2. Relative to the compiler binary */
    if (argv0) {
        char *argv0_copy = str_dup(argv0);
        const char *dir  = dirname(argv0_copy);
        snprintf(buf, sizeof(buf), "%s/lib/%s.htb", dir, module_name);
        free(argv0_copy);
        if (file_exists(buf))
            return str_dup(buf);
    }

    return NULL;
}

/* ------------------------------------------------------------------ */
/*  Module loading                                                      */
/* ------------------------------------------------------------------ */

/*
 * Load a module file: read → lex → parse.
 * Returns a NODE_PROGRAM AST on success, NULL on error.
 * The caller is responsible for freeing tokens if needed.
 */
static Node *module_load(const char *path, ErrorList *errors) {
    char *source = read_file(path);

    TokenArray tokens = lex(source, errors);
    if (errors->count > 0) {
        token_array_free(&tokens);
        free(source);
        return NULL;
    }

    Node *ast = parse(tokens, errors);
    if (errors->count > 0) {
        ast_free(ast);
        token_array_free(&tokens);
        free(source);
        return NULL;
    }

    token_array_free(&tokens);
    free(source);
    return ast;
}

/* ------------------------------------------------------------------ */
/*  Import processing                                                   */
/* ------------------------------------------------------------------ */

/*
 * Recursively process NODE_IMPORT declarations in `program`.
 *
 * For each import:
 *   1. Resolve the module name to a file path
 *   2. Check for duplicate/circular imports
 *   3. Lex + parse the module file
 *   4. Recursively process imports in the module
 *   5. Merge the module's declarations into the root program
 *   6. Remove the NODE_IMPORT node
 */
static void do_process_imports(Node *program, const char *source_path,
                               const char *argv0, ErrorList *errors) {
    if (!program || program->kind != NODE_PROGRAM) return;

    /* Scan for import nodes and process them.
       We build a new decls array, inserting imported declarations
       before the current file's own declarations. */

    Node **new_decls = NULL;
    int    new_count = 0;
    int    new_cap   = 0;

    for (int i = 0; i < program->program.count; i++) {
        Node *decl = program->program.decls[i];

        if (decl->kind != NODE_IMPORT) {
            /* keep non-import declarations */
            if (new_count >= new_cap) {
                new_cap = new_cap ? new_cap * 2 : 8;
                new_decls = realloc(new_decls, new_cap * sizeof(Node *));
            }
            new_decls[new_count++] = decl;
            continue;
        }

        /* --- handle import --- */
        const char *mod_name = decl->import_stmt.module_name;

        char *path = module_resolve(mod_name, source_path, argv0);
        if (!path) {
            error_add(errors, decl->line,
                      "cannot find module '%s'", mod_name);
            ast_free(decl);
            continue;
        }

        /* skip if already loaded (duplicate / circular) */
        if (loaded_check_and_add(path)) {
            free(path);
            ast_free(decl);
            continue;
        }

        /* load and parse the module */
        Node *mod_ast = module_load(path, errors);
        if (!mod_ast || errors->count > 0) {
            free(path);
            ast_free(decl);
            continue;
        }

        /* recursively process imports within the loaded module */
        do_process_imports(mod_ast, path, argv0, errors);
        if (errors->count > 0) {
            ast_free(mod_ast);
            free(path);
            ast_free(decl);
            continue;
        }

        /* merge: extract func/struct declarations from module */
        for (int j = 0; j < mod_ast->program.count; j++) {
            Node *mdecl = mod_ast->program.decls[j];
            if (mdecl->kind == NODE_FUNC_DECL ||
                mdecl->kind == NODE_STRUCT_DECL) {
                /* prefix name with module: "abs" → "math.abs" */
                char **name_ptr = (mdecl->kind == NODE_FUNC_DECL)
                    ? &mdecl->func_decl.name
                    : &mdecl->struct_decl.def.name;
                char *old = *name_ptr;
                int len = strlen(mod_name) + 1 + strlen(old) + 1;
                char *qname = malloc(len);
                sprintf(qname, "%s.%s", mod_name, old);
                free(old);
                *name_ptr = qname;

                if (new_count >= new_cap) {
                    new_cap = new_cap ? new_cap * 2 : 8;
                    new_decls = realloc(new_decls, new_cap * sizeof(Node *));
                }
                new_decls[new_count++] = mdecl;
                mod_ast->program.decls[j] = NULL;  /* moved */
            }
        }

        /* free the module's program node (children moved or freed) */
        for (int j = 0; j < mod_ast->program.count; j++) {
            if (mod_ast->program.decls[j])
                ast_free(mod_ast->program.decls[j]);
        }
        free(mod_ast->program.decls);
        free(mod_ast);

        free(path);
        ast_free(decl);  /* free the NODE_IMPORT */
    }

    /* replace program's decls with the merged list */
    free(program->program.decls);
    program->program.decls = new_decls;
    program->program.count = new_count;
}

void process_imports(Node *program, const char *source_path,
                     const char *argv0, ErrorList *errors) {
    loaded_init();

    /* register the root source file so it can't be imported */
    char resolved[PATH_MAX];
    if (realpath(source_path, resolved)) {
        loaded_check_and_add(resolved);
    }

    do_process_imports(program, source_path, argv0, errors);

    loaded_free();
}
