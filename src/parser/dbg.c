/*
 * SPDX-FileCopyrightText: 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include <inttypes.h>
#include <stddef.h>
#include <unistd.h>

#include "annotations.h"
#include "mem/dynarray.h"
#include "parser.h"
#include "safety.h"
#include "todo.h"
#include "typeck.h"

#define USE [[clang::use_handle("parser")]]

static void write_indent(Utf8Buffer *buf, size_t indent) {
    while (indent > 8) [[clang::unlikely]] {
        append_chars(buf, 16, u8"                ");
        indent -= 8;
    }
    if (indent) append_chars(buf, indent * 2, u8"                ");
}

static void dbg_stmt_inner(
    USE const Parser p, const Statement *stmt, Utf8Buffer *buf, size_t indent
);

#define FIXED(s) append_chars(buf, sizeof(s) - 1, u8##s)

static void dbg_expr_inner(
    USE const Parser p,
    const UCLExpression *_Nonnull expr,
    Utf8Buffer *buf,
    size_t indent
) {
    REQUIRE(expr->span.end > expr->span.start);
    const char8_t *start = expr->span.start;
    const char8_t NODEREF *end = expr->span.end;
    write_indent(buf, indent);
    FIXED("<\"");
    append_chars(buf, end - start, (const char8_t *)start);
    FIXED("\"> (");
    write_type(expr->type, buf);
    FIXED("):\n");
    write_indent(buf, indent);

    switch (expr->tag) {
        case XPR_LITERAL:
            FIXED("Literal ");
            write_type(expr->type, buf);
            FIXED(" `");
            append_chars(buf, end - start, (const char8_t *)start);
            FIXED("`");
            break;
        case XPR_VAR:
            FIXED("Variable `");
            append_chars(buf, end - start, (const char8_t *)start);
            FIXED("`");
            break;
        case XPR_UNARY: {
            FIXED("Unary `");
            append_chars(buf, end - start, (const char8_t *)start);
            FIXED("`(\n");
            dbg_expr_inner(p, expr->unary.operand, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_BINARY: {
            FIXED("Binary `");
            append_chars(buf, end - start, (const char8_t *)start);
            FIXED("`(\n");
            dbg_expr_inner(p, expr->binary.lhs, buf, indent + 1);
            FIXED(",\n");
            dbg_expr_inner(p, expr->binary.rhs, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_FUNC_CALL: {
            FIXED("Call `");
            append_chars(buf, end - start, (const char8_t *)start);
            FIXED("`(\n");
            dbg_expr_inner(p, expr->func_call->callee, buf, indent + 1);
            for (unsigned i = 0; i < expr->func_call->nargs; i++) {
                FIXED(",\n");
                write_indent(buf, indent);
                dbg_expr_inner(p, &expr->func_call->args[i], buf, indent + 1);
            }
            FIXED(")");
            break;
        }
        case XPR_GROUP: {
            FIXED("Group (\n");
            dbg_expr_inner(p, expr->grouped, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_TYPECAST: {
            FIXED("Cast to ");
            write_type(expr->type, buf);
            FIXED("(\n");
            dbg_expr_inner(p, expr->type_cast.inner, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_ARRAY: {
            FIXED("Array [\n");
            for (size_t i = 0; i < expr->array->size; i++) {
                dbg_expr_inner(p, expr->array->vals[i], buf, indent + 1);
                FIXED(",\n");
            }

            write_indent(buf, indent);
            FIXED("]");
            break;
        }
        case XPR_ASSIGN: {
            if (expr->assign.op == TOKEN_EQ) {
                FIXED("Assign(\n");
            } else {
                FIXED("Compound Assign <");
                append_chars(buf, end - start, (const char8_t *)start);
                FIXED(">(\n");
            }
            dbg_expr_inner(p, expr->assign.place, buf, indent + 1);
            FIXED(",\n");
            dbg_expr_inner(p, expr->assign.value, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_INDEX: {
            FIXED("Index(\n");
            dbg_expr_inner(p, expr->index.array, buf, indent + 1);
            FIXED(",\n");
            dbg_expr_inner(p, expr->index.index, buf, indent + 1);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
        case XPR_SYS: {
            FIXED("<dummy syscall interface>");
            break;
        }
        case XPR_GET: {
            FIXED("Get(\n");
            dbg_expr_inner(p, expr->get.obj, buf, indent + 1);
            FIXED(",\n");
            write_indent(buf, indent + 1);
            append_chars(buf, expr->get.ident->len, expr->get.ident->text);
            FIXED("\n");
            write_indent(buf, indent);
            FIXED(")");
            break;
        }
    }
}

static void dbg_func(
    USE const Parser p,
    const struct function_decl *dec,
    Utf8Buffer *buf,
    size_t indent
) {
    switch (dec->tag) {
        case FUNC_DEFINITION: {
            FIXED("Function Definition:\n");
            break;
        }
        case FUNC_DECLARATION: {
            FIXED("Function Declaration:\n");
            break;
        }
        case FUNC_INTERNAL: {
            FIXED("Internal Function:\n");
            break;
        }
        case FUNC_DYNAMIC: {
            FIXED("Dynamically-Linked Function:\n");
            break;
        }
    }
    if (dec->return_type) {
        write_indent(buf, indent + 1);
        FIXED("Returns: ");
        write_type(dec->return_type, buf);
        FIXED("\n");
    }

    write_indent(buf, indent + 1);
    FIXED("Arg count: ");
    char8_t argc_buf[5];
    int nargs = sprintf((char *)argc_buf, "%" PRIu8 "\n", dec->nargs);
    append_chars(buf, nargs, argc_buf);

    write_indent(buf, indent + 1);
    if (dec->nargs) {
        FIXED("Args:\n");
        for (unsigned i = 0; i < dec->nargs; i++) {
            auto arg = &dec->args[i];
            write_indent(buf, indent + 2);
            append_chars(buf, arg->name->len, arg->name->text);
            FIXED(": ");
            write_type(arg->type, buf);
            FIXED(",\n");
        }
        write_indent(buf, indent + 1);
    }
    if (dec->tag == FUNC_DEFINITION) {
        write_indent(buf, indent + 1);
        FIXED("Body:\n");
        for (size_t i = 0; i < dec->body.size; i++) {
            dbg_stmt_inner(p, &dec->body.statements[i], buf, indent + 2);
        }
    } else if (dec->tag == FUNC_DYNAMIC) {
        auto dynamic = dec->dynamic;
        write_indent(buf, indent + 1);
        FIXED("Loaded from symbol \"");
        append_chars(buf, dynamic.symbol->len, dynamic.symbol->text);
        FIXED("\" in shared object \"");
        append_chars(buf, dynamic.dlopen_name->len, dynamic.dlopen_name->text);
        FIXED("\"");
    }
}

void dbg_expr(USE const Parser p, const UCLExpression *_Nonnull expr) {
    Utf8Buffer buf = {};
    dbg_expr_inner(p, expr, &buf, 0);

    size_t len = buf.size;
    char8_t *c = buf.mem;

    NODEREF char8_t *end = buf.mem + buf.size;

    while (c < end) {
        auto w = write(STDERR_FILENO, c, len);
        if (w < 0) {
            perror("Failed to write to stderr");
            free(buf.mem);
            return;
        }
        c += w;
        len -= w;
    }

    free(buf.mem);
}

static void dbg_stmt_inner(
    USE const Parser p, const Statement *stmt, Utf8Buffer *buf, size_t indent
) {
    if (stmt->tag == STMT_END) return;
    if (stmt->tag == STMT_UNPARSABLE) return;

    REQUIRE(stmt->span.end > stmt->span.start);

    const char8_t *start = stmt->span.start;
    const char8_t *end = stmt->span.end;

    write_indent(buf, indent);
    FIXED("Statement <\"");
    append_chars(buf, end - start, (const char8_t *)start);
    FIXED("\">:\n");
    indent++;
    write_indent(buf, indent);

    switch (stmt->tag) {
        case STMT_UNPARSABLE: FIXED("UNPARSABLE\n"); break;

        case STMT_BLOCK: {
            FIXED("Block:\n");
            auto block = stmt->block;
            for (size_t i = 0; i < block->size; i++) {
                dbg_stmt_inner(p, &block->statements[i], buf, indent + 1);
            }
            write_indent(buf, indent);
            FIXED("}");
            break;
        }

        case STMT_IF: {
            FIXED("If\n");
            write_indent(buf, indent + 1);
            FIXED("Condition:\n");
            dbg_expr_inner(p, stmt->conditional.cond, buf, indent + 2);
            write_indent(buf, indent + 1);
            FIXED("Then:\n");
            dbg_stmt_inner(p, stmt->conditional.if_body, buf, indent + 2);
            if (stmt->conditional.else_body) {
                write_indent(buf, indent + 1);
                FIXED("Else:\n");
                dbg_stmt_inner(p, stmt->conditional.else_body, buf, indent + 2);
            }
            break;
        }

        case STMT_WHILE: {
            FIXED("While\n");
            auto _while = &stmt->while_loop;
            if (_while->label) {
                write_indent(buf, indent + 1);
                FIXED("Label: ");
                append_chars(
                    buf,
                    _while->label->len,
                    (const char8_t *)_while->label->text
                );
                FIXED("\n");
            }
            write_indent(buf, indent + 1);
            FIXED("Condition:\n");
            dbg_expr_inner(p, _while->cond, buf, indent + 2);
            write_indent(buf, indent + 1);
            break;
        }

        case STMT_FOREACH: {
            auto foreach = &stmt->foreach_loop;
            FIXED("Foreach\n");
            if (foreach->label) {
                write_indent(buf, indent + 1);
                FIXED("Label: ");
                append_chars(
                    buf,
                    foreach->label->len,
                    (const char8_t *)foreach->label->text
                );
                FIXED("\n");
            }
            write_indent(buf, indent + 1);
            FIXED("Iter Var: \"");
            append_chars(
                buf,
                foreach->iter_var.len,
                (const char8_t *)foreach->iter_var.text
            );
            FIXED("\"\n");
            write_indent(buf, indent + 1);
            FIXED("Iterating over:\n");
            dbg_expr_inner(p, foreach->array, buf, indent + 2);
            FIXED("\n");
            write_indent(buf, indent + 1);
            FIXED("Body:\n");
            dbg_stmt_inner(p, foreach->body, buf, indent + 2);
            break;
        }

        case STMT_RETURN: {
            UCLExpression *_Nullable ret = stmt->return_value;
            if (ret) {
                FIXED("Return:\n");
                dbg_expr_inner(p, ret, buf, indent + 1);
            } else {
                FIXED("Return");
            }
            break;
        }

        case STMT_EXPR: {
            FIXED("Expr:\n");
            dbg_expr_inner(p, stmt->expr, buf, indent + 1);
            break;
        }

        case STMT_BREAK: {
            String *label = stmt->break_label;
            if (label) {
                FIXED("Break \"");
                append_chars(buf, label->len, (const char8_t *)label->text);
                FIXED("\"\n");
            } else {
                FIXED("Break\n");
            }
        }

        case STMT_VAR_DEC: {
            auto dec = &stmt->declaration;
            FIXED("Declare ");
            switch (dec->placement) {
                case STORE_STACK: break;
                case STORE_STATIC: FIXED("[static] ");
            }

            append_chars(
                buf, dec->ident->len, (const char8_t *)dec->ident->text
            );

            if (dec->type) {
                FIXED(": [");
                write_type(dec->type, buf);
                FIXED("]");
            }

            if (dec->value) {
                FIXED(":\n");
                dbg_expr_inner(p, dec->value, buf, indent + 1);
            }

            break;
        }

        case STMT_FUN_DEC: dbg_func(p, stmt->fun_dec, buf, indent); break;
        case STMT_EXTERN_VAR: TODO();
        case STMT_EXTERN_FUN: TODO();
        case STMT_END: UNREACHABLE("explicitly handled already");
    }
}

#undef FIXED

void dbg_stmt(USE const Parser p, const Statement *_Nonnull stmt) {
    Utf8Buffer buf = {};
    dbg_stmt_inner(p, stmt, &buf, 0);

    size_t len = buf.size;
    char8_t *c = buf.mem;

    NODEREF char8_t *end = buf.mem + buf.size;

    while (c < end) {
        auto w = write(STDERR_FILENO, c, len);
        if (w < 0) {
            perror("Failed to write to stderr");
            free(buf.mem);
            return;
        }
        c += w;
        len -= w;
    }

    free(buf.mem);
    write(STDERR_FILENO, "\n", 1);
}
