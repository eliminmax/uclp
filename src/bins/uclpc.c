/*
 * SPDX-FileCopyrightText: 2025 - 2026 Eli Array Minkoff
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

#include "mem/checked.h"
#include "mem/dynarray.h"
#include "parser.h"
#include "safety.h"
#include "scanner.h"
#include "token.h"
#include "typenames.h"

#define BUF_SIZE 0x4000

static String read_source(const char *path) {
    int fd = path ? open(path, O_RDONLY) : STDIN_FILENO;
    int err;
    String s = (String){0, NULL};
    if (fd < 0) goto read_error;

    errno = 0;
    off_t file_size = lseek(fd, 0, SEEK_END);
    err = errno;
    REQUIRE(err != EBADF);
    lseek(fd, 0, SEEK_SET);

    switch (err) {
        [[clang::likely]] case 0: {
            ssize_t read_count;
            size_t remaining = file_size;
            s.len = file_size;
            char8_t *_Nonnull source = checked_malloc(file_size);
            char8_t *_Nonnull head = source;
            while ((read_count = read(fd, head, remaining)) != 0) {
                if (read_count < 0) [[clang::unlikely]]
                    goto read_error;
                head += read_count;
                remaining -= read_count;
            }
            s.text = source;
            break;
        }
        case EBADF: UNREACHABLE("fd was just opened");
        case ESPIPE:
        case EINVAL:
        case EOVERFLOW: {
            ssize_t read_count;
            uchar *read_buf = checked_malloc(BUF_SIZE);
            Utf8Buffer buf = (Utf8Buffer){};
            while ((read_count = read(fd, read_buf, BUF_SIZE)) != 0) {
                if (read_count < 0) [[clang::unlikely]] { goto read_error; }
                append_chars(&buf, read_count, read_buf);
            }
            s.len = buf.size;
            s.text = checked_realloc(buf.mem, buf.size);
            free(read_buf);
            break;
        }
        [[clang::unlikely]] default: {
            fprintf(
                stderr,
                "Unexpected error when checking size of %s: %s\n",
                path ? path : "stdin",
                strerror(err)
            );
            exit(2);
        }
    }
    close(fd);
    return s;

read_error:
    err = errno;
    fprintf(
        stderr,
        "Failed to read source code from %s: %s\n",
        path ? path : "stdin",
        strerror(err)
    );
    exit(2);
}

[[noreturn]] [[gnu::cold]] [[gnu::format(__printf__, 2, 5)]]
void report_ice(
    const char *name, const char *fmt, const char *file, int line, ...
) {
    fprintf(stderr, "INTERNAL COMPILER ERROR: %s (%s:%d)\n", name, file, line);
    va_list ap;
    va_start(ap, line);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(NULL);
    abort();
}

void debug_print_token(Token TOK) {
#define DEBUG_TOKENS
#include "lang/tokens.h"
}

int main(int argc, char *argv[]) {
    const char *path = NULL;
    String source;
    switch (argc) {
        case 2: path = argv[1];
        case 0:
        case 1: source = read_source(path); break;
        default: fprintf(stderr, "Usage: %s [filename]\n", argv[0]); return 1;
    }

    Parser p = parser(source);
    Statement s = {.tag = STMT_UNPARSABLE};

    while ((s = get_statement(p)).tag != STMT_END) { dbg_stmt(p, &s); }
    return 0;
}
