/*
 * SPDX-FileCopyrightText: 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <uchar.h>

#include "parser.h" // IWYU pragma: export
#include "scanner.h"
#include "string_manager.h"
#include "table.h"
#include "token.h"

struct var_scope {
    struct var_scope *_Nullable outer;
    HashTable vars;
};

// Metadata about a variable declaration
struct declaration {
    UCLType *_Nonnull type;
    // used for error reporting when shadowing within the same scope
    size_t line;
};

struct parser {
    Scanner scanner;
    AllocGroup ag;
    StringPool idents;
    HashTable types;

    struct {
        size_t count;
        size_t cap;
        void *_Nonnull *_Nullable ptrs;
    } build_allocs;
    struct var_scope *_Nullable current_vars;
    UCLType *_Nullable current_return_type;
    size_t ntokens;
    size_t token_cap;
    size_t head;
    Token *_Nullable tokens [[clang::counted_by(ntokens)]];
    bool panicking;
    bool had_error;
};

[[gnu::cold, gnu::format(__printf__, 4, 5)]]
void error_at_span(
    [[clang::use_handle("scanner")]] const Scanner s,
    size_t line,
    AstSpan span,
    const char8_t *_Nonnull fmt,
    ...
);
