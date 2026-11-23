/*
 * SPDX-FileCopyrightText: 2025 - 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */

#ifndef SIZED_STRING_H
#define SIZED_STRING_H

#include <stddef.h>
#include <uchar.h>

#include "mem/dynarray.h"

typedef struct {
    size_t len;
    const char8_t *text [[gnu::nonstring, clang::counted_by(len)]];
} String;

inline String as_string(const Utf8Buffer b) {
    return (String){.len = b.size, .text = b.mem};
}

#endif /* SIZED_STRING_H */
