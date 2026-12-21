/* SPDX-FileCopyrightText: 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: 0BSD */

#ifndef UCLP_MEM_DYNARRAY_H
#define UCLP_MEM_DYNARRAY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <uchar.h>

#include "checked.h" // IWYU pragma: keep

#define DYN_ARRAY_OF(TYPE) \
    struct { \
        size_t capacity; \
        size_t size; \
        TYPE *_Nonnull mem [[clang::counted_by(size)]]; \
    }

typedef DYN_ARRAY_OF(char8_t) Utf8Buffer;
typedef DYN_ARRAY_OF(uint8_t) ByteBuffer;

inline size_t new_capacity(size_t old_cap) {
    return old_cap >= 8 ? old_cap * 2 : 8;
}

#ifdef UCLP_DYNARRAY
#define APPEND_FUNC(NAME, MEMBER_TYPE, BUF_TYPE) \
    void NAME( \
        BUF_TYPE *_Nonnull buf, \
        size_t size, \
        const MEMBER_TYPE data[restrict _Nonnull size] \
    ) { \
        if (buf->capacity - buf->size < size) { \
            do { \
                buf->capacity = new_capacity(buf->capacity); \
            } while (buf->capacity - buf->size < size); \
            buf->mem = checked_reallocarray( \
                buf->mem, buf->capacity, sizeof(MEMBER_TYPE) \
            ); \
        } \
        memcpy(&buf->mem[buf->size], data, sizeof(MEMBER_TYPE[size])); \
        buf->size += size; \
    }
#else
#define APPEND_FUNC(NAME, MEMBER_TYPE, BUF_TYPE) \
    void NAME( \
        BUF_TYPE *_Nonnull buf, \
        size_t size, \
        const MEMBER_TYPE data[restrict _Nonnull size] \
    );
#endif

APPEND_FUNC(append_chars, char8_t, Utf8Buffer)
APPEND_FUNC(append_bytes, uint8_t, ByteBuffer)

#endif /* UCLP_MEM_DYNARRAY_H */
