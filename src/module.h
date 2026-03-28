#ifndef MODULE_H
#define MODULE_H

#include "ast.h"
#include "util.h"

/*
 * Process all NODE_IMPORT declarations in the program AST.
 *
 * For each import:
 *   1. Resolve the module name to a file path
 *   2. Lex + parse the module file
 *   3. Recursively process imports in the module
 *   4. Merge the module's declarations into the root program
 *   5. Remove the NODE_IMPORT node
 *
 * source_path is the path of the root source file (used for relative
 * module resolution).  argv0 is argv[0] (used for compiler-relative
 * lib/ lookup).
 */
void process_imports(Node *program, const char *source_path,
                     const char *argv0, ErrorList *errors);

#endif
