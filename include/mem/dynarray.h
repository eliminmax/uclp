/* SPDX-FileCopyrightText: 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: 0BSD */

#ifndef UCLP_MEM_DYNARRAY_H
#define UCLP_MEM_DYNARRAY_H

#include <stddef.h>
#include <stdint.h>
#include <uchar.h>

typedef struct {
    size_t capacity;
    size_t size;
    char8_t *_Nonnull mem [[clang::counted_by(size)]];
} Utf8Buffer;

inline size_t new_capacity(size_t old_cap) {
    return old_cap >= 8 ? old_cap * 2 : 8;
}

void append_chars(
    Utf8Buffer *_Nonnull buf,
    size_t size,
    const char8_t data[_Nonnull restrict size]
);

#endif /* UCLP_MEM_DYNARRAY_H */
