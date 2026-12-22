/*
 * SPDX-FileCopyrightText: 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "typeck.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#include "ast.h"
#include "lang/types.h"
#include "mem/checked.h"
#include "mem/dynarray.h"
#include "parser_common.h"
#include "printerr.h"
#include "safety.h"
#include "table.h"
#include "todo.h"

typedef UCLType *_Nullable (*UnaryResolver)(Parser, UCLExpression *_Nonnull);
typedef UCLType *_Nullable (*BinaryResolver)(
    Parser, UCLExpression *_Nonnull, UCLExpression *_Nonnull
);

// Approximation of digits in SIZE_MAX, adapted from chux's StackOverflow answer
// (see https://stackoverflow.com/a/43788824)
static constexpr size_t MAX_SIZE_DIGITS =
    ((sizeof(size_t) * CHAR_BIT) * 28 / 93 + 2);

Alignment ucl_alignof(const UCLType *_Nonnull type) {
    switch (type->tag) {
        case TYPE_OPAQUE: return type->opaque.alignment;
        case TYPE_I8: return ALIGN_8;
        case TYPE_I16: return ALIGN_16;
        case TYPE_I32: return ALIGN_32;
        case TYPE_I64: return ALIGN_64;
        case TYPE_FUNCTION: return ALIGN_PTR;
        case TYPE_POINTER: return ALIGN_PTR;
        case TYPE_ARRAY: return ucl_alignof(type->array.member_type);
        case TYPE_UNINHABITED: return 0;
    }
}

size_t ucl_sizeof(UCLType *_Nonnull type) {
    switch (type->tag) {
        case TYPE_I8: return 1;
        case TYPE_I16: return 2;
        case TYPE_I32: return 4;
        case TYPE_I64: return 8;
        case TYPE_OPAQUE: return type->opaque.size;
        case TYPE_FUNCTION: return 8;
        case TYPE_POINTER: return 8;
        case TYPE_ARRAY:
            return ucl_sizeof(type->array.member_type) * type->array.len;
        case TYPE_UNINHABITED: return 0;
    }
}

[[gnu::malloc,
  nodiscard]] static char8_t *_Nonnull ucl_typename(const UCLType *_Nonnull t);

static UCLType *_Nonnull sys_open_type(Parser p) {
    const String TYPE = {22, u8"func(*i8,i32,i16)->i64"};
    UCLType *t = ht_lookup(p->types, TYPE);
    if (t) return t;
    UCLType *t_i8 = ht_lookup(p->types, (String){2, u8"i8"});
    assert(t_i8 != NULL);
    UCLType *t_i16 = ht_lookup(p->types, (String){3, u8"i16"});
    assert(t_i16 != NULL);
    UCLType *t_i32 = ht_lookup(p->types, (String){3, u8"i32"});
    assert(t_i32 != NULL);
    UCLType *t_i64 = ht_lookup(p->types, (String){3, u8"i64"});
    assert(t_i64 != NULL);
    UCLType *t_chrptr = pointer_to(p->types, p->ag, t_i8);
    assert(t_chrptr != NULL);
    t = group_alloc(p->ag, sizeof(UCLType), alignof(UCLType));
    t->tag = TYPE_FUNCTION;
    t->func = group_alloc(
        p->ag,
        sizeof(*t->func) + sizeof(UCLType[3]),
        alignof(struct ucl_functype)
    );
    t->func->nargs = 3;
    t->func->arg_types[0] = t_chrptr;
    t->func->arg_types[1] = t_i32;
    t->func->arg_types[2] = t_i16;
    t->func->return_type = t_i64;
    ht_set(p->types, TYPE, t);
    assert(ht_lookup(p->types, TYPE));
    return t;
}

static UCLType *_Nonnull sys_close_type(Parser p) {
    const String TYPE = {14, u8"func(i32)->i64"};
    UCLType *t = ht_lookup(p->types, TYPE);
    if (t) return t;
    UCLType *t_i32 = ht_lookup(p->types, (String){3, u8"i32"});
    assert(t_i32 != NULL);
    UCLType *t_i64 = ht_lookup(p->types, (String){3, u8"i64"});
    assert(t_i64 != NULL);
    t = group_alloc(p->ag, sizeof(UCLType), alignof(UCLType));
    t->tag = TYPE_FUNCTION;
    t->func = group_alloc(
        p->ag, sizeof(*t->func) + sizeof(UCLType), alignof(struct ucl_functype)
    );
    t->func->nargs = 1;
    t->func->arg_types[0] = t_i32;
    t->func->return_type = t_i64;
    ht_set(p->types, TYPE, t);
    assert(ht_lookup(p->types, TYPE));
    return t;
}

static UCLType *_Nonnull sys_read_write_type(Parser p) {
    const String TYPE = {22, u8"func(i32,*i8,i64)->i64"};
    UCLType *t = ht_lookup(p->types, TYPE);
    if (t) return t;

    UCLType *t_i32 = ht_lookup(p->types, (String){3, u8"i32"});
    assert(t_i32 != NULL);
    UCLType *t_i64 = ht_lookup(p->types, (String){3, u8"i64"});
    assert(t_i64 != NULL);

    t = group_alloc(p->ag, sizeof(UCLType), alignof(UCLType));
    t->tag = TYPE_FUNCTION;
    t->func = group_alloc(
        p->ag,
        sizeof(*t->func) + sizeof(UCLType[3]),
        alignof(struct ucl_functype)
    );

    t->func->nargs = 3;
    t->func->arg_types[0] = t_i32;
    t->func->return_type = t_i64;

    ht_set(p->types, TYPE, t);
    assert(ht_lookup(p->types, TYPE));
    return t;
}

void write_type(const UCLType *_Nonnull type, Utf8Buffer *buf) {
    switch (type->tag) {
        case TYPE_POINTER:
            if (type->pointee_type) {
                append_chars(buf, 1, u8"*");
                write_type(type->pointee_type, buf);
            } else {
                append_chars(buf, 8, u8"*dynamic");
            }
            break;
        case TYPE_OPAQUE: {
            struct ucl_opaque_type opaque = type->opaque;
            char numbuf[MAX_SIZE_DIGITS + 11];
            size_t sz =
                sprintf(numbuf, "opaque.%zu.%d", opaque.size, opaque.alignment);
            append_chars(buf, sz, (uchar *)numbuf);
            break;
        }
        case TYPE_I8: append_chars(buf, 2, u8"i8"); break;
        case TYPE_I16: append_chars(buf, 3, u8"i16"); break;
        case TYPE_I32: append_chars(buf, 3, u8"i32"); break;
        case TYPE_I64: append_chars(buf, 3, u8"i64"); break;
        case TYPE_ARRAY: {
            write_type(type->array.member_type, buf);
            char numbuf[MAX_SIZE_DIGITS + 3];
            size_t sz = sprintf(numbuf, "[%zu]", type->array.len);
            append_chars(buf, sz, (uchar *)numbuf);
            break;
        }
        case TYPE_FUNCTION: {
            append_chars(buf, 5, u8"func(");
            if (type->func->nargs) {
                write_type(type->func->arg_types[0], buf);
                for (int i = 1; i < type->func->nargs; i++) {
                    append_chars(buf, 1, u8",");
                    write_type(type->func->arg_types[i], buf);
                }
            }
            append_chars(buf, 1, u8")");
            if (type->func->return_type) {
                append_chars(buf, 2, u8"->");
                write_type(type->func->return_type, buf);
            }
            break;
        }
        case TYPE_UNINHABITED: append_chars(buf, 13, u8"<uninhabited>");
    }
}

UCLType *_Nonnull pointer_to(
    HashTable types, AllocGroup ag, UCLType *_Nonnull type
) {
    Utf8Buffer b = {};
    append_chars(&b, 1, u8"*");
    write_type(type, &b);
    UCLType *_Nullable t;
    if (!(t = ht_lookup(types, as_string(b)))) {
        t = checked_malloc(sizeof(UCLType));
        t->tag = TYPE_POINTER;
        t->pointee_type = type;
        ht_set(types, as_string(b), t);
        group_claim(ag, t);
    }
    free(b.mem);
    return t;
}

UCLType *_Nonnull array_of(Parser p, size_t len, UCLType *_Nonnull mem_type) {
    Utf8Buffer name = {};
    write_type(mem_type, &name);
    char numbuf[MAX_SIZE_DIGITS + 3];
    size_t sz = sprintf(numbuf, "[%zu]", len);
    append_chars(&name, sz, (uchar *)numbuf);
    String key = as_string(name);
    UCLType *type = ht_lookup(p->types, key);
    if (type) {
        free(name.mem);
    } else {
        type = checked_malloc(sizeof(UCLType));
        type->tag = TYPE_ARRAY;
        type->array.len = len;
        type->array.member_type = mem_type;
        ht_set(p->types, key, type);
        group_claim(p->ag, name.mem);
        group_claim(p->ag, type);
    }
    return type;
}

[[gnu::cold]] [[nodiscard]] static char8_t *_Nonnull ucl_typename(
    const UCLType *_Nonnull t
) {
    Utf8Buffer buf = (Utf8Buffer){};
    write_type(t, &buf);
    append_chars(&buf, 1, u8"");
    return buf.mem;
}

extern inline bool is_numeric(const UCLType *_Nonnull);

static bool ensure_numeric(
    Parser p, AstSpan span, const char *op, const UCLType *_Nonnull t
) {
    if (is_numeric(t)) [[clang::likely]] { return true; }
    auto buf = ucl_typename(t);

    error_at_span(
        p->scanner, span, u8"%s requires a numeric operand, not a %s", op, buf
    );

    free(buf);
    return false;
}

static bool typeck_unary(Parser p, UCLExpression *_Nonnull expr) {
    REQUIRE(expr->tag == XPR_UNARY);
    struct unary_expression *unary = &expr->unary;
    REQUIRE(unary->operand->type != NULL);
    UCLType *_Nonnull inner_type = unary->operand->type;
    AstSpan span = expr->span;
    switch (unary->op) {
        case TOKEN_REF:
            error_at_span(
                p->scanner,
                span,
                u8"'.&' syntax is deprecated - use plain '&'.\n"
            );

            [[fallthrough]];
        case TOKEN_BIT_AND:
            return expr->type = pointer_to(p->types, p->ag, inner_type);

        case TOKEN_LOGICAL_NOT:
            if (!is_numeric(inner_type) && inner_type->tag != TYPE_POINTER)
                [[clang::unlikely]] {
                char8_t *name = ucl_typename(inner_type);
                error_at_span(
                    p->scanner,
                    span,
                    u8"logical not can't be perfomed on a %s",
                    name
                );
                free(name);
                return false;
            }
            expr->type = ht_lookup(p->types, (String){2, u8"i8"});

        case TOKEN_BIT_NOT:
            if (!ensure_numeric(p, span, "bitwise not", expr->type))
                return false;
            expr->type = inner_type;
            return true;

        case TOKEN_MINUS:
            if (!ensure_numeric(p, span, "unary negation", inner_type))
                return false;
            expr->type = inner_type;
            return true;

        case TOKEN_SIGNED_BITCAST_8:
        case TOKEN_UNSIGNED_BITCAST_8:
            if (!ensure_numeric(p, span, "bitcast", inner_type)) return false;
            if (!expr->type) {
                expr->type = ht_lookup(p->types, (String){2, u8"i8"});
            }
            return true;

        case TOKEN_SIGNED_BITCAST_16:
        case TOKEN_UNSIGNED_BITCAST_16:
            if (!ensure_numeric(p, span, "bitcast", inner_type)) return false;
            if (!expr->type) {
                expr->type = ht_lookup(p->types, (String){3, u8"i16"});
            }
            return true;

        case TOKEN_SIGNED_BITCAST_32:
        case TOKEN_UNSIGNED_BITCAST_32:
            if (!ensure_numeric(p, span, "bitcast", inner_type)) return false;
            if (!expr->type) {
                expr->type = ht_lookup(p->types, (String){3, u8"i32"});
            }
            return true;

        case TOKEN_SIGNED_BITCAST_64:
        case TOKEN_UNSIGNED_BITCAST_64:
            if (!ensure_numeric(p, span, "bitcast", inner_type)) return false;
            if (!expr->type) {
                expr->type = ht_lookup(p->types, (String){3, u8"i64"});
            }
            return true;

        case TOKEN_DEREF:
            error_at_span(
                p->scanner,
                span,
                u8"'.*' syntax is deprecated - use plain '*'.\n"
            );
            [[fallthrough]];
        case TOKEN_MUL: {
            if (inner_type->tag == TYPE_POINTER) [[clang::likely]] {
                if (inner_type->pointee_type != NULL) [[clang::likely]] {
                    expr->type = inner_type->pointee_type;
                    return true;
                } else {
                    error_at_span(
                        p->scanner,
                        span,
                        u8"can't dereference dynamic pointer.\n"
                    );
                    return false;
                }
            } else {
                char8_t *type_name = ucl_typename(inner_type);
                error_at_span(
                    p->scanner,
                    span,
                    u8"can't dereference non-pointer type %s",
                    type_name
                );
                free(type_name);
                return false;
            }
        }

        default:
            UNREACHABLE("Parser would not have generated AST with invalid op");
    }
}

static bool typeck_bin(Parser p, UCLExpression *_Nonnull expr) {
    REQUIRE(expr->tag == XPR_BINARY);
    REQUIRE(expr->binary.lhs->type != NULL);
    REQUIRE(expr->binary.rhs->type != NULL);

    UCLType *_Nonnull lhs = expr->binary.lhs->type;
    UCLType *_Nonnull rhs = expr->binary.rhs->type;

    switch (expr->binary.op) {
        case TOKEN_PLUS:
        case TOKEN_MINUS:
            if ((is_numeric(lhs) && rhs->tag == TYPE_POINTER) ||
                (lhs->tag == TYPE_POINTER && is_numeric(rhs))) {
                TODO("Pointer arithmetic not yet implemented");
            }
            [[fallthrough]];
        case TOKEN_MUL:
        case TOKEN_SIGNED_MUL:
        case TOKEN_DIV:
        case TOKEN_MOD:
        case TOKEN_SIGNED_DIV:
        case TOKEN_SIGNED_MOD:
            if (!is_numeric(lhs)) [[clang::unlikely]] {
                char8_t *type_name = ucl_typename(lhs);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"Can't perform arithmetic on %s",
                    type_name
                );

                free(type_name);
                return false;
            }
            if (lhs != rhs) [[clang::unlikely]] { goto mismatch; }
            expr->type = lhs;
            return true;

        case TOKEN_EQ:
        case TOKEN_NE:
            if (lhs != rhs) [[clang::unlikely]] { goto mismatch; }
            switch (lhs->tag) {
                case TYPE_POINTER:
                case TYPE_I8:
                case TYPE_I16:
                case TYPE_I32:
                case TYPE_I64:
                    goto return_bool;

                [[clang::unlikely]] default:
                    char8_t *type_name = ucl_typename(lhs);
                    error_at_span(
                        p->scanner,
                        expr->span,
                        u8"Equality checks not supported for %s",
                        type_name
                    );
                    free(type_name);
                    return false;
            }

        case TOKEN_LT:
        case TOKEN_GT:
        case TOKEN_LE:
        case TOKEN_GE:
        case TOKEN_SIGNED_LT:
        case TOKEN_SIGNED_GT:
        case TOKEN_SIGNED_LE:
        case TOKEN_SIGNED_GE:
            if (lhs != rhs) {
                if (lhs->tag != TYPE_POINTER || rhs->tag != TYPE_POINTER)
                    [[clang::unlikely]] {
                    char8_t *lhs_name = ucl_typename(lhs);
                    char8_t *rhs_name = ucl_typename(rhs);
                    error_at_span(
                        p->scanner,
                        expr->span,
                        u8"Can only order 2 integers of the same size or 2 "
                        u8"pointers, not a %s and a %s",
                        lhs_name,
                        rhs_name
                    );
                    free(lhs_name);
                    free(rhs_name);
                    return false;
                }
            }

            expr->type = ht_lookup(p->types, (String){2, u8"i8"});
            REQUIRE(expr->type);
            return true;

        case TOKEN_LOGICAL_AND:
        case TOKEN_LOGICAL_OR: {
            if ((is_numeric(lhs) || lhs->tag == TYPE_POINTER)) {
                if (is_numeric(rhs) || rhs->tag == TYPE_POINTER) {
                    expr->type = rhs;
                    return true;
                } else {
                    char8_t *rhs_name = ucl_typename(rhs);
                    error_at_span(
                        p->scanner,
                        expr->span,
                        u8"Can't use %s as a boolean value",
                        rhs_name
                    );
                    free(rhs_name);
                    return false;
                }
            } else {
                char8_t *lhs_name = ucl_typename(lhs);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"Can't use %s as a boolean value",
                    lhs_name
                );
                free(lhs_name);
                return false;
            }
        }

        case TOKEN_BIT_NOT:
        case TOKEN_BIT_AND:
        case TOKEN_BIT_OR:
        case TOKEN_BIT_XOR:
            if (!is_numeric(lhs)) {
                char8_t *lhs_name = ucl_typename(lhs);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"Can't perform bitwise operations on %s",
                    lhs_name
                );
                free(lhs_name);
                return false;
            }
            if (lhs != rhs) [[clang::unlikely]] { goto mismatch; }
            expr->type = lhs;
            return true;

        case TOKEN_SHR_LOG:
        case TOKEN_SHR_ARITH:
        case TOKEN_SHL:
            if (!is_numeric(lhs)) {
                char8_t *lhs_name = ucl_typename(lhs);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"Can't perform bit shift operations on %s",
                    lhs_name
                );
                free(lhs_name);
                return false;
            }
            if (!is_numeric(rhs)) {
                char8_t *rhs_name = ucl_typename(rhs);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"Shift amount must be a number, not %s",
                    rhs_name
                );
                free(rhs_name);
                return false;
            }
            expr->type = lhs;
            return true;
        default:
            UNREACHABLE("Parser would not have generated AST with invalid op");
    }

return_bool:
    expr->type = ht_lookup(p->types, (String){2, u8"i8"});
    REQUIRE(expr->type);
    return true;

mismatch:
    auto lhs_buf = ucl_typename(lhs);
    auto rhs_buf = ucl_typename(rhs);
    error_at_span(
        p->scanner,
        expr->span,
        u8"Operator requires LHS and RHS to have the same type, but LHS is %s "
        u8"and RHS is %s",
        lhs_buf,
        rhs_buf
    );
    free(lhs_buf);
    free(rhs_buf);
    return false;
}

bool typeck_expr(Parser p, UCLExpression *_Nonnull expr) {
    switch (expr->tag) {
        case XPR_VAR: // handled by type_of_binding in parser
            [[fallthrough]];
        case XPR_LITERAL: REQUIRE(expr->type != NULL); return true;
        case XPR_UNARY: return typeck_unary(p, expr);
        case XPR_BINARY: return typeck_bin(p, expr);
        case XPR_FUNC_CALL: TODO();
        case XPR_GROUP:
            REQUIRE(expr->grouped->type != NULL);
            expr->type = expr->grouped->type;
            return true;
        case XPR_TYPECAST: {
            REQUIRE(expr->type != NULL);

            TODO("Check cast compatibility");
        }
        case XPR_ARRAY: {
            auto array = expr->array;
            REQUIRE(array->size > 0);

            if (array->type && array->vals[0]->type != array->type) {
                char8_t *arr_type = ucl_typename(array->type);
                char8_t *contained_type = ucl_typename(array->vals[0]->type);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"array declared as %s contains %s",
                    arr_type,
                    contained_type
                );
                free(arr_type);
                free(contained_type);
                return false;
            }

            for (size_t i = 0; i < array->size; i++) {
                if (i && array->vals[i]->type != array->vals[0]->type) {
                    char8_t *type_a = ucl_typename(array->vals[0]->type);
                    char8_t *type_b = ucl_typename(array->vals[i]->type);
                    error_at_span(
                        p->scanner,
                        expr->span,
                        u8"array contains both %s and %s",
                        type_a,
                        type_b
                    );
                    free(type_a);
                    free(type_b);
                    return false;
                }
            }

            REQUIRE(array->type != NULL);
            expr->type = array_of(p, array->size, array->type);
        }

        case XPR_ASSIGN:
            auto assign = expr->assign;
            // TODO: check assignment type compatibility
            expr->type = assign.place->type;
            return true;
        case XPR_INDEX:
            auto index = expr->index;
            // TYPE
            if (!is_numeric(index.index->type)) {
                char8_t *index_type = ucl_typename(index.index->type);
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"can't use non-numeric type %s to index an array",
                    index_type
                );
                free(index_type);
                return false;
            }

            // ERROR MESSAGE
            switch (index.array->type->tag) {
                case TYPE_POINTER:
                    if (!(expr->type = index.array->type->pointee_type)) {
                        error_at_span(
                            p->scanner,
                            expr->span,

                            u8"can't index a dynamic pointer"
                        );
                        return false;
                    }
                    return true;

                case TYPE_ARRAY:
                    expr->type = index.array->type->array.member_type;
                    return true;

                [[clang::unlikely]] default: {
                    char8_t *ty = ucl_typename(index.array->type);
                    error_at_span(
                        p->scanner, expr->span, u8"can't index %s", ty
                    );
                    free(ty);
                    return false;
                }
            }

            expr->type = index.array->type->array.member_type;
            return true;
        case XPR_SYS: {
            UCLType *t = ht_lookup(p->types, (String){1, u8"\""});
            if (!t) {
                t = group_alloc(p->ag, sizeof(*t), alignof(*t));
                t->tag = TYPE_UNINHABITED;
                ht_set(p->types, (String){1, u8"\""}, t);
            }
            expr->type = t;
            return true;
        }
        case XPR_GET: {
            if (expr->get.obj->tag != XPR_SYS) [[clang::unlikely]] {
                error_at_span(
                    p->scanner,
                    expr->span,
                    u8"can't get anything other than syscalls"
                );
                return false;
            }
            String *ident = expr->get.ident;
            switch (ident->len) {
                case 4: {
                    if (memcmp(ident->text, u8"read", 4) == 0) {
                        expr->type = sys_read_write_type(p);
                        return true;
                    } else if (memcmp(ident->text, u8"open", 4) == 0) {
                        expr->type = sys_open_type(p);
                        return true;
                    }
                }
                case 5:
                    if (memcmp(ident->text, u8"write", 5) == 0) {
                        expr->type = sys_read_write_type(p);
                        return true;
                    } else if (memcmp(ident->text, u8"close", 5) == 0) {
                        expr->type = sys_close_type(p);
                        return true;
                    }
            }
            [[clang::unlikely]];
            error_at_span(p->scanner, expr->span, u8"unsupported syscall");
            return false;
        }
    }
}

static bool typeck_cond(Parser p, const UCLExpression *expr) {
    REQUIRE(expr->type != NULL);
    if (!(is_numeric(expr->type) || expr->type->tag == TYPE_POINTER)) {
        char8_t *ty = ucl_typename(expr->type);
        error_at_span(
            p->scanner, expr->span, u8"type %s is not a valid conditional", ty
        );
        free(ty);
        return false;
    }
    return true;
}

bool typeck_stmt(Parser p, Statement *_Nonnull stmt) {
    switch (stmt->tag) {
        case STMT_UNPARSABLE: return false;

        case STMT_BLOCK: return true;

        case STMT_IF: return typeck_cond(p, stmt->conditional.cond);

        case STMT_WHILE: return typeck_cond(p, stmt->while_loop.cond);
        // currently type checked within parser to properly infer variable type
        case STMT_FOREACH: return true;
        case STMT_RETURN: {
            if (p->current_return_type) {
                if (!stmt->return_value) {
                    char8_t *typename = ucl_typename(p->current_return_type);
                    error_at_span(
                        p->scanner,
                        stmt->span,
                        u8"empty return statement - should return a %s",
                        typename
                    );
                    free(typename);
                    return false;
                } else if (stmt->return_value->type != p->current_return_type) {
                    char8_t *returned = ucl_typename(stmt->return_value->type);
                    ;
                    char8_t *required = ucl_typename(p->current_return_type);
                    error_at_span(
                        p->scanner,
                        stmt->span,
                        u8"Error: returning a %s where a %s is required.\n",
                        returned,
                        required
                    );
                    free(returned);
                    free(required);
                    return false;
                }
            } else if (stmt->return_value) {
                error_at_span(
                    p->scanner,
                    stmt->span,
                    u8"returning a value from a function that returns no value"
                );
                return false;
            }
            return true;
        }
        case STMT_EXPR: assert(stmt->expr->type != NULL); return true;
        case STMT_BREAK: TODO();
        case STMT_VAR_DEC: assert(stmt->declaration.type != NULL); return true;
        case STMT_FUN_DEC: return true;
        case STMT_EXTERN_VAR: TODO();
        case STMT_EXTERN_FUN: TODO();
        case STMT_END: return true;
    }
}
