/*
 *  utils.c  --  miscellaneous utility functions
 *
 *  Copyright (C) 1998,2002 by Massimiliano Ghilardi
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include "defines.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <ctype.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <stdint.h>
#ifdef HAVE_FLOCK
#  include <sys/file.h>
#endif
#include <sys/stat.h>
#ifdef HAVE_CYGWIN_CONV_PATH
#include <sys/cygwin.h>
#endif

#include "main.h"
#include "utils.h"
#include "list.h"
#include "cmd.h"
#include "cmd2.h"
#include "beam.h"
#include "tty.h"
#include "edit.h"
#include "eval.h"
#include "log.h"
#include "tls.h"
#include "charset.h"
#include "width.h"
#include "sgr.h"
#include "charname.h"
#include "secret.h"

enum {
    SAVEFILEVER = 9,            /* current version */
    UTF8_SAVEFILEVER = 8,       /* version when files became UTF-8 */
};

static bool can_suspend = false; /* true if a shell can resume us */

/*
 * restore the terminal, print that memory ran out and terminate, without
 * saving the settings; it allocates nothing
 */
noreturn void fatal_out_of_memory(void)
{
    clear_input_line(opt_compact);
    if (!opt_compact)
        tty_putc('\n');
    tty_flush();
    fputs("#fatal error: out of memory\n", stderr);
    tty_puts("#settings NOT saved to file\n");
    tty_quit();
    exit(EXIT_FAILURE);
}

/*
 * malloc(), but fatal_out_of_memory() if it fails; never NULL, also for
 * 0 bytes
 */
void *xmalloc(size_t size)
{
    void *p = malloc(size);
    if (p == NULL && size == 0)
        p = malloc(1);
    if (p == NULL)
        fatal_out_of_memory();
    return p;
}

/* calloc(), like xmalloc() */
void *xcalloc(size_t count, size_t size)
{
    void *p = calloc(count, size);
    if (p == NULL && (count == 0 || size == 0))
        p = malloc(1);
    if (p == NULL)
        fatal_out_of_memory();
    return p;
}

/* realloc(), like xmalloc() */
void *xrealloc(void *p, size_t size)
{
    void *res = realloc(p, size != 0 ? size : 1);
    if (res == NULL)
        fatal_out_of_memory();
    return res;
}

/* strdup(), like xmalloc() */
char *xstrdup(const char *s)
{
    size_t size = strlen(s) + 1;
    return memcpy(xmalloc(size), s, size);
}

/* xstrdup(), or NULL for NULL */
char *xstrdup_or_null(const char *s)
{
    return s != NULL ? xstrdup(s) : NULL;
}

/*
 * non-braindamaged strncpy:
 * copy up to len chars from src to dst, then add a final \0
 * (i.e. dst[len] = '\0')
 */
char *my_strncpy(char *dst, const char *src, int len)
{
    int slen = strlen(src);
    if (slen < len)
        return strcpy(dst, src);
    memcpy(dst, src, len);
    dst[len] = '\0';
    return dst;
}

/*
 * Determine the printed length of a string. This can be less than the string
 * length since it might contain escape sequences, as esc_scan() tells them.
 */
int printstrlen(char *s)
{
    int l = 0;
    enum esc_state state = ESC_TEXT;
    const char *end = s + strlen(s);
    while (*s != '\0') {
        uint32_t cp;
        size_t n = utf8_cell_len(s, end - s);
        utf8_get(s, n, &cp);
        int w = utf8_cell_width(s, n);
        s += n;
        if (esc_scan(&state, cp))
            continue;
        if (cp == '\b') {
            if (l > 0)
                --l;
        } else if (cp == '\r') {
            l = (l / cols) * cols;
        } else {
            l += w;
        }
    }
    return l;
}

/*
 * fgets() for UTF-8 text files: invalid UTF-8 is replaced by U+FFFD,
 * truncating the line at a character boundary if it no longer fits
 */
char *utf8_fgets(char *buf, int size, FILE *f)
{
    if (fgets(buf, size, f) == NULL)
        return NULL;

    /* turn a CR LF line ending, as on Windows, into LF */
    size_t len = strlen(buf);
    if (len >= 2 && buf[len - 2] == '\r' && buf[len - 1] == '\n') {
        buf[len - 2] = '\n';
        buf[--len] = '\0';
    }
    char tmp[3 * len + 1];
    size_t n = utf8_sanitize(buf, len, tmp);
    if (n == len && memcmp(buf, tmp, len) == 0)
        return buf;             /* valid */
    if (n >= (size_t)size) {
        n = (size_t)size - 1;
        while (n > 0 && utf8_is_continuation(tmp[n]))
            --n;
    }
    memcpy(buf, tmp, n);
    buf[n] = '\0';
    return buf;
}

/*
 * return pointer to next non-blank char
 */
char *(skipspace)(const char *p)
{
    while (*p == ' ' || *p == '\t')
        ++p;
    return (char *)p;
}

/*
 * find the first valid (non-escaped)
 * char in a string
 */
char *(first_valid)(const char *p, char ch)
{
    if (*p != '\0' && *p != ch) {
        ++p;
        if (ch == ESC2 || ch == ESC) {
            while (*p != '\0' && *p != ch)
                ++p;
        } else {
            while (*p != '\0' && (*p != ch || p[-1] == ESC))
                ++p;
        }
    }
    return (char *)p;
}

/*
 * find the first regular (non-escaped, non in "" () or {} )
 * char in a string
 */
char *(first_regular)(const char *p, char c)
{
    bool quotes = false;
    int paren = 0, braces = 0;

    while (*p != '\0' && (*p != c || quotes || paren > 0 || braces > 0)) {
        bool escaped = false;
        if (*p == ESC) {
            while (*p == ESC)
                ++p;
            escaped = true;
        }
        if (*p == ESC2) {
            while (*p == ESC2)
                ++p;
            escaped = false;
        }
        if (*p == '\0')
            break;
        if (!escaped) {
            if (quotes) {
                if (*p == '\"')
                    quotes = false;
            } else if (*p == '\"') {
                quotes = true;
            } else if (*p == ')') {
                --paren;
            } else if (*p == '(') {
                ++paren;
            } else if (*p == '}') {
                --braces;
            } else if (*p == '{') {
                ++braces;
            }
        }
        ++p;
    }
    return (char *)p;
}

/*
 * the length of the escape \u{XXXX} or \N{name} at 's', after its
 * backslash, of at most 'len' bytes, setting its character in 'cp'; 0 if
 * there is none
 */
static int char_escape_len(const char *s, int len, uint32_t *cp)
{
    if (len < 4 || (s[0] != 'u' && s[0] != 'N') || s[1] != '{')
        return 0;
    const char *end = memchr(s + 2, '}', len - 2);
    if (end == NULL || end == s + 2)
        return 0;
    size_t n = end - (s + 2);
    if (s[0] == 'u') {
        for (size_t i = 0; i < n; ++i) {
            if (!isxdigit((unsigned char)s[2 + i]))
                return 0;
        }
    }
    uint32_t cps[CHARNAME_MAX];
    if (charname_lookup(namesfile, s + 2, n, cps) != 1)
        return 0;
    *cp = cps[0];
    return end + 1 - s;
}

/*
 * remove escapes (backslashes) from a string
 */
int memunescape(char *p, int lenp, bool raw)
{
    if (p == NULL || *p == '\0')
        return 0;

    char *start = p;
    char *s = p;
    enum { NORM, ESCSINGLE, ESCAPE } state = NORM;

    while (lenp != 0) {
        switch (state) {
        case NORM:
            if (*s != ESC) {
                *p++ = *s++;
                --lenp;
                break;
            }
            state = ESCSINGLE;
            ++s;
            if (--lenp == 0)
                break;
            /* fallthrough */
        case ESCSINGLE:
        case ESCAPE:
            if (*s == ESC) {
                state = ESCAPE;
                *p++ = *s++;
                --lenp;
            } else if (*s == ESC2) {
                state = NORM;
                *p++ = ESC;
                ++s;
                --lenp;
            } else {
                uint32_t cp;
                int n = state == ESCSINGLE ? char_escape_len(s, lenp, &cp) : 0;
                if (n > 0) {
                    /* a character by code point or name, never longer in
                     * UTF-8 than its escape */
                    p += utf8_put(cp, p);
                    s += n;
                    lenp -= n;
                } else if (state == ESCSINGLE && lenp >= 3
                           && is_odigit(s[0]) && is_odigit(s[1])
                           && is_odigit(s[2])) {
                    int c = (((s[0] - '0') << 6) | ((s[1] - '0') << 3)
                             | (s[2] - '0'));
                    /* \ooo is an ISO 8859-1 character, unless raw; either
                     * way, the output does not overtake the input */
                    if (raw)
                        *p++ = c;
                    else
                        p += utf8_put(c & 0xff, p);
                    s += 3;
                    lenp -= 3;
                } else {
                    *p++ = *s++;
                    --lenp;
                }
                state = NORM;
            }
            break;
        default:
            break;
        }
    }
    *p = '\0';
    return (int)(p - start);
}

/*
 * does 'c' separate the folders of a path: '/', and in Windows mode also
 * '\\', as in the paths that Explorer gives, such as of a .powwow file
 */
bool is_path_sep(char c)
{
    return c == '/' || (windows_mode && c == '\\');
}

/* does 'path' have a folder in it, such as dir/file? */
bool has_path_sep(const char *path)
{
    for (; *path != '\0'; ++path) {
        if (is_path_sep(*path))
            return true;
    }
    return false;
}

/*
 * the environment variable 'name' as messages write it, in 'buf' of 'size'
 * bytes: $NAME, or %NAME% in Windows mode, as cmd writes it
 */
const char *env_name(const char *name, char *buf, size_t size)
{
    snprintf(buf, size, windows_mode ? "%%%s%%" : "$%s", name);
    return buf;
}

/*
 * the path 'path' as on Windows: on Cygwin, a Cygwin path such as /tmp/x
 * converted in 'buf' of 'size' bytes; else 'path' itself
 */
const char *windows_path(const char *path, char *buf, size_t size)
{
#ifdef HAVE_CYGWIN_CONV_PATH
    if (path[0] == '/'
        && cygwin_conv_path(CCP_POSIX_TO_WIN_A | CCP_ABSOLUTE, path, buf,
                            size) == 0)
        return buf;
#endif
    return path;
}

/* is the program 'name' in one of the folders of PATH? */
bool in_path(const char *name)
{
    const char *path = getenv("PATH");
    if (path == NULL || *name == '\0')
        return false;
    for (;;) {
        size_t len = strcspn(path, ":");
        char file[BUFSIZE];
        if (snprintf(file, sizeof file, "%.*s/%s", len > 0 ? (int)len : 1,
                     len > 0 ? path : ".", name) < (int)sizeof file
            && access(file, X_OK) == 0)
            return true;
        if (path[len] == '\0')
            return false;
        path += len + 1;
    }
}

/*
 * the value of the environment variable 'name', or NULL; on Cygwin, which
 * makes TEMP, HOME and the like Cygwin paths, a path as on Windows
 */
static const char *windows_getenv(const char *name, char *buf, size_t size)
{
    const char *value = getenv(name);
    return value != NULL ? windows_path(value, buf, size) : NULL;
}

/*
 * the file name 'name': in Windows mode, with each %NAME% of an environment
 * variable replaced by its value, as cmd does, in 'buf' of 'size' bytes; a
 * % that names none, as in 100%, stays; 'name' itself if it has nothing to
 * replace or the result does not fit
 */
const char *file_name(const char *name, char *buf, size_t size)
{
    if (!windows_mode || strchr(name, '%') == NULL)
        return name;
    size_t n = 0;
    for (const char *p = name; *p != '\0';) {
        const char *end = *p == '%' ? strchr(p + 1, '%') : NULL;
        const char *value = NULL;
        char var[BUFSIZE], path[BUFSIZE];
        if (end != NULL && end > p + 1 && end - p - 1 < (int)sizeof(var)) {
            snprintf(var, sizeof(var), "%.*s", (int)(end - p - 1), p + 1);
            value = windows_getenv(var, path, sizeof(path));
        }
        if (value != NULL) {
            size_t len = strlen(value);
            if (n + len >= size)
                return name;
            memcpy(buf + n, value, len);
            n += len;
            p = end + 1;
        } else {
            if (n + 1 >= size)
                return name;
            buf[n++] = *p++;
        }
    }
    buf[n] = '\0';
    return buf;
}

/*
 * is 'name' a name that Windows allows for a file, checked in Windows mode
 * only: Cygwin gives a name that it does not allow another one, such as
 * c: the file c followed by U+F03A, a character of private use; if it is
 * not, print why
 */
bool file_name_allowed(const char *name)
{
    if (!windows_mode)
        return true;
    const char *p = name;
    /* \\?\ and \\.\, which Windows passes on as they are, and a drive */
    if (is_path_sep(p[0]) && is_path_sep(p[1]) && (p[2] == '?' || p[2] == '.')
        && is_path_sep(p[3]))
        p += 4;
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && is_path_sep(p[2]))
        p += 3;

    for (const char *s = p; *s != '\0'; ++s) {
        if ((unsigned char)*s < ' ') {
            wrap_printf("#invalid file name " LQUOTE "%s" RQUOTE ": Windows"
                        " does not allow control characters in it", name);
            return false;
        } else if (*s == ':') {
            wrap_printf("#invalid file name " LQUOTE "%s" RQUOTE ": Windows"
                        " allows " LQUOTE ":" RQUOTE " only after a drive"
                        " letter, as in " LQUOTE "C:\\" RQUOTE, name);
            return false;
        } else if (strchr("\"*<>?|", *s) != NULL) {
            wrap_printf("#invalid file name " LQUOTE "%s" RQUOTE ": Windows"
                        " does not allow " LQUOTE "%c" RQUOTE " in it",
                        name, *s);
            return false;
        }
    }

    /* each folder and the file: not ending in a dot or a space, but . and
     * .., nor the name of a device, also with an extension, as in nul.txt */
    static const char *const devices[] = { "CON", "PRN", "AUX", "NUL" };
    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && !is_path_sep(p[len]))
            ++len;
        bool dots = (len == 1 && p[0] == '.')
                    || (len == 2 && p[0] == '.' && p[1] == '.');
        if (len > 0 && !dots && (p[len - 1] == '.' || p[len - 1] == ' ')) {
            wrap_printf("#invalid file name " LQUOTE "%s" RQUOTE ": Windows"
                        " does not allow " LQUOTE "%.*s" RQUOTE ", which ends"
                        " in a dot or a space", name, (int)len, p);
            return false;
        }
        size_t base = strcspn(p, ".");
        if (base > len)
            base = len;
        bool device = false;
        for (size_t i = 0; i < sizeof devices / sizeof *devices; ++i) {
            if (base == 3 && strncasecmp(p, devices[i], 3) == 0)
                device = true;
        }
        if (base == 4 && (strncasecmp(p, "COM", 3) == 0
                          || strncasecmp(p, "LPT", 3) == 0)
            && p[3] >= '1' && p[3] <= '9')
            device = true;
        if (device) {
            wrap_printf("#invalid file name " LQUOTE "%s" RQUOTE ": "
                        LQUOTE "%.*s" RQUOTE " is a device on Windows",
                        name, (int)base, p);
            return false;
        }
        p += len;
        while (is_path_sep(*p))
            ++p;
    }
    return true;
}

/*
 * remove the spaces at the end of 's', such as after a word completed with
 * Tab; return 's'
 */
char *strip_end(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && s[len - 1] == ' ')
        s[--len] = '\0';
    return s;
}

/* replace each run of spaces and tabs in 's' with one space */
void squeeze_spaces(char *s)
{
    char *to = s;
    for (const char *from = s; *from != '\0'; ++from) {
        if (*from != ' ' && *from != '\t')
            *to++ = *from;
        else if (to == s || to[-1] != ' ')
            *to++ = ' ';
    }
    *to = '\0';
}

/* if set, \ooo escapes produce raw bytes (for #rawsend and #rawprint) */
bool raw_escapes = false;

void unescape(char *s)
{
    memunescape(s, strlen(s), raw_escapes);
}

void ptrunescape(ptr *p)
{
    if (p == NULL)
        return;
    p->len = memunescape(ptrdata(p), ptrlen(p), raw_escapes);
}

/* the attributes of the input line and of the messages, for #hilite: by
 * default bold, and italic bright blue */
#define INPUT_HILITE { .flags = ATTR_BOLD }
#define MESSAGE_HILITE {                                                \
        .flags = ATTR_ITALIC, .fg = { .kind = COLOR_NAMED, .value = 12 } \
    }
struct hilite input_hilite = { .user = INPUT_HILITE, .def = INPUT_HILITE };
struct hilite message_hilite = {
    .user = MESSAGE_HILITE, .def = MESSAGE_HILITE
};
char msgattrbeg[ATTR_SGR_MAX], msgattrend[ATTR_SGR_MAX];

/* the attribute of 'h' that shows */
const struct attr *hilite_attr(const struct hilite *h)
{
    return h->own ? &h->mud : &h->user;
}

/*
 * print a message of powwow, with the attribute of #hilite messages
 * around each of its lines; not in a signal handler, as it allocates
 */
static int vmessage(const char *format, va_list ap)
{
    va_list ap2;
    va_copy(ap2, ap);
    int len = vsnprintf(NULL, 0, format, ap);
    if (len < 0) {
        va_end(ap2);
        return len;
    }
    char *text = xmalloc(len + 1);
    vsnprintf(text, len + 1, format, ap2);
    va_end(ap2);

    /* before the lines of 'text' are cut apart */
    int from, col;
    input_cursor(&from, &col);
    int rows = tty_text_rows(text, col);
    if (msgattrbeg[0] == '\0') {
        tty_puts(text);
    } else {
        for (char *line = text; *line != '\0'; ) {
            char *nl = strchr(line, '\n');
            if (nl != NULL)
                *nl = '\0';
            if (*line != '\0')
                tty_printf("%s%s%s", msgattrbeg, line, msgattrend);
            if (nl == NULL)
                break;
            tty_putc('\n');
            line = nl + 1;
        }
    }
    input_moved_down(from, rows);
    free(text);
    return len;
}

/* print a message, redrawing the input line after it */
int message_printf(const char *format, ...)
{
    status(1);
    va_list ap;
    va_start(ap, format);
    int len = vmessage(format, ap);
    va_end(ap);
    return len;
}

/* print a message where the cursor is */
int tty_message(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int len = vmessage(format, ap);
    va_end(ap);
    return len;
}

/* the width of the 'len' bytes of 'text', without escape sequences */
static int text_width(const char *text, size_t len)
{
    int width = 0;
    size_t i = 0;
    while (i < len) {
        if (text[i] == ASCII_ESC && i + 1 < len && text[i + 1] == '[') {
            i += 2;
            while (i < len && !is_csi_final((unsigned char)text[i]))
                ++i;
            ++i;
            continue;
        }
        size_t start = i;
        while (i < len && text[i] != ASCII_ESC)
            ++i;
        width += utf8_width(text + start, i - start);
        if (i == start)
            ++i;                /* a lone escape */
    }
    return width;
}

/*
 * the columns that powwow wraps its own text to: those of the terminal,
 * but no more than on one of WRAP_COLUMNS
 */
int wrap_width(void)
{
    return cols_1 < WRAP_COLUMNS - 1 ? cols_1 : WRAP_COLUMNS - 1;
}

/*
 * 'text' wrapped to wrap_width() before the words that do not fit, which
 * go on a new line after 'cont'
 */
/* the length of the word at 'word', up to a space or the end of the line,
 * but with the spaces in quotes, such as those of a file name in
 * LQUOTE and RQUOTE, which are not broken */
static size_t word_length(const char *word)
{
    const size_t lquote = sizeof LQUOTE - 1, rquote = sizeof RQUOTE - 1;
    bool quoted = false;
    const char *p = word;
    while (*p != '\0' && *p != '\n' && (quoted || *p != ' ')) {
        if (strncmp(p, LQUOTE, lquote) == 0) {
            quoted = true;
            p += lquote;
        } else if (strncmp(p, RQUOTE, rquote) == 0) {
            quoted = false;
            p += rquote;
        } else {
            ++p;
        }
    }
    return (size_t)(p - word);
}

static char *wrap_text(const char *text, const char *cont)
{
    int max = wrap_width();
    size_t cont_len = strlen(cont);
    size_t size = strlen(text) + 1 + (strlen(text) / 2 + 1) * (cont_len + 1);
    char *out = xmalloc(size);
    size_t n = 0;
    int col = 0, line_start = 0;
    for (const char *p = text; *p != '\0'; ) {
        if (*p == '\n') {
            out[n++] = *p++;
            col = 0;
            line_start = 0;
            continue;
        }
        /* the spaces before a word, then the word */
        size_t spaces = strspn(p, " ");
        const char *word = p + spaces;
        size_t len = word_length(word);
        int width = text_width(word, len);
        if (len > 0 && col > line_start
            && col + (int)spaces + width > max) {
            out[n++] = '\n';
            memcpy(out + n, cont, cont_len);
            n += cont_len;
            line_start = text_width(cont, cont_len);
            col = line_start;
        } else {
            memcpy(out + n, p, spaces);
            n += spaces;
            col += (int)spaces;
        }
        memcpy(out + n, word, len);
        n += len;
        col += width;
        p = word + len;
    }
    out[n] = '\0';
    return out;
}

static int vmessage_wrap(const char *cont, const char *format, va_list ap)
{
    va_list ap2;
    va_copy(ap2, ap);
    int len = vsnprintf(NULL, 0, format, ap);
    if (len < 0) {
        va_end(ap2);
        return len;
    }
    char *text = xmalloc(len + 1);
    vsnprintf(text, len + 1, format, ap2);
    va_end(ap2);
    char *out = wrap_text(text, cont);
    free(text);
    len = tty_message("%s\n", out);
    free(out);
    return len;
}

int message_wrap(const char *cont, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int len = vmessage_wrap(cont, format, ap);
    va_end(ap);
    return len;
}

int wrap_printf(const char *format, ...)
{
    status(1);
    va_list ap;
    va_start(ap, format);
    int len = vmessage_wrap(WRAP_CONT, format, ap);
    va_end(ap);
    return len;
}

/*
 * add escapes (backslashes) to src
 */
ptr *ptrmescape(ptr *dst, const char *src, int srclen, bool append)
{
    if (src == NULL || srclen <= 0) {
        if (!append)
            ptrzero(dst);
        return dst;
    }

    int len = dst != NULL && append ? ptrlen(dst) : 0;

    dst = ptrsetlen(dst, len + srclen * 4); /* worst case */
    if (mem_error())
        return dst;

    dst->len = len;
    char *p = ptrdata(dst) + len;

    while (srclen != 0) {
        enum { NORM, ESCAPE } state = NORM;
        if (*src == ESC) {
            while (srclen != 0 && *src == ESC) {
                ++dst->len;
                *p++ = *src++;
                --srclen;
            }

            if (srclen == 0 || *src == ESC2) {
                ++dst->len;
                *p++ = ESC2;
            } else {
                state = ESCAPE;
            }
        }
        if (srclen == 0)
            break;

        /* write control characters as \ooo, but non-ASCII UTF-8 as
         * is: \ooo reads back as an ISO 8859-1 character */
        if ((byte)*src < ' ' || *src == ASCII_DEL) {
            sprintf(p, "\\%03hho", *src++);
            int n = strlen(p);
            dst->len += n;
            p += n;
            --srclen;
        } else {
            if (state == ESCAPE || strchr(SPECIAL_CHARS, *src) != NULL) {
                ++dst->len;
                *p++ = ESC;
            }

            ++dst->len;
            *p++ = *src++;
            --srclen;
        }
    }
    *p = '\0';
    return dst;
}

ptr *ptrescape(ptr *dst, ptr *src, bool append)
{
    if (src == NULL) {
        if (!append)
            ptrzero(dst);
        return dst;
    }
    return ptrmescape(dst, ptrdata(src), ptrlen(src), append);
}

/*
 * add escapes to protect special characters from being escaped.
 */
void escape_specials(char *dst, const char *src)
{
    while (*src != '\0') {
        enum { NORM, ESCAPE } state = NORM;
        if (*src == ESC) {
            while (*src == ESC)
                *dst++ = *src++;

            if (*src == '\0' || *src == ESC2)
                *dst++ = ESC2;
            else
                state = ESCAPE;
        }
        if (*src == '\0')
            break;

        if (*src < ' ' || *src > '~') {
            sprintf(dst, "\\%03hho", *src++);
            dst += strlen(dst);
        } else {
            if (state == ESCAPE || strchr(SPECIAL_CHARS, *src) != NULL)
                *dst++ = ESC;

            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

/*
 * match mark containing & and $ and return true if matched, false if not
 * if true, start and end contain the match bounds
 * if false, start and end are undefined on return
 */
static bool match_mark_or_subst(basenode *bp, const char *src)
{
    char *pat = bp->pattern;
    int mbeg = bp->mbeg;

    /* shortcut for #marks without wildcards */
    if (!bp->wild) {
        if (mbeg != 0 && strncmp(src, pat, strlen(pat)) != 0)
            return false;
        const char *found = strstr(src, pat);
        if (found != NULL) {
            bp->start = found;
            bp->end = found + strlen(pat);
            return true;
        }
        return false;
    }

    bp->start = NULL;

    if (ISMARKWILDCARD(*pat))
        mbeg = -mbeg - 1;  /* pattern starts with '&' or '$' */

    static char mpat[BUFSIZE];
    const char *nsrc = NULL, *prm = NULL, *endprm = NULL;
    bool mword = false;
    while (pat != NULL && *pat != '\0') {
        char c = *pat;
        if (ISMARKWILDCARD(c)) {
            /* & matches a string */
            /* $ matches a single word */
            prm = src;
            if (c == '$')
                mword = true;
            else if (bp->start == NULL)
                bp->start = src;
            ++pat;
        }

        char *npat = first_valid(pat, '&');
        char *npat2 = first_valid(pat, '$');
        if (npat2 < npat)
            npat = npat2;
        if (*npat == '\0')
            npat = NULL;

        if (npat != NULL) {
            my_strncpy(mpat, pat, npat - pat);
            /* mpat[npat - pat] = 0; */
        } else {
            strcpy(mpat, pat);
        }

        if (*mpat != '\0') {
            nsrc = strstr(src, mpat);
            if (nsrc == NULL)
                return false;
            if (mbeg > 0) {
                if (nsrc != src)
                    return false;
                mbeg = 0;  /* reset mbeg to stop further start match */
            }
            endprm = nsrc;
            if (bp->start == NULL) {
                if (prm != NULL)
                    bp->start = src;
                else
                    bp->start = nsrc;
            }
            bp->end = nsrc + strlen(mpat);
        } else if (prm != NULL) {           /* end of pattern space */
            endprm = prm + strlen(prm);
            bp->end = endprm;
        } else {
            bp->end = src;
        }

        /* post-processing of param */
        if (mword) {
            if (prm == NULL)
                return false;
            if (mbeg == -1) {
                int p;
                if (*pat == '\0') {
                    /* the pattern is "$", take first word */
                    p = -1;
                } else {
                    /* unanchored '$' start, take last word */
                    const char *tmp = memrchrs(prm, endprm - prm - 1,
                                               DELIM, DELIM_LEN);
                    if (tmp != NULL)
                        p = tmp - prm;
                    else
                        p = -1;
                }
                prm += p + 1;
                bp->start = prm;
            } else if (*pat == '\0') {
                /* '$' at end of pattern, take first word */
                const char *tmp = memchrs(prm, strlen(prm), DELIM, DELIM_LEN);
                if (tmp != NULL) {
                    endprm = tmp;
                    bp->end = tmp;
                }
                if (bp->start == NULL)
                    bp->start = prm;
            } else {
                /* match only if param is single-worded */
                if (memchrs(prm, endprm - prm, DELIM, DELIM_LEN) != NULL)
                    return false;
            }
        }
        if (prm != NULL) {
            /* reset match flags */
            mbeg = 0;
            mword = false;
        }
        if (nsrc != NULL)
            src = nsrc + strlen(mpat);
        pat = npat;
    }
    return true;
}

/* is the position 'p' of the line at 'line' inside an escape sequence? */
static bool in_escape(const char *line, const char *p)
{
    enum esc_state state = ESC_TEXT;
    for (const char *s = line; s < p; ++s)
        esc_scan(&state, (unsigned char)*s);
    return state != ESC_TEXT;
}

/*
 * match the #mark or #substitute 'bp' at or after 'src' in the line at
 * 'line', but not where it starts or ends inside an escape sequence,
 * such as in the address of a hyperlink, which the attributes of a mark
 * or the text of a substitution would break
 */
static bool match_outside_escapes(basenode *bp, const char *line,
                                  const char *src)
{
    if (!match_mark_or_subst(bp, src))
        return false;
    while (bp->start != NULL
           && (in_escape(line, bp->start) || in_escape(line, bp->end))) {
        if (bp->mbeg || *bp->start == '\0'
            || !match_mark_or_subst(bp, bp->start + 1))
            return false;
    }
    return true;
}

/*
 * Graphic rendition (colors etc.) of the text from the MUD:
 * sgr_stream is in effect after the last text printed for good, and
 * sgr_prompt where the current prompt starts.  Drawing a prompt, which
 * may be erased and redrawn later, may change the terminal's rendition;
 * then sgr_dirty is set, and the rendition is restored before printing
 * more text.
 */
static struct sgr_state sgr_stream, sgr_prompt;
static bool sgr_dirty;

/*
 * the text of a line that marks match: that shown, without the escape
 * sequences that change the colors or make a hyperlink, so that a mark
 * matches across them; each of the others, which move the cursor or the
 * like, is one ESC, which no pattern has, so that none matches across it
 * other than with '&', as with \r or \b
 */
struct mark_text {
    char *text;
    int len;
    int *start;                 /* where each byte of it starts in the */
    int *end;                   /* line, and ends, for an ESC after the
                                 * whole sequence */
};

/* the text of the 'len' bytes of the line at 'line' that marks match */
static const struct mark_text *strip_escapes(const char *line, int len)
{
    static struct mark_text mt;
    static int size = 0;
    if (len + 1 > size) {
        size = len + 1;
        mt.text = xrealloc(mt.text, size);
        mt.start = xrealloc(mt.start, size * sizeof(*mt.start));
        mt.end = xrealloc(mt.end, size * sizeof(*mt.end));
    }

    enum esc_state state = ESC_TEXT;
    int n = 0;
    int seq = 0;                /* where the escape sequence started */
    bool string = false;        /* and whether it is a control string */
    for (int i = 0; i < len; ++i) {
        enum esc_state was = state;
        if (!esc_scan(&state, (unsigned char)line[i])) {
            mt.text[n] = line[i];
            mt.start[n] = i;
            mt.end[n++] = i + 1;
            continue;
        }
        if (was == ESC_TEXT) {
            seq = i;
            string = false;
        }
        if (state == ESC_STRING)
            string = true;
        if (state == ESC_TEXT && !string
            && !(was == ESC_CSI && line[i] == 'm')) {
            mt.text[n] = '\033';
            mt.start[n] = seq;
            mt.end[n++] = i + 1;
        }
    }
    mt.text[n] = '\0';
    mt.start[n] = len;
    mt.len = n;
    return &mt;
}

/*
 * add the 'len' bytes of the line at 'line', the text of a mark that
 * starts with 'begin', to dst; after each SGR sequence of the MUD in it,
 * such as "ESC [ 0 ; 34 m", which may undo the mark's attributes, 'begin'
 * again, so that they hold to the end of the mark
 */
static ptr *ptrmcat_mark(ptr *dst, const char *line, int len,
                         const char *begin)
{
    enum esc_state state = ESC_TEXT;
    int from = 0;
    for (int i = 0; i < len; ++i) {
        enum esc_state was = state;
        esc_scan(&state, (unsigned char)line[i]);
        if (was != ESC_CSI || state != ESC_TEXT || line[i] != 'm')
            continue;
        dst = ptrmcat(dst, line + from, i + 1 - from);
        if (mem_error())
            return dst;
        dst = ptrmcat(dst, begin, strlen(begin));
        if (mem_error())
            return dst;
        from = i + 1;
    }
    return ptrmcat(dst, line + from, len - from);
}

/*
 * add marks to line. write in dst.  Marks match the text shown, so that
 * one matches across a change of colors, which stays in the mark.  The end of a mark resets the rendition, so after it
 * comes that of the text from the MUD there, from 'base', the rendition
 * where the line starts
 */
static ptr *ptrmaddmarks(ptr *dst, const char *line, int len,
                         const struct sgr_state *base)
{
    ptrzero(dst);

    if (line == NULL || len <= 0)
        return dst;

    const struct mark_text *mt = strip_escapes(line, len);
    const char *text = mt->text;

    for (marknode *mp = markers; mp != NULL; mp = mp->next)
        mp->b.start = NULL;

    /* where the matching is in the text, and the copying in the line */
    const char *cur = text;
    const char *textend = text + mt->len;
    int done = 0;
    bool start = true;
    marknode *mfirst;
    do {
        mfirst = NULL;
        for (marknode *mp = markers; mp != NULL; mp = mp->next) {
            bool matched;
            if (mp->b.start != NULL && mp->b.start >= cur) {
                matched = true;
            } else {
                matched = ((!mp->b.mbeg || start)
                           && match_mark_or_subst(&mp->b, cur));
                if (!matched)
                    mp->b.start = textend;
            }
            if (matched && mp->b.start < textend
                && (mfirst == NULL || mp->b.start < mfirst->b.start))
                mfirst = mp;
        }

        if (mfirst != NULL) {
            start = false;
            char begin[ATTR_SGR_MAX], end[ATTR_SGR_MAX];
            attr_string(&mfirst->attr, begin, end);

            /* in the line, the mark starts at its first character and
             * ends after its last, with the escape sequences between */
            assert(mfirst->b.start != NULL);
            int first = mt->start[mfirst->b.start - text];
            int last = (mfirst->b.end > mfirst->b.start
                        ? mt->end[mfirst->b.end - 1 - text]
                        : first);
            cur = mfirst->b.end;

            dst = ptrmcat(dst, line + done, first - done);
            if (mem_error())
                break;
            dst = ptrmcat(dst, begin, strlen(begin));
            if (mem_error())
                break;
            dst = ptrmcat_mark(dst, line + first, last - first, begin);
            if (mem_error())
                break;
            done = last;

            dst = ptrmcat(dst, end, strlen(end));
            if (mem_error())
                break;
            if (end[0] != '\0') {
                struct sgr_state st = *base;
                sgr_apply(&st, line, done);
                dst = ptrmcat(dst, st.seq, st.len);
                if (mem_error())
                    break;
            }
        }
    } while (mfirst != NULL);

    if (!mem_error())
        dst = ptrmcat(dst, line + done, len - done);

    return dst;
}

/*
 * add substitutions to line. write in dst.
 */
static ptr *ptrmaddsubst(ptr *dst, const char *line, int len)
{
    ptrzero(dst);

    if (line == NULL || len <= 0)
        return dst;

    for (substnode *sp = substitutions; sp != NULL; sp = sp->next)
        sp->b.start = NULL;

    const char *const linestart = line;
    const char *lineend = line + len;
    bool start = true;

    for (;;) {
        substnode *sfirst = NULL;
        for (substnode *sp = substitutions; sp != NULL; sp = sp->next) {
            bool matched = sp->b.start != NULL && sp->b.start >= line;
            if (!matched) {
                matched = ((!sp->b.mbeg || start)
                           && match_outside_escapes(&sp->b, linestart,
                                                    line));
                if (!matched)
                    sp->b.start = lineend;
            }
            /* an empty match would never advance through the line */
            if (matched && sp->b.start < lineend && sp->b.end > sp->b.start
                && (sfirst == NULL || sp->b.start < sfirst->b.start))
                sfirst = sp;
        }

        if (sfirst == NULL)
            break;
        start = false;

        assert(sfirst->b.start != NULL);
        int matchlen = sfirst->b.start - line;
        dst = ptrmcat(dst, line, matchlen);
        if (mem_error())
            break;
        line += matchlen;
        len -= matchlen;

        dst = ptrmcat(dst, sfirst->replacement, strlen(sfirst->replacement));
        if (mem_error())
            break;
        matchlen = sfirst->b.end - sfirst->b.start;
        line += matchlen;
        len -= matchlen;
    }

    if (!mem_error())
        dst = ptrmcat(dst, line, len);

    return dst;
}

/*
 * add substitutions and markers to line, where the rendition of the
 * text from the MUD is 'base'. write in dst.
 */
static ptr *subst_and_marks(ptr *dst, const char *line, int len,
                            const struct sgr_state *base)
{
    if (substitutions == NULL)
        return ptrmaddmarks(dst, line, len, base);
    if (markers == NULL)
        return ptrmaddsubst(dst, line, len);

    static ptr *ptrbuf = NULL;
    ptrbuf = ptrmaddsubst(ptrbuf, line, len);
    if (mem_error() || ptrbuf == NULL) {
        ptrzero(dst);
        return dst;
    }
    return ptrmaddmarks(dst, ptrdata(ptrbuf), ptrlen(ptrbuf), base);
}

/* the same, for a line printed after the text from the MUD so far */
ptr *ptrmaddsubst_and_marks(ptr *dst, const char *line, int len)
{
    return subst_and_marks(dst, line, len, &sgr_stream);
}

/*
 * write a substitution in dst as the argument of #substitute that defines it
 */
ptr *ptrsubstdef(ptr *dst, bool mbeg, char *pattern, char *replacement)
{
    if (mbeg)
        dst = ptrmcpy(dst, "^", 1);
    else if (*pattern == '^') /* so it does not read back as an anchor */
        dst = ptrmcpy(dst, "\\", 1);
    else
        ptrzero(dst);
    if (mem_error())
        return dst;

    dst = ptrmescape(dst, pattern, strlen(pattern), true);
    if (mem_error())
        return dst;
    dst = ptrmcat(dst, "=", 1);
    if (mem_error())
        return dst;
    return ptrmescape(dst, replacement, strlen(replacement), true);
}

/* the same, for the prompt */
ptr *ptraddsubst_and_marks(ptr *dst, ptr *line)
{
    if (line != NULL)
        return subst_and_marks(dst, ptrdata(line), ptrlen(line),
                               &sgr_prompt);
    ptrzero(dst);
    return dst;
}

/*
 * end a line from the MUD that has escape sequences and is wider than
 * the screen: reset the rendition, and blank the rest of the row, which
 * the terminal may have filled with the background of the text when it
 * wrapped or scrolled
 */
static void sgr_reset_to_eol(void)
{
    tty_printf("%s%s", tty_modenorm, tty_clreoln);
    sgr_dirty = true;
}

/*
 * write string to tty, word wrapping to next line if needed.
 * don't print a final \n; return the number of rows the cursor moved down
 */
static int wrap_print(char *s)
{
    /* a row of 's' is never longer than all of it */
    char *buf = xmalloc(strlen(s) + 1);
    const char *end = s + strlen(s);

    /* l = left, m = current offset */
    int l = printstrlen(s);
    bool reset = l > cols_1 && l < (int)strlen(s);
    bool follow = true;
    int rows = 0;

    while (l >= cols_1 - col0 && *s != '\0') {
        char *p = buf;
        int m = 0;
        enum esc_state state = ESC_TEXT;
        /* ls = last space in *s, lp = last space in *p */
        char *ls = NULL;
        char *lp = NULL;

        /* this scans over the remaining part of the line adding stuff to
         * print to the buffer and tallying the length of displayed
         * characters */
        while (m < cols_1 - col0 && *s != '\0' && *s != '\n') {
            uint32_t cp;
            size_t n = utf8_cell_len(s, end - s);
            utf8_get(s, n, &cp);
            enum esc_state next = state;
            bool in_esc = esc_scan(&next, cp);
            int w = in_esc ? 0 : utf8_cell_width(s, n);
            /* a wide character that does not fit goes on the next line */
            if (m > 0 && !tty_cell_fits(col0 + m, s, n, w))
                break;
            state = next;
            memcpy(p, s, n);
            p += n;
            s += n;
            if (in_esc)
                continue;
            if (cp == ' ') {
                ls = s;
                lp = p;
            } else if (cp == '\b') {
                if (m > 0) {
                    --m;
                    ++l;
                }
                continue;
            } else if (cp == '\r') {
                ls = NULL;
                lp = NULL;
                m = 0;
                continue;
            }
            m += w;
            l -= w;
        }

        /* Adjust offsets and stuff to last space */
        if (ls != NULL && ls != s) {
            /* move s back to the last space */
            s = ls;
            /* null term buf[] at last space */
            lp[0] = '\0';
        }

        follow = *s != '\0';

        *p = '\0';
        tty_printf("%s%s", buf, follow ? "\n" : "");
        rows += tty_text_rows(buf, col0);
        if (follow) {
            ++rows;
            col0 = 0;
        }
    }

    if (follow) {
        tty_puts(s);
        rows += tty_text_rows(s, col0);
    }
    if (reset)
        sgr_reset_to_eol();
    free(buf);
    return rows;
}

/* restore the rendition of the text from the MUD, if needed */
void sgr_output_sync(void)
{
    if (!sgr_dirty)
        return;
    tty_puts(tty_modenorm);
    tty_puts(sgr_stream.seq);
    sgr_dirty = false;
}

/* text from the MUD was printed */
void sgr_output(const char *s, size_t len)
{
    sgr_apply(&sgr_stream, s, len);
}

/* a prompt starts at the current position of the text from the MUD */
void sgr_prompt_start(void)
{
    sgr_prompt = sgr_stream;
}

/* the rendition where the prompt starts */
const char *sgr_prompt_base(void)
{
    return sgr_prompt.seq;
}

/* the prompt is about to be drawn: restore the rendition at its start */
void sgr_prompt_draw(void)
{
    tty_puts(tty_modenorm);
    tty_puts(sgr_prompt.seq);
    sgr_dirty = true;
}

/* the prompt stays on screen: the text from the MUD continues after it */
void sgr_prompt_commit(const char *text, size_t len)
{
    sgr_stream = sgr_prompt;
    sgr_apply(&sgr_stream, text, len);
    sgr_dirty = true;
}

/*
 * add substitutions and marks to line and print.
 * if newline, also print a final \n
 */
void smart_print(const char *line, bool newline)
{
    static ptr *ptrbuf = NULL;
    int rows = 0, from, col;
    input_cursor(&from, &col);

    do {
        if (ptrbuf == NULL) {
            ptrbuf = ptrnew(PARAMLEN);
            if (mem_error())
                break;
        }
        ptrbuf = ptrmaddsubst_and_marks(ptrbuf, line, strlen(line));
        if (mem_error() || ptrbuf == NULL)
            break;

        char *buf = ptrdata(ptrbuf);

        sgr_output_sync();
        sgr_output(buf, ptrlen(ptrbuf));
        if (opt_wrap) {
            rows = wrap_print(buf);
        } else {
            tty_puts(buf);
            rows = tty_text_rows(buf, col);
            int l = printstrlen(buf);
            if (l > cols_1 && l < ptrlen(ptrbuf))
                sgr_reset_to_eol();
        }
    } while (false);

    if (mem_error()) {
        print_error(error);
    } else if (newline) {
        col0 = 0;
        tty_putc('\n');
        ++rows;
    }
    input_moved_down(from, rows);
}

/*
 * copy first word of src into dst, and return pointer to second word of src;
 * words end at a space or CMDSEP, not at the #delim characters, as command
 * arguments such as host names and file names may contain those
 */
char *split_first_word(char *dst, int dstlen, char *src)
{
    static const char seps[] = { ' ', CMDSEP };

    src = skipspace(src);
    if (*src == '\0') {
        *dst = '\0';
        return src;
    }
    int len = strlen(src);

    char *tmp = memchrs(src, len, seps, sizeof(seps));
    if (tmp != NULL) {
        if (dstlen > tmp - src + 1)
            dstlen = tmp - src + 1;
        my_strncpy(dst, src, dstlen - 1);
    } else {
        my_strncpy(dst, src, dstlen - 1);
        tmp = src + len;
    }
    if (*tmp != '\0' && *tmp != CMDSEP)
        ++tmp;
    return tmp;
}

static void sig_pipe_handler(int signum)
{
    tty_printf("%s\n#broken pipe\n", edattrend);
}

/* a pipe that the signal handlers write to, to wake up select() */
static int sig_wake_fds[2] = { -1, -1 };

static void sig_wake(void)
{
    int err = errno;
    /* if the pipe is full, select() has something to read already */
    while (write(sig_wake_fds[1], "", 1) < 0 && errno == EINTR)
        ;
    errno = err;
}

/* the end of the pipe that becomes readable when a signal arrives */
int sig_wake_fd(void)
{
    return sig_wake_fds[0];
}

/* empty the pipe that wakes up select() */
void sig_wake_clear(void)
{
    char buf[64];
    while (read(sig_wake_fds[0], buf, sizeof buf) > 0)
        ;
}

static void sig_winch_handler(int signum)
{
    sig_winch_got = 1;
    sig_pending = 1;
    sig_wake();
}

static void sig_chld_handler(int signum)
{
    sig_chld_got = 1;
    sig_pending = 1;
    sig_wake();
}

static void sig_hup_handler(int signum)
{
    sig_hup_got = 1;
    sig_pending = 1;
    sig_wake();
}

static noreturn void sig_term_handler(int signum)
{
    tty_printf("%s\n#termination signal\n", edattrend);
    exit_powwow();
}

static void sig_intr_handler(int signum)
{
    if (confirm) {
        tty_printf("%s\n#interrupted%s\n", edattrend, tty_clreoln);
        exit_powwow();
    }

    status(1);
    message_wrap(WRAP_CONT, "%s\n#interrupted; press %s again to quit%s",
                 edattrend, tty_intr_key(), tty_clreoln);
    tty_flush(); /* in case we are not in mainlupe */
    confirm = true;
    error = USER_BREAK;

    sig_oneshot(SIGINT, sig_intr_handler);
}

/*
 * suspend ourselves
 */
void suspend_powwow(int signum)
{
    if (can_suspend) {
        sig_permanent(SIGTSTP, SIG_DFL);
        sig_permanent(SIGTERM, SIG_IGN);
        sig_permanent(SIGINT, SIG_IGN);
        tty_puts(edattrend);
        tty_quit();

        if (kill(0, SIGTSTP) < 0) {
            errmsg("cannot suspend powwow");
            return;
        }

        signal_start();
        tty_start();
        /* the input line at the bottom again, after what the shell wrote,
         * rather than where it was, as after #! */
        col0 = 0;
        line0 = lines - 1;
        tty_gotoxy(col0, line0);
        tty_puts(tty_clreoln);
        tty_sig_winch_bottomhalf();  /* in case size changed meanwhile */
    } else {
        tty_printf("%s\n#cannot suspend: powwow was not started by a shell"
                   " with job control\n", edattrend);
    }
    status(1);
}

/*
 * set a signal handler permanently (like BSD signal())
 */
function_signal sig_permanent(int signum, function_signal sighandler)
{
    struct sigaction act;
    if (sigaction(signum, NULL, &act) != 0)
        return SIG_ERR;
    function_signal oldhandler = act.sa_handler;
    act.sa_handler = sighandler;
#ifdef SA_RESTART
    act.sa_flags = SA_RESTART;
#else
    act.sa_flags = 0;
#endif
    if (sigaction(signum, &act, NULL) != 0)
        return SIG_ERR;
    return oldhandler;
}

/*
 * One-shot only signal. Hope it will work as intended.
 */
#ifdef SA_ONESHOT
function_signal sig_oneshot(int signum, function_signal sighandler)
{
    struct sigaction act;
    if (sigaction(signum, NULL, &act) != 0)
        return SIG_ERR;
    function_signal oldhandler = act.sa_handler;
    act.sa_handler = sighandler;
    act.sa_flags = SA_ONESHOT;
    if (sigaction(signum, &act, NULL) != 0)
        return SIG_ERR;
    return oldhandler;
}
#endif

/*
 * set up our signal handlers
 */
void signal_start(void)
{
    if (sig_wake_fds[0] < 0) {
        if (pipe(sig_wake_fds) < 0)
            syserr("cannot create a pipe for signals");
        for (int i = 0; i < 2; ++i) {
            fcntl(sig_wake_fds[i], F_SETFL, O_NONBLOCK);
            fcntl(sig_wake_fds[i], F_SETFD, FD_CLOEXEC);
        }
    }
    /* only a shell with job control can resume us: it puts us in a
     * process group of our own, apart from the session leader's one */
    if (sig_permanent(SIGTSTP, SIG_IGN) == SIG_DFL
        && getpgrp() != getsid(0)) {
        sig_permanent(SIGTSTP, suspend_powwow);
        can_suspend = true;
    }
    /* unless ignored, as by nohup, quit as usual when the terminal hangs
     * up, such as when its window is closed, and save the definition
     * file */
    if (sig_permanent(SIGHUP, SIG_IGN) != SIG_IGN)
        sig_permanent(SIGHUP, sig_hup_handler);
    sig_permanent(SIGCHLD,  sig_chld_handler);
    sig_permanent(SIGQUIT,  sig_intr_handler);
    sig_permanent(SIGTERM,  sig_term_handler);
    sig_permanent(SIGPIPE,  sig_pipe_handler);
    sig_permanent(SIGWINCH, sig_winch_handler);
    /*
     * this must not be permanent, as we want
     * to be able to interrupt system calls
     */
    sig_oneshot(SIGINT, sig_intr_handler);
}

/* handle the signals that arrived; clear each flag before handling it,
 * so that a signal arriving meanwhile is handled next time */
void sig_bottomhalf(void)
{
    sig_pending = 0;
    if (sig_hup_got != 0) {
        tty_hangup();
        exit_powwow();
    }
    if (sig_chld_got != 0) {
        sig_chld_got = 0;
        sig_chld_bottomhalf();
    }
    if (sig_winch_got != 0) {
        sig_winch_got = 0;
        tty_sig_winch_bottomhalf();
    }
}

/* start a message on a line of its own */
static void start_message(void)
{
    clear_input_line(opt_compact);
    if (!opt_compact) {
        tty_putc('\n');
        status(1);
    }
}

/*
 * print "#message: reason", where the message is printf()-formatted and
 * the reason comes from errno
 */
void errmsg(const char *format, ...)
{
    int err = errno;
    char msg[BUFSIZE];
    va_list ap;
    va_start(ap, format);
    vsnprintf(msg, sizeof(msg), format, ap);
    va_end(ap);

    start_message();
    if (err == 0)
        message_wrap(WRAP_CONT, "#%s", msg);
    else if (err == EINTR)
        message_wrap(WRAP_CONT, "#%s: interrupted", msg);
    else
        message_wrap(WRAP_CONT, "#%s: %s", msg, strerror(err));
    tty_flush();
}

/*
 * print "#fatal error: message: reason", with the reason from errno, and
 * terminate
 */
void syserr(const char *msg)
{
    int err = errno;
    if (msg != NULL && *msg != '\0') {
        clear_input_line(opt_compact);
        if (!opt_compact)
            tty_putc('\n');
        tty_flush();

        if (err == 0)
            fprintf(stderr, "#fatal error: %s\n", msg);
        else
            fprintf(stderr, "#fatal error: %s: %s\n", msg, strerror(err));
    }

    message_wrap(WRAP_CONT, "#settings NOT saved to file");

    tty_quit();
    exit(1);
}

/*
 * in a child process, report that exec could not run 'what', and end the
 * child with the status that shells use for a command they cannot run,
 * without what exit() and syserr() do for powwow itself, such as
 * resetting the terminal
 */
void exec_failed(const char *what)
{
    fprintf(stderr, "#cannot run %s: %s\n", what, strerror(errno));
    _exit(127);
}

static void load_missing_stuff(int n)
{
    if (n < 1) {
        tty_add_walk_binds();
        tty_message("#default keypad settings loaded\n");
    }
    if (n < 2) {
        tty_add_initial_binds();
        tty_message("#default editing keys settings loaded\n");
    }
    if (n < 5) {
        static const char *const str[] = {
            "compact", "debug", "echo", "info", "keyecho", "speedwalk", "wrap",
            NULL
        };
        for (int i = 0; str[i] != NULL; ++i) {
            char buf[BUFSIZE];
            sprintf(buf, "#%s={#if ($(1)==\"on\") #option +%s; #else"
                    " #if ($(1)==\"off\") #option -%s; #else #option %s}",
                    str[i], str[i], str[i], str[i]);
            parse_alias(buf);
        }
        message_wrap(WRAP_CONT, "#compatibility aliases loaded: #compact, "
                     "#debug, #echo, #info, #keyecho, #speedwalk, #wrap");
    }
    if (n < 6) {
        char buf[BUFSIZE];
        sprintf(buf, "#lines=#setvar lines=$0");
        parse_alias(buf);
        sprintf(buf, "#settimer=#setvar timer=$0");
        parse_alias(buf);
        limit_mem = DEFAULT_LIMIT_MEM;
        message_wrap(WRAP_CONT,
                     "#compatibility aliases loaded: #lines, #settimer");
        message_wrap(WRAP_CONT, "#max text/strings length set to 1048576 "
                     "bytes; use \"#setvar mem\" to change it");
    }
    if (n < READLINE_KEYS_SAVEFILEVER)
        tty_add_new_binds(n);
}

/*
 * an #init that identifies as an editing client first, as written before
 * #option identify: #identify, {#identify} or {#identify;...}, with
 * spaces around #identify allowed; that option, and #init the rest
 */
static void convert_identify_init(void)
{
    static const char identify[] = "#identify";
    const char *p = skipspace(initstr);
    bool braces = *p == '{';
    if (braces)
        p = skipspace(p + 1);
    if (strncmp(p, identify, sizeof identify - 1) != 0)
        return;
    p = skipspace(p + sizeof identify - 1);

    /* the commands after it, up to the closing brace */
    const char *end = initstr + strlen(initstr);
    while (end > p && isspace((unsigned char)end[-1]))
        --end;
    if (braces) {
        if (end == p || end[-1] != '}')
            return;
        --end;
        if (*p == ';')
            p = skipspace(p + 1);
        else if (p != end)
            return;
        while (end > p && isspace((unsigned char)end[-1]))
            --end;
    } else if (p != end) {
        return;
    }

    char buf[BUFSIZE];
    if (end > p)
        snprintf(buf, sizeof buf, "{%.*s}", (int)(end - p), p);
    else
        buf[0] = '\0';
    strcpy(initstr, buf);
    opt_identify = true;
    wrap_printf("#init: %s", u8"‘#identify’ is now ‘#option +identify’");
}

/* running a settings file, whose user-wide settings are not saved at once */
static int settings_depth;
bool reading_config;
/* while a settings file runs, where #option info goes until its end */
bool *pending_info = NULL;

/*
 * run the commands of the settings file 'f', called 'path' in messages;
 * set '*version' to its #savefile-version, or 0 if it has none; return
 * > 0 on success, < 0 on failure
 */
static int run_settings_file(FILE *f, const char *path, int *version)
{
    ptr *ptrbuf = ptrnew(PARAMLEN);
    if (mem_error()) {
        print_error(error);
        return -1;
    }
    char *buf = ptrdata(ptrbuf);
    int left = ptrmax(ptrbuf);
    int len = 0;

    char *line = NULL;          /* current line, as UTF-8 */
    size_t linesize = 0;
    int savefilever = 0;
    bool limit_mem_hit = false;
    /* #option info, in any of the lines of #option, takes effect at the
     * end, so that the lines after it do not report what they do: in
     * that of a settings file that runs this one, or else in opt_info */
    bool *outer_info = pending_info;
    bool info = outer_info != NULL ? *outer_info : opt_info;
    pending_info = &info;
    ++settings_depth;
    while (left > 0 && fgets(buf + len, left + 1, f) != NULL) {
        /* WARNING: accessing private field ->len */
        int n = strlen(buf + len);
        len += n;
        ptrbuf->len = len;
        left -= n;

        /* Clear all \n prefixed with a literal backslash '\\' */
        char *cmd;
        while ((cmd = strstr(buf, "\\\n")) != NULL) {
            cmd[0] = ' ';
            cmd[1] = ' ';
        }

        cmd = strchr(buf, '\n');

        if (cmd == NULL) {
            if (feof(f)) {
                wrap_printf("#error: missing newline at end of file "
                            LQUOTE "%s" RQUOTE,
                            path);
                break;
            }
            /* no newline yet. increase line size and try again */
            ptrbuf = ptrpad(ptrbuf, ptrlen(ptrbuf) >> 1);
            if (mem_error()) {
                limit_mem_hit = true;
                print_error(error);
                break;
            }
            ptrtrunc(ptrbuf, len);
            buf = ptrdata(ptrbuf);
            left = ptrmax(ptrbuf) - len;
            continue;
        }
        /* got a full line */
        *cmd = '\0';
        left += len;
        len = 0;

        /* convert it to UTF-8 */
        size_t llen = cmd - buf;
        if (line == NULL || 3 * llen + 1 > linesize) {
            free(line);
            linesize = 3 * llen + 1;
            line = xmalloc(linesize);
        }
        if (savefilever < UTF8_SAVEFILEVER)
            llen = latin1_to_utf8(buf, llen, line);
        else
            llen = utf8_sanitize(buf, llen, line);
        line[llen] = '\0';

        cmd = skipspace(line);
        if (*cmd == '\0')
            continue;

        error = NO_ERROR;
        char *p = first_regular(cmd, ' ');
        if (*p != '\0') {
            *p = '\0';
            if (strcmp(cmd, "#savefile-version") == 0) {
                savefilever = atoi(p + 1);
                continue;
            }
            *p = ' ';
        }
        /* connections did not use TLS unless --tls was given (a #host
         * without it) when files were not UTF-8 yet */
        bool saved_default_tls = default_tls;
        if (savefilever < UTF8_SAVEFILEVER)
            default_tls = false;
        parse_user_input(cmd, true);
        default_tls = saved_default_tls;
        if (error != NO_ERROR) {
            wrap_printf("#error: loading save-file failed");
            break;
        }
    }
    --settings_depth;
    pending_info = outer_info;
    if (outer_info != NULL)
        *outer_info = info;
    else
        opt_info = info;

    int failed = 1;
    if (error != NO_ERROR) {
        failed = -1;
    } else if (ferror(f) && !feof(f)) {
        wrap_printf("#error: cannot read file "
                    LQUOTE "%s" RQUOTE ": %s", path,
                    strerror(errno));
        failed = -1;
    } else if (limit_mem_hit) {
        wrap_printf("#error: cannot load save-file: got a line longer than "
                    "limit");
        failed = -1;
    }

    free(line);
    if (ptrbuf != NULL)
        ptrdel(&ptrbuf);
    *version = savefilever;
    return failed;
}

/*
 * read definitions from file
 * return > 0 if success, < 0 if fail.
 * NEVER call syserr() from here or powwow will
 * try to save the definition file even if it got
 * a broken or empty one.
 */
int read_settings(void)
{
    if (*deffile == '\0') {
        wrap_printf("#warning: no save-file defined");
        return 0;
    }

    FILE *f = fopen(deffile, "r");
    if (f == NULL) {
        wrap_printf("#error: cannot open file "
                    LQUOTE "%s" RQUOTE ": %s", deffile,
                    strerror(errno));
        return 0;
    }

    opt_info = false;
    int old_nice = a_nice;
    a_nice = 0;

    for (int n = 0; n < MAX_HASH; ++n) {
        while (aliases[n] != NULL)
            delete_aliasnode(&aliases[n]);
    }
    while (actions != NULL)
        delete_actionnode(&actions);
    while (prompts != NULL)
        delete_promptnode(&prompts);
    while (markers != NULL)
        delete_marknode(&markers);
    while (keydefs != NULL)
        delete_keynode(&keydefs);
    while (substitutions != NULL)
        delete_substnode(&substitutions);
    reset_edit_suffixes();
    /* the file's own #hilite, if any, over the user-wide ones */
    input_hilite.own = message_hilite.own = false;
    hilite_update();
    keepalive_own = false;
    keepalive_update();
    /* the defaults of what save_settings() leaves out when it has them,
     * and of what a file may not set, as #host */
    hostinfo.name[0] = '\0';
    hostinfo.port = 0;
    *initstr = '\0';
    delim_mode = DELIM_NORMAL;
    free(group_delim);
    group_delim = xstrdup(DEFAULT_GROUP_DELIM);
    limit_mem = DEFAULT_LIMIT_MEM;
    limit_editmem = DEFAULT_LIMIT_EDITMEM;
    reset_mud_options();
    for (int n = 0; n < MAX_HASH; ++n) {
        while (named_vars[VAR_NUM].buckets[n] != NULL)
            delete_varnode(&named_vars[VAR_NUM].buckets[n], VAR_NUM);
        varnode **first = &named_vars[VAR_TEXT].buckets[n];
        while (*first != NULL) {
            if (is_permanent_variable(*first))
                first = &(*first)->next;
            else
                delete_varnode(first, VAR_TEXT);
        }
    }

    for (int n = -GLOBAL_VAR_COUNT; n < 0; ++n) {
        *num_var(n) = 0;
        ptrdel(text_var(n));
    }

    /* quietly, with #option info from its default, as reset_mud_options()
     * set it, to what the file sets; the buffer to its default if the
     * file does not set it, after, as setting it discards its text */
    bool info = opt_info;
    opt_info = false;
    bool *outer_info = pending_info;
    pending_info = &info;
    unsigned resizes = log_resizes;
    int savefilever;
    int failed = run_settings_file(f, deffile, &savefilever);
    pending_info = outer_info;
    if (log_resizes == resizes)
        log_resize(0);
    /* what an older file lacks is added as quietly, before the file's
     * #option info takes effect */
    if (failed > 0) {
        if (savefilever > SAVEFILEVER) {
            wrap_printf("#warning: save-file is from a newer version of "
                        "powwow");
        } else if (savefilever < UTF8_SAVEFILEVER) {
            wrap_printf("#definition file converted from ISO-8859-1 to "
                        "UTF-8");
            load_missing_stuff(savefilever);
        } else if (savefilever < SAVEFILEVER) {
            wrap_printf("#warning: save-file is from an older version of "
                        "powwow");
            load_missing_stuff(savefilever);
        }
    }
    opt_info = info;

    fclose(f);
    a_nice = old_nice;

    if (failed > 0)
        convert_identify_init();
    tty_flush();
    return failed;
}

static char tmpname[BUFSIZE];

static void fail_msg(void)
{
    wrap_printf("#error: cannot write to temporary file "
                LQUOTE "%s" RQUOTE ": %s",
                tmpname,
                strerror(errno));
}

/*
 * open a temporary file, as tmpname, in the directory of the file 'path',
 * to write it and then move it over 'path' with finish_temp(); return
 * NULL on failure
 */
static FILE *open_temp(const char *path)
{
    snprintf(tmpname, sizeof tmpname, "%s", path);
    int dirlen = strlen(tmpname) - 1;
    while (dirlen > 0 && !is_path_sep(tmpname[dirlen]))
        --dirlen;
    if (dirlen > 0)
        ++dirlen;

    snprintf(tmpname + dirlen, sizeof tmpname - dirlen, "tmpsav%d%d",
             getpid(), rand() >> 8);
    FILE *f = fopen(tmpname, "w");
    if (f == NULL)
        fail_msg();
    return f;
}

/*
 * close the temporary file 'f' of open_temp(), and move it over 'path'
 * unless writing it failed ('failed' <= 0); return 1 on success, -1 on
 * failure
 */
static int finish_temp(FILE *f, int failed, const char *path)
{
    fclose(f);

    if (error != NO_ERROR) {
        print_error(error);
        failed = -1;
    } else if (failed <= 0) {
        fail_msg();
    } else if (rename(tmpname, path) == -1) {
        wrap_printf("#error: cannot move temporary file " LQUOTE "%s" RQUOTE
                    " to " LQUOTE "%s" RQUOTE ": %s", tmpname, path,
                    strerror(errno));
        failed = -1;
    }
    return failed > 0 ? 1 : -1;
}

/* write the secrets of #secret to 'f'; return what fprintf() last did */
static int write_secrets(FILE *f)
{
    int failed = 1;
    for (int i = 0; i < secret_count() && failed > 0; ++i) {
        char buf[SECRET_STR_MAX];
        secret_format(secret_get(i), buf);
        failed = fprintf(f, "#secret =%s\n", buf);
    }
    return failed;
}

/*
 * create the directories of the file 'path' that do not exist; return
 * false, having said why, if one cannot be created
 */
static bool make_dirs(const char *path)
{
    char dir[BUFSIZE];
    snprintf(dir, sizeof dir, "%s", path);
    for (char *p = dir + 1; *p != '\0'; ++p) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(dir, 0777) != 0 && errno != EEXIST) {
            wrap_printf("#error: cannot create directory "
                        LQUOTE "%s" RQUOTE ": %s", dir, strerror(errno));
            return false;
        }
        *p = '/';
    }
    return true;
}

/*
 * the user-wide settings file as this powwow last read or wrote it, to
 * tell when another program, such as the launcher or another session,
 * writes it, as they write a new file in its place
 */
static struct {
    bool exists;
    dev_t dev;
    ino_t ino;
    off_t size;
    time_t mtime;
} config_seen;

/* whether 'st', of stat() of the user-wide settings file, which 'exists',
 * is the file as last seen */
static bool config_is_seen(bool exists, const struct stat *st)
{
    if (exists != config_seen.exists)
        return false;
    return (!exists
            || (st->st_dev == config_seen.dev && st->st_ino == config_seen.ino
                && st->st_size == config_seen.size
                && st->st_mtime == config_seen.mtime));
}

static void note_config(void)
{
    struct stat st;
    config_seen.exists = stat(config_file, &st) == 0;
    if (config_seen.exists) {
        config_seen.dev = st.st_dev;
        config_seen.ino = st.st_ino;
        config_seen.size = st.st_size;
        config_seen.mtime = st.st_mtime;
    }
}

/* write "#hilite KIND ATTR" of 'attr' to 'f', unless it is NULL; return as
 * fprintf() does, or 1 if nothing is written */
static int write_hilite(FILE *f, const char *kind, const struct attr *attr)
{
    if (attr == NULL)
        return 1;
    char buf[ATTR_NAME_MAX];
    attr_format(attr, buf, sizeof buf);
    return fprintf(f, "#hilite %s %s\n", kind, buf);
}

/* the user-wide attribute of 'h', or NULL if it is powwow's own */
static const struct attr *user_hilite(const struct hilite *h)
{
    return attr_equal(&h->user, &h->def) ? NULL : &h->user;
}

/*
 * save the user-wide settings, which the user-wide settings file has: the
 * command options, such as editor, the user-wide on/off options, such as
 * save, the user-wide #hilite, the secrets of #secret, and the user-wide
 * rules of #editsuffix; return > 0 on success, < 0 on failure
 */
static int save_config(void)
{
    if (!make_dirs(config_file))
        return -1;
    FILE *f = open_temp(config_file);
    if (f == NULL)
        return -1;
    int failed = fprintf(f, "#savefile-version %d\n", SAVEFILEVER);
    if (failed > 0)
        failed = write_hilite(f, "input", user_hilite(&input_hilite));
    if (failed > 0)
        failed = write_hilite(f, "messages", user_hilite(&message_hilite));
    if (failed > 0 && keepalive_user != 0)
        failed = fprintf(f, "#setvar keepalive=%d\n", keepalive_user);
    if (failed > 0)
        failed = write_secrets(f);
    if (failed > 0)
        failed = save_edit_suffixes(f, false, true, true);
    if (failed > 0)
        failed = print_options(f, OPTIONS_GLOBAL);
    failed = finish_temp(f, failed, config_file);
    if (failed > 0)
        note_config();
    return failed;
}

/*
 * a user-wide setting changed in this session: with --config, save the
 * user-wide settings file at once, so that the launcher and the other
 * sessions see it; not while a settings file runs
 */
void config_changed(void)
{
    if (settings_depth == 0 && config_global && *config_file != '\0')
        save_config();
}

/*
 * with --config, read the user-wide settings file again if another
 * program wrote it since, as when its settings are changed in the
 * launcher: at most once a second, unless 'at_once'
 */
void config_refresh(bool at_once)
{
    static time_t checked;
    if (settings_depth > 0 || !config_global || *config_file == '\0')
        return;
    time_t t = time(NULL);
    if (!at_once && t == checked)
        return;
    checked = t;
    struct stat st;
    bool exists = stat(config_file, &st) == 0;
    if (config_is_seen(exists, &st))
        return;
    reset_user_wide_settings();
    read_config();
    if (opt_info)
        wrap_printf("#reloaded user-wide settings from "
                    LQUOTE "%s" RQUOTE, config_file);
}

/*
 * read the user-wide settings file, if there is one, quietly
 * return > 0 if success, 0 if there is none, < 0 if fail.
 */
int read_config(void)
{
    if (*config_file == '\0')
        return 0;
    FILE *f = fopen(config_file, "r");
    if (f == NULL) {
        if (errno == ENOENT) {
            note_config();
            return 0;
        }
        wrap_printf("#error: cannot open file " LQUOTE "%s" RQUOTE ": %s",
                    config_file, strerror(errno));
        return -1;
    }
    bool info = opt_info;
    opt_info = false;
    reading_config = true;
    int version;
    int failed = run_settings_file(f, config_file, &version);
    reading_config = false;
    opt_info = info;
    fclose(f);
    note_config();
    return failed;
}

/*
 * the attribute of 'h' that the definition file has, or NULL: the MUD's
 * own, and else the user-wide one unless it is powwow's own, or it is
 * 'split' into the user-wide settings file
 */
static const struct attr *deffile_hilite(const struct hilite *h, bool split)
{
    if (h->own)
        return &h->mud;
    return split ? NULL : user_hilite(h);
}

/*
 * save settings in definition file, and the user-wide ones in the user-wide
 * settings file instead if powwow was started with --config
 * return > 0 if success, < 0 if fail.
 * NEVER call syserr() from here or powwow will
 * enter an infinite loop!
 */
int save_settings(void)
{
    if (real_error()) {
        message_printf("#will not save after an error\n");
        return -1;
    }
    error = NO_ERROR;

    bool split = config_global && *config_file != '\0';
    /* not over what another program wrote meanwhile */
    if (split)
        config_refresh(true);
    int config_failed = split ? save_config() : 1;

    if (*deffile == '\0') {
        if (split)
            return config_failed;
        wrap_printf("#warning: no save-file defined");
        return -1;
    }

    FILE *f = open_temp(deffile);
    if (f == NULL)
        return -1;

    int failed = 1;
    ptr *pp = ptrnew(PARAMLEN);
    if (mem_error())
        failed = -1;

    if (failed > 0)
        failed = fprintf(f, "#savefile-version %d\n", SAVEFILEVER);
    if (failed > 0 && *hostinfo.name != '\0') {
        failed = fprintf(f, "#host %s %d%s%s\n", hostinfo.name, hostinfo.port,
                         tlsopt_str(&hostinfo.tlsopt),
                         charset_flag_str(hostinfo.utf8));
    }

    /* the settings below only when they are not their defaults, which
     * read_settings() sets those that the file does not have to */
    if (failed > 0 && delim_mode != DELIM_NORMAL) {
        if (delim_mode == DELIM_CUSTOM) {
            pp = ptrmescape(pp, DELIM, strlen(DELIM), false);
            if (mem_error())
                failed = -1;
        }
        if (failed > 0) {
            failed = fprintf(f, "#delim %s%s\n", delim_name[delim_mode],
                             delim_mode == DELIM_CUSTOM ? ptrdata(pp) : "");
        }
    }

    /* the MUD's own, and the user-wide one too where it has no user-wide
     * settings file to go in */
    if (failed > 0) {
        failed = write_hilite(f, "input",
                              deffile_hilite(&input_hilite, split));
    }
    if (failed > 0) {
        failed = write_hilite(f, "messages",
                              deffile_hilite(&message_hilite, split));
    }

    if (failed > 0 && strcmp(group_delim, DEFAULT_GROUP_DELIM) != 0)
        failed = fprintf(f, "#groupdelim %s\n", group_delim);

    if (failed > 0 && *initstr != '\0')
        failed = fprintf(f, "#init =%s\n", initstr);

    if (failed > 0 && limit_mem != DEFAULT_LIMIT_MEM)
        failed = fprintf(f, "#setvar mem=%d\n", limit_mem);

    if (failed > 0 && limit_editmem != DEFAULT_LIMIT_EDITMEM)
        failed = fprintf(f, "#setvar editmem=%d\n", limit_editmem);

    if (failed > 0) {
        int size = log_getsize();
        if (size != 0)
            failed = fprintf(f, "#setvar buffer=%d\n", size);
    }

    /* the MUD's own, also 0, and else the user-wide one, unless it goes
     * in the user-wide settings file */
    if (failed > 0 && keepalive_own)
        failed = fprintf(f, "#setvar keepalive=%d\n", keepalive_mud);
    else if (failed > 0 && !split && keepalive_user != 0)
        failed = fprintf(f, "#setvar keepalive=%d\n", keepalive_user);

    /* before the history, which they keep lines out of when loaded */
    if (failed > 0 && !split)
        failed = write_secrets(f);

    for (aliasnode *alp = sortedaliases; alp != NULL && failed > 0;
         alp = alp->snext) {
        pp = ptrmescape(pp, alp->name, strlen(alp->name), false);
        if (mem_error()) {
            failed = -1;
            break;
        }
        failed = fprintf(f, "#alias %s%s%s=%s\n", ptrdata(pp),
                         alp->group == NULL ? "" : group_delim,
                         alp->group == NULL ? "" : alp->group,
                         alp->subst);
    }

    for (actionnode *acp = actions; acp != NULL && failed > 0;
         acp = acp->next) {
        failed = fprintf(f, "#action %c%c%s%s%s %s=%s\n",
                         action_chars[acp->type], acp->active ? '+' : '-',
                         acp->label,
                         acp->group == NULL ? "" : group_delim,
                         acp->group == NULL ? "" : acp->group,
                         acp->pattern, acp->command);
    }

    for (promptnode *ptp = prompts; ptp != NULL && failed > 0;
         ptp = ptp->next) {
        failed = fprintf(f, "#prompt %c%c%s %s=%s\n",
                         action_chars[ptp->type], ptp->active ? '+' : '-',
                         ptp->label, ptp->pattern, ptp->command);
    }

    for (marknode *mp = markers; mp != NULL && failed > 0; mp = mp->next) {
        pp = ptrmescape(pp, mp->b.pattern, strlen(mp->b.pattern), false);
        if (mem_error()) {
            failed = -1;
            break;
        }
        failed = fprintf(f, "#mark %s%s=%s\n", mp->b.mbeg ? "^" : "",
                         ptrdata(pp), attr_name(&mp->attr));
    }

    for (substnode *sp = substitutions; sp != NULL && failed > 0;
         sp = sp->next) {
        pp = ptrsubstdef(pp, sp->b.mbeg, sp->b.pattern, sp->replacement);
        if (mem_error()) {
            failed = -1;
            break;
        }
        failed = fprintf(f, "#substitute %s\n", ptrdata(pp));
    }

    /* the MUD's own, then the user-wide ones that are not the defaults,
     * unless they go in the user-wide settings file */
    if (failed > 0)
        failed = save_edit_suffixes(f, true, !split, false);
    /* save value of global variables */

    bool flag = false;
    for (int n = -GLOBAL_VAR_COUNT; n < 0 && failed > 0; ++n) {
        if (*num_var(n) != 0) {
            failed = fprintf(f, "%s@%d = %ld", flag ? ", " : "#(",
                             n, *num_var(n));
            flag = true;
        }
    }
    if (failed > 0 && flag)
        failed = fprintf(f, ")\n");

    for (int n = -GLOBAL_VAR_COUNT; n < 0 && failed > 0; ++n) {
        if (*text_var(n) != NULL && ptrlen(*text_var(n)) != 0) {
            pp = ptrescape(pp, *text_var(n), false);
            if (mem_error()) {
                failed = -1;
                break;
            }
            failed = fprintf(f, "#($%d = \"%s\")\n", n, ptrdata(pp));
        }
    }

    flag = false;
    for (varnode *vp = named_vars[VAR_NUM].sorted; vp != NULL && failed > 0;
         vp = vp->snext) {
        if (vp->num != 0) {
            failed = fprintf(f, "%s@%s = %ld", flag ? ", " : "#(",
                             vp->name, vp->num);
            flag = true;
        }
    }
    if (failed > 0 && flag)
        failed = fprintf(f, ")\n");

    for (varnode *vp = named_vars[VAR_TEXT].sorted; vp != NULL && failed > 0;
         vp = vp->snext) {
        if (!is_permanent_variable(vp) && vp->str != NULL
            && ptrlen(vp->str) != 0) {
            pp = ptrescape(pp, vp->str, false);
            if (mem_error()) {
                failed = -1;
                break;
            }
            failed = fprintf(f, "#($%s = \"%s\")\n", vp->name, ptrdata(pp));
        }
    }

    if (failed > 0 && opt_history) {
        int l = (curline + 1) % MAX_HIST;
        while (failed > 0 && l != curline) {
            if (hist[l] != NULL && *hist[l] != '\0') {
                pp = ptrmescape(pp, hist[l], strlen(hist[l]), false);
                if (mem_error()) {
                    failed = -1;
                    break;
                }
                failed = fprintf(f, "#put %s\n", ptrdata(pp));
            }
            ++l;
            if (l >= MAX_HIST)
                l = 0;
        }
    }

    if (failed > 0 && opt_words) {
        int cl = 4;
        int l = wordindex;
        flag = false;
        while (words[l = words[l].next].word != NULL)
            ;
        while (words[l = words[l].prev].word != NULL && failed > 0) {
            pp = ptrmescape(pp, words[l].word, strlen(words[l].word), false);
            int len = ptrlen(pp) + 1;
            if (cl > 4 && cl + len >= 80) {
                cl = 4;
                failed = fprintf(f, "\n");
                flag = false;
            }
            if (failed > 0)
                failed = fprintf(f, "%s %s", flag ? "" : "#add", ptrdata(pp));
            cl += len;
            flag = true;
        }
        if (failed > 0 && flag)
            failed = fprintf(f, "\n");
    }

    for (keynode *kp = keydefs; kp != NULL && failed > 0; kp = kp->next) {
        if (kp->funct == key_run_command) {
            failed = fprintf(f, "#bind %s %s=%s\n", kp->name,
                             seq_name(kp->sequence, kp->seqlen),
                             kp->call_data);
        } else {
            const char *fname
                = internal_functions[lookup_edit_function(kp->funct)].name;
            failed = fprintf(f, "#bind %s %s=%s%s%s\n", kp->name,
                             seq_name(kp->sequence, kp->seqlen), fname,
                             kp->call_data != NULL ? " " : "",
                             kp->call_data != NULL ? kp->call_data : "");
        }
    }

    if (failed > 0)
        failed = print_options(f, split ? OPTIONS_LOCAL : OPTIONS_ALL);

    failed = finish_temp(f, failed, deffile);

    if (pp != NULL)
        ptrdel(&pp);

    return failed > 0 && config_failed > 0 ? 1 : -1;
}

/*
 * update "now" to current time
 */
void update_now(void)
{
    if (!now_updated) {
        gettimeofday(&now, NULL);
        now_updated = true;
    }
}

bool deffile_locking = false;
bool deffile_busy = false;
long deffile_owner = 0;

#ifdef HAVE_FLOCK
static int lock_fd = -1;                /* the lock held, or -1 */
static char lock_path[BUFSIZE];         /* the file of lock_fd */

/*
 * the lock file of the definition file 'path' in 'buf' of 'size' bytes:
 * in the folder of the temporary files, named after the full path of the
 * file, so that two names of the same file have the same lock
 */
static void lock_file_name(const char *path, char *buf, size_t size)
{
    char *real = realpath(path, NULL);
    char cwd[BUFSIZE];
    char full[2 * BUFSIZE];
    if (real != NULL)
        path = real;
    else if (path[0] != '/' && getcwd(cwd, sizeof cwd) != NULL) {
        snprintf(full, sizeof full, "%s/%s", cwd, path);
        path = full;
    }
    uint64_t hash = 14695981039346656037ULL;        /* FNV-1a */
    for (const char *p = path; *p != '\0'; ++p) {
        hash ^= (unsigned char)*p;
        hash *= 1099511628211ULL;
    }
    free(real);

    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (dir == NULL || *dir == '\0')
        dir = getenv("TMPDIR");
    if (dir == NULL || *dir == '\0')
        dir = "/tmp";
    snprintf(buf, size, "%s/powwow-%lu-%016llx.lock", dir,
             (unsigned long)getuid(), (unsigned long long)hash);
}
#endif

/*
 * lock the definition file for this powwow, letting go of the one locked
 * before: set deffile_busy if another powwow has it locked, and
 * deffile_owner to its pid. Without flock(), or if the lock file cannot be
 * made, nothing is locked. Return whether this powwow has it
 */
bool lock_deffile(void)
{
    deffile_busy = false;
    deffile_owner = 0;
#ifdef HAVE_FLOCK
    char path[BUFSIZE] = "";
    if (*deffile != '\0')
        lock_file_name(deffile, path, sizeof path);
    if (lock_fd >= 0 && strcmp(path, lock_path) == 0)
        return true;
    if (lock_fd >= 0) {
        close(lock_fd);
        lock_fd = -1;
        *lock_path = '\0';
    }
    if (*path == '\0')
        return false;
    /* never deleted, as another powwow may be locking it */
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        if (errno == EWOULDBLOCK) {
            char buf[32];
            ssize_t n = pread(fd, buf, sizeof buf - 1, 0);
            buf[n > 0 ? n : 0] = '\0';
            deffile_busy = true;
            deffile_owner = atol(buf);
        }
        close(fd);
        return false;
    }
    /* the pid and the file, for the messages of the others */
    char buf[BUFSIZE + 32];
    int len = snprintf(buf, sizeof buf, "%ld\n%s\n", (long)getpid(), deffile);
    if (ftruncate(fd, 0) < 0 || pwrite(fd, buf, (size_t)len, 0) < 0) {
        /* the lock still holds; the pid is only for the messages */
    }
    lock_fd = fd;
    snprintf(lock_path, sizeof lock_path, "%s", path);
    return true;
#else
    return false;
#endif
}

/* let go of the lock of the definition file, if this powwow has it */
void unlock_deffile(void)
{
#ifdef HAVE_FLOCK
    if (lock_fd >= 0) {
        close(lock_fd);
        lock_fd = -1;
        *lock_path = '\0';
    }
#endif
}

/*
 * terminate powwow as cleanly as possible
 */
void exit_powwow(void)
{
    log_flush();
    if (capturefile != NULL)
        fclose(capturefile);
    if (telnetfile != NULL)
        fclose(telnetfile);
    if (pcapfile != NULL)
        fclose(pcapfile);
    if (rawpcapfile != NULL)
        fclose(rawpcapfile);
    if (recordfile != NULL)
        fclose(recordfile);
    if (moviefile != NULL)
        fclose(moviefile);
    if (opt_save) {
        /* the other powwow that had the definition file may have quit
         * since */
        if (deffile_busy)
            lock_deffile();
        if (!deffile_busy) {
            save_settings();
        } else {
            /* the user-wide settings file is not the other's */
            if (config_global && *config_file != '\0') {
                config_refresh(true);
                save_config();
            }
            wrap_printf("#definition file not saved: it is in use by "
                        "another powwow");
        }
    }
    tty_quit();
    exit(0);
}
