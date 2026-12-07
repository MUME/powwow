/*
 *  tcp.c  --  telnet protocol communication module for powwow
 *
 *  Copyright (C) 1998,2002 by Massimiliano Ghilardi
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/telnet.h>

#include "defines.h"

#ifndef TELOPT_NAWS
#  define TELOPT_NAWS 31
#endif
#ifndef TELOPT_CHARSET
#  define TELOPT_CHARSET 42
#endif
#ifndef TELOPT_NEW_ENVIRON
#  define TELOPT_NEW_ENVIRON 39
#endif
#include <arpa/inet.h>
#include <unistd.h>

#include "main.h"
#include "utils.h"
#include "tcp.h"
#include "tls.h"
#include "tty.h"
#include "edit.h"
#include "beam.h"
#include "list.h"
#include "log.h"
#include "secret.h"
#include "mccp.h"

#ifdef TELOPTS
/* the name of the telnet option 'n' */
static const char *telopt_name(int n)
{
    if (n == TELOPT_COMPRESS2)
        return "COMPRESS2";
    return n >= 0 && n < NTELOPTS ? telopts[n] : "unknown";
}
#endif

connsess *main_connection;
connsess *current_connection;

int tcp_max_fd = 0;                 /* highest used fd */

int tcp_count = 0;                  /* number of open connections */
int tcp_attachcount = 0;            /* number of spawned commands */

int conn_max_index;                 /* 1 + highest used conn_list[] index */

connsess conn_list[MAX_CONNECTS];   /* connection list */

fd_set fdset;                       /* set of descriptors to select() on */

enum {
    CHARSET_REQUEST = 1,
    CHARSET_ACCEPTED = 2,
    CHARSET_REJECTED = 3,
    CHARSET_TTABLE_IS = 4,
    CHARSET_TTABLE_REJECTED = 5,
    CHARSET_TTABLE_ACK = 6,
    CHARSET_TTABLE_NAK = 7
};

static void charset_request_subopt(connsess *conn, const char *str,
                                   size_t len)
{
    /* skip optional "[TTABLE]" and version; we never use translation
     * tables, but the server may offer them */
    static const char ttable[] = "[TTABLE]";
    if (len > sizeof ttable - 1
        && memcmp(str, ttable, sizeof ttable - 1) == 0) {
        str += sizeof ttable; /* includes the version octet */
        len -= sizeof ttable;
    }

    if (len == 0)
        return;
    char sep = *str++;
    --len;

    /* conn->cs_flags & CS_REQ_PENDING: both sides sent REQUEST; the
     * server will reject ours, so we answer this one as usual */
    conn->cs_flags &= ~CS_REQ_PENDING;

    /* take the server's first known charset, unless it also offers ours */
    const enum charset want = conn->prefer_utf8 ? CS_UTF8 : CS_LATIN1;
    const char *chosen = NULL;
    size_t chosen_len = 0;
    enum charset chosen_cs = CS_UNKNOWN;
    for (const char *start = str, *end = str + len; start < end; ) {
        const char *next = memchr(start, sep, end - start);
        if (next == NULL)
            next = end;
        enum charset cs = charset_lookup(start, next - start);
        if (cs != CS_UNKNOWN
            && (chosen == NULL || (cs == want && chosen_cs != want))) {
            chosen = start;
            chosen_len = next - start;
            chosen_cs = cs;
        }
        start = next + 1;
    }

    if (chosen == NULL) {
        static const char reject[] = {
            IAC, SB, TELOPT_CHARSET, CHARSET_REJECTED, IAC, SE
        };
        tcp_raw_write(conn, reject, sizeof reject);
        return;
    }

    static const char head[] = {
        IAC, SB, TELOPT_CHARSET, CHARSET_ACCEPTED
    };
    tcp_raw_write(conn, head, sizeof head);
    /* echo the server's spelling of the name */
    tcp_write_escape_iac(conn, chosen, chosen_len);
    static const char tail[] = { IAC, SE };
    tcp_raw_write(conn, tail, sizeof tail);

    tcp_set_charset(conn, chosen_cs, "negotiated");
}

/* the answer to our own CHARSET REQUEST */
static void charset_reply_subopt(connsess *conn, byte type,
                                 const char *str, size_t len)
{
    if (!(conn->cs_flags & CS_REQ_PENDING))
        return;                 /* e.g., rejected after a collision */
    conn->cs_flags &= ~CS_REQ_PENDING;

    switch (type) {
    case CHARSET_ACCEPTED: {
        enum charset cs = charset_lookup(str, len);
        if (cs == CS_UNKNOWN)
            wrap_printf("#warning: server accepted unknown charset \"%.*s\"",
                        (int)len, str);
        else
            tcp_set_charset(conn, cs, "negotiated");
        break;
    }
    case CHARSET_REJECTED:
        break;
    default:
        wrap_printf("#warning: unexpected CHARSET TTABLE message");
        break;
    }
}

/*
 * RFC 2066: a REQUEST may be sent by the side that sent WILL CHARSET
 * and received DO CHARSET.  We send one as soon as we may, with our WILL,
 * so that the server need not wait for it to send its own, and at most
 * once per connection.
 */
static void maybe_send_charset_request(connsess *conn)
{
    const unsigned char need = CS_WILL_SENT | CS_DO_RCVD;
    if ((conn->cs_flags & need) != need || (conn->cs_flags & CS_REQ_SENT))
        return;

    static const char head[] = {
        IAC, SB, TELOPT_CHARSET, CHARSET_REQUEST
    };
    static const char utf8_first[] = ";UTF-8;ISO-8859-1;US-ASCII";
    static const char latin1_first[] = ";ISO-8859-1;UTF-8;US-ASCII";
    static const char tail[] = { IAC, SE };

    tcp_raw_write(conn, head, sizeof head);
    if (conn->prefer_utf8)
        tcp_raw_write(conn, utf8_first, sizeof utf8_first - 1);
    else
        tcp_raw_write(conn, latin1_first, sizeof latin1_first - 1);
    tcp_raw_write(conn, tail, sizeof tail);
    conn->cs_flags |= CS_REQ_SENT | CS_REQ_PENDING;
#ifdef TELOPTS
    tty_printf("[sent SB CHARSET REQUEST %s]\n",
               conn->prefer_utf8 ? utf8_first : latin1_first);
#endif
}

/*
 * change the charset used on a connection
 */
void tcp_set_charset(connsess *conn, enum charset cs, const char *why)
{
    /* any partial character is lost */
    utf8_decoder_reset(&conn->u8dec);

    if (conn->charset == cs)
        return;
    conn->charset = cs;

    if (opt_info)
        message_printf("#charset: %s (%s)\n", charset_name(cs), why);

    /* keep the MPI charset in sync with the connection */
    if (conn->ideditor && !conn->ideditor_utf8 != (cs == CS_LATIN1))
        mpi_identify(conn);
}

/* the subcommands of TERMINAL TYPE and NEW-ENVIRON (RFC 1091, 1572) */
enum {
    SUBOPT_IS = 0,
    SUBOPT_SEND = 1,
    SUBOPT_INFO = 2,
};

/* the parts of a list of NEW-ENVIRON variables */
enum {
    ENVIRON_VAR = 0,
    ENVIRON_VALUE = 1,
    ENVIRON_ESC = 2,
    ENVIRON_USERVAR = 3,
};

/* the name of the terminal, from $TERM, to tell the MUD */
static const char *term_name(void)
{
    const char *term = getenv("TERM");
    return term != NULL && *term != '\0' ? term : "unknown";
}

/*
 * what powwow and the terminal can do on 'conn', as the bits of the MUD
 * Terminal Type Standard (MTTS): hyperlinks have none, as NEW-ENVIRON
 * tells them
 */
static unsigned mtts_bits(const connsess *conn)
{
    enum {
        MTTS_ANSI = 1,
        MTTS_UTF8 = 4,
        MTTS_256_COLORS = 8,
        MTTS_TRUECOLOR = 256,
        MTTS_MNES = 512,
        MTTS_SSL = 2048,
    };

    unsigned bits = MTTS_MNES;
    const char *term = term_name();
    if (strcmp(term, "dumb") != 0)
        bits |= MTTS_ANSI;
    const char *colorterm = getenv("COLORTERM");
    if (colorterm != NULL
        && (strcmp(colorterm, "truecolor") == 0
            || strcmp(colorterm, "24bit") == 0))
        bits |= MTTS_TRUECOLOR | MTTS_256_COLORS;
    if (strstr(term, "256color") != NULL)
        bits |= MTTS_256_COLORS;
    if (conn->charset == CS_UTF8)
        bits |= MTTS_UTF8;
#ifdef USE_TLS
    bits |= MTTS_SSL;
#endif
    return bits;
}

/*
 * answer a TERMINAL TYPE SEND as the MTTS says: first with the name of
 * powwow, then with the terminal's, then with the MTTS bits, which are
 * repeated after that to show that the list has ended; the version goes
 * in CLIENT_VERSION of NEW-ENVIRON, as RFC 1091 allows no space in a name
 */
static void send_terminal_type(connsess *conn)
{
    char buf[300];
    if (conn->ttype_sent == 0)
        snprintf(buf, sizeof buf, "POWWOW");
    else if (conn->ttype_sent == 1)
        snprintf(buf, sizeof buf, "%.256s", term_name());
    else
        snprintf(buf, sizeof buf, "MTTS %u", mtts_bits(conn));
    if (conn->ttype_sent < 2)
        ++conn->ttype_sent;

    static const char head[] = { IAC, SB, TELOPT_TTYPE, SUBOPT_IS };
    tcp_raw_write(conn, head, sizeof head);
    tcp_write_escape_iac(conn, buf, strlen(buf));
    static const char tail[] = { IAC, SE };
    tcp_raw_write(conn, tail, sizeof tail);
#ifdef TELOPTS
    tty_printf("[sent SB TERMINAL TYPE IS %s]\n", buf);
#endif
}

/* the NEW-ENVIRON variables of powwow: those of the MUD New-Environ
 * Standard (MNES), and OSC_HYPERLINKS, a user variable */
enum environ_var {
    EV_CLIENT_NAME,
    EV_CLIENT_VERSION,
    EV_CHARSET,
    EV_MTTS,
    EV_TERMINAL_TYPE,
    EV_OSC_HYPERLINKS,
    EV_COUNT
};

static const struct {
    const char *name;
    bool user;                  /* a USERVAR, else a VAR */
} environ_vars[EV_COUNT] = {
    [EV_CLIENT_NAME]    = { .name = "CLIENT_NAME" },
    [EV_CLIENT_VERSION] = { .name = "CLIENT_VERSION" },
    [EV_CHARSET]        = { .name = "CHARSET" },
    [EV_MTTS]           = { .name = "MTTS" },
    [EV_TERMINAL_TYPE]  = { .name = "TERMINAL_TYPE" },
    [EV_OSC_HYPERLINKS] = { .name = "OSC_HYPERLINKS", .user = true },
};

/* the value of the NEW-ENVIRON variable 'var' on 'conn', in 'buf' of
 * 'size' bytes */
static const char *environ_value(const connsess *conn, enum environ_var var,
                                 char *buf, size_t size)
{
    switch (var) {
    case EV_CLIENT_NAME:
        return "POWWOW";
    case EV_CLIENT_VERSION:
        return PACKAGE_VERSION;
    case EV_CHARSET:
        /* in capitals, as the MNES lists them */
        snprintf(buf, size, "%s", charset_name(conn->charset));
        for (char *p = buf; *p != '\0'; ++p)
            *p = (char)toupper((unsigned char)*p);
        return buf;
    case EV_MTTS:
        snprintf(buf, size, "%u", mtts_bits(conn));
        return buf;
    case EV_TERMINAL_TYPE:
        snprintf(buf, size, "%.256s", term_name());
        return buf;
    case EV_OSC_HYPERLINKS:
        return opt_links ? "1" : "0";
    case EV_COUNT:
        break;
    }
    return "";
}

/* add 'len' bytes of 's' to the NEW-ENVIRON list in 'buf', of 'size'
 * bytes and '*used' so far, escaping the bytes that separate its parts */
static void environ_add(char *buf, size_t size, size_t *used,
                        const char *s, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = s[i];
        bool esc = c <= ENVIRON_USERVAR;
        if (*used + 1 + esc >= size)
            return;
        if (esc)
            buf[(*used)++] = ENVIRON_ESC;
        buf[(*used)++] = c;
    }
}

/* add the NEW-ENVIRON variable named 'name', of 'len' bytes, as a VAR or
 * as a USERVAR if 'user', with its value, if it is 'var', or else none,
 * as it is not defined, to the list in 'buf'; note that the MUD knows
 * OSC_HYPERLINKS, which it then gets again when it changes */
static void environ_add_var(connsess *conn, char *buf, size_t size,
                            size_t *used, bool user, const char *name,
                            size_t len, int var)
{
    if (var == EV_OSC_HYPERLINKS)
        conn->environ_links = true;
    if (*used + 1 >= size)
        return;
    buf[(*used)++] = user ? ENVIRON_USERVAR : ENVIRON_VAR;
    environ_add(buf, size, used, name, len);
    if (var < 0 || *used + 1 >= size)
        return;
    buf[(*used)++] = ENVIRON_VALUE;
    char tmp[300];
    const char *value = environ_value(conn, var, tmp, sizeof tmp);
    environ_add(buf, size, used, value, strlen(value));
}

/* send the list of NEW-ENVIRON variables in 'buf', of 'len' bytes, as
 * the subcommand 'cmd': IS or INFO */
static void send_environ(connsess *conn, char cmd, const char *buf,
                         size_t len)
{
    const char head[] = { IAC, SB, TELOPT_NEW_ENVIRON, cmd };
    tcp_raw_write(conn, head, sizeof head);
    tcp_write_escape_iac(conn, buf, len);
    static const char tail[] = { IAC, SE };
    tcp_raw_write(conn, tail, sizeof tail);
}

/*
 * send the NEW-ENVIRON variables of the 'len' bytes at 's', as a SEND
 * lists them, as the subcommand 'cmd', IS to answer a SEND, or INFO: VAR
 * or USERVAR and a name each, where a type with no name asks for all of
 * that type, as no list at all asks for all
 */
static void environ_send(connsess *conn, char cmd, const byte *s, size_t len)
{
    char buf[1024];
    size_t used = 0;

    if (len == 0) {
        for (int v = 0; v < EV_COUNT; ++v) {
            const char *name = environ_vars[v].name;
            environ_add_var(conn, buf, sizeof buf, &used,
                            environ_vars[v].user, name, strlen(name), v);
        }
    }
    for (size_t i = 0; i < len; ) {
        byte type = s[i++];
        if (type != ENVIRON_VAR && type != ENVIRON_USERVAR)
            break;
        bool user = type == ENVIRON_USERVAR;
        char name[256];
        size_t nlen = 0;
        while (i < len && s[i] != ENVIRON_VAR && s[i] != ENVIRON_USERVAR
               && s[i] != ENVIRON_VALUE) {
            if (s[i] == ENVIRON_ESC && i + 1 < len)
                ++i;
            if (nlen < sizeof name)
                name[nlen++] = s[i];
            ++i;
        }
        if (nlen == 0) {
            for (int v = 0; v < EV_COUNT; ++v) {
                if (environ_vars[v].user != user)
                    continue;
                const char *vname = environ_vars[v].name;
                environ_add_var(conn, buf, sizeof buf, &used, user,
                                vname, strlen(vname), v);
            }
            continue;
        }
        /* a variable asked for as a VAR or as a USERVAR, as MUDs may not
         * know which it is, is sent as the type it is */
        int var = -1;
        for (int v = 0; v < EV_COUNT && var < 0; ++v) {
            if (strlen(environ_vars[v].name) == nlen
                && memcmp(environ_vars[v].name, name, nlen) == 0)
                var = v;
        }
        if (var >= 0)
            user = environ_vars[var].user;
        environ_add_var(conn, buf, sizeof buf, &used, user, name, nlen, var);
    }
    send_environ(conn, cmd, buf, used);
#ifdef TELOPTS
    tty_printf("[sent SB NEW-ENVIRON %s, %zu bytes]\n",
               cmd == SUBOPT_IS ? "IS" : "INFO", used);
#endif
}

/*
 * tell 'conn' all the variables, with INFO right after the WILL
 * NEW-ENVIRON, without waiting for SEND, which IS answers: so that a MUD
 * that renders its login screen once the first replies are in, as MUME
 * does, knows the client, and whether it shows links, by then
 */
static void environ_announce(connsess *conn)
{
    environ_send(conn, SUBOPT_INFO, NULL, 0);
}

/* #option links changed: tell the MUDs that know OSC_HYPERLINKS */
void tcp_links_changed(void)
{
    for (int i = 0; i < conn_max_index; ++i) {
        connsess *conn = &CONN_INDEX(i);
        if (conn->id == NULL || conn->spawn || !conn->new_environ
            || !conn->environ_links)
            continue;
        char buf[64];
        size_t used = 0;
        const char *name = environ_vars[EV_OSC_HYPERLINKS].name;
        environ_add_var(conn, buf, sizeof buf, &used, true, name,
                        strlen(name), EV_OSC_HYPERLINKS);
        send_environ(conn, SUBOPT_INFO, buf, used);
    }
}

/*
 * process suboptions: TERMINAL TYPE, NEW-ENVIRON and CHARSET
 */
static void dosubopt(connsess *conn, byte *str, size_t len)
{
    /* all the options we know have a subcommand */
    if (len < 2)
        return;

    if (str[0] == TELOPT_TTYPE) {
        if (str[1] == SUBOPT_SEND) {
#ifdef TELOPTS
            tty_printf("[got SB TERMINAL TYPE SEND]\n");
#endif
            send_terminal_type(conn);
        }
    } else if (str[0] == TELOPT_NEW_ENVIRON) {
        if (str[1] == SUBOPT_SEND && conn->new_environ) {
#ifdef TELOPTS
            tty_printf("[got SB NEW-ENVIRON SEND]\n");
#endif
            environ_send(conn, SUBOPT_IS, str + 2, len - 2);
        }
    } else if (str[0] == TELOPT_CHARSET) {
        if (str[1] == CHARSET_REQUEST)
            charset_request_subopt(conn, (char *)str + 2, len - 2);
        else
            charset_reply_subopt(conn, str[1], (char *)str + 2, len - 2);
    }
}

/* write to 'conn' as its write does, noting when, for #setvar keepalive */
static ssize_t conn_write(connsess *conn, const void *data, size_t len)
{
    ssize_t n = conn->fns->write(conn, data, len);
    if (n > 0) {
        update_now();
        conn->last_sent = now;
        if (conn == main_connection && !conn->spawn) {
            log_pcap(pcapfile, conn->fd, true, data, n);
            log_pcap(rawpcapfile, conn->fd, true, data, n);
        }
    }
    return n;
}

/* write all the 'len' bytes at 'data' to 'conn' */
static void write_now(connsess *conn, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t i;
        while ((i = conn_write(conn, data, len)) < 0
               && errno == EINTR)
            ;
        if (i < 0) {
            errmsg("cannot write to connection \"%s\"", conn->id);
            break;
        }
        data += i;
        len -= i;
    }
}

/*
 * while tcp_read() handles a read, the telnet replies to it, held to be
 * sent in one write at the end, rather than in a packet each
 */
static bool holding;
static connsess *held_conn;
static char held_buf[1024];
static size_t held_len;

static void flush_held(void)
{
    size_t len = held_len;
    held_len = 0;
    if (len > 0)
        write_now(held_conn, held_buf, len);
}

/* write to 'conn', or hold it if holding, after what is held already */
static void internal_tcp_raw_write(connsess *conn, const char *data,
                                   size_t len)
{
    if (!holding) {
        write_now(conn, data, len);
        return;
    }
    if (held_conn != conn || held_len + len > sizeof held_buf)
        flush_held();
    if (len > sizeof held_buf) {
        write_now(conn, data, len);
        return;
    }
    held_conn = conn;
    memcpy(held_buf + held_len, data, len);
    held_len += len;
}

/*
 * send an option negotiation
 * 'what' is one of WILL, WONT, DO, DONT
 */
static void sendopt(connsess *conn, byte what, byte opt)
{
    const char buf[] = { IAC, what, opt };
    internal_tcp_raw_write(conn, buf, sizeof buf);

#ifdef TELOPTS
    tty_printf("[sent %s %s]\n",
               (what == WILL ? "WILL"
                : what == WONT ? "WONT"
                : what == DO ? "DO"
                : what == DONT ? "DONT"
                : "error"),
               telopt_name(opt));
#endif
}

/*
 * #option compress turned on or off: ask the MUDs that offered to compress
 * to start, or those that may compress to stop, each ending its stream
 */
void tcp_compress_changed(void)
{
    for (int i = 0; i < conn_max_index; ++i) {
        connsess *conn = &CONN_INDEX(i);
        if (conn->id == NULL || !conn->mccp_offered
            || conn->mccp_do_sent == opt_compress)
            continue;
        sendopt(conn, opt_compress ? DO : DONT, TELOPT_COMPRESS2);
        conn->mccp_do_sent = opt_compress;
        conn->mccp_asked = opt_compress;
    }
}

/*
 * connect to remote host
 */
static int tcp_connect(const char *addr, int port, const char *protocol)
{
    int newtcp_fd = -1;

    status(1);

    /* one line for looking up the host and connecting to it */
    tty_message("#connecting to %s:%d (%s)... ", addr, port, protocol);
    tty_flush();

    char service[16];
    snprintf(service, sizeof(service), "%d", port);
    struct addrinfo hints = {
        .ai_family = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV,
    };
    struct addrinfo *addrs;
    int gai = getaddrinfo(addr, service, &hints, &addrs);
    if (gai == EAI_NONAME) {
        /* not a numeric address: look up the host name */
        hints.ai_flags = AI_NUMERICSERV;
        gai = getaddrinfo(addr, service, &hints, &addrs);
    }
    if (gai != 0) {
        tty_putc('\n');
        message_wrap(WRAP_CONT, "#cannot look up %s: %s", addr,
                     gai_strerror(gai));
        return -1;
    }

    /*
     * BSD systems do not restart an interrupted connect(), even with
     * SA_RESTART; defer the signals whose handlers only set a flag, so
     * that only C-c interrupts it
     */
    sigset_t deferred, old_mask;
    sigemptyset(&deferred);
    sigaddset(&deferred, SIGWINCH);
    sigaddset(&deferred, SIGCHLD);
    sigprocmask(SIG_BLOCK, &deferred, &old_mask);

    /* try each address until one connects */
    int err = 0;
    for (struct addrinfo *ai = addrs; ai != NULL; ai = ai->ai_next) {
        newtcp_fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (newtcp_fd == -1) {
            err = errno;
            continue;
        }
        if (newtcp_fd >= FD_SETSIZE) {
            message_wrap(WRAP_CONT,
                         "#connect: #error: too many open connections");
            close(newtcp_fd);
            freeaddrinfo(addrs);
            sigprocmask(SIG_SETMASK, &old_mask, NULL);
            return -1;
        }
        if (connect(newtcp_fd, ai->ai_addr, ai->ai_addrlen) == 0)
            break;
        err = errno;
        close(newtcp_fd);
        newtcp_fd = -1;
        if (err == EINTR)
            break;
    }
    freeaddrinfo(addrs);
    sigprocmask(SIG_SETMASK, &old_mask, NULL);

    if (newtcp_fd == -1) {
        errno = err;
        errmsg("cannot connect to %s:%d", addr, port);
        return -1;
    }

    tty_message("connected\n");

    return newtcp_fd;
}

static void tcp_set_fdmode(int fd)
{
#ifndef SOL_TCP
#  define SOL_TCP IPPROTO_TCP
#endif

    /*
     * Now set some options on newtcp_fd :
     * First, no-nagle
     */
    int opt = 1;
    if (setsockopt(fd, SOL_TCP, TCP_NODELAY, &opt, sizeof(opt)) != 0)
        errmsg("cannot turn off delays on the connection");

    /* TCP keep-alive */
    if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &opt, sizeof(opt)) != 0)
        errmsg("cannot turn on keep-alive on the connection");

    /*
     * Then, close-on-exec:
     * we don't want children to inherit the socket!
     */

    fcntl(fd, F_SETFD, FD_CLOEXEC);
}

/*
 * we don't expect IAC commands here, except IAC IAC (a protected ASCII 255)
 * which we replace with a single IAC (a plain ASCII 255)
 */
int tcp_unIAC(char *buffer, int len)
{
    if (memchr(buffer, IAC, len) == NULL)
        return len;

    bool warn_iacs = true;
    char *start = buffer;
    char *s = buffer;
    for (; len > 0; ++buffer, --len) {
        if (buffer[0] == (char)(byte)IAC) {
            if (len > 1 && buffer[1] == (char)(byte)IAC) {
                ++buffer;
                --len;
            } else if (warn_iacs) {
                wrap_printf("#warning: unescaped IAC in MPI message, kept"
                            " as is");
                warn_iacs = false;
            }
        }
        *s++ = *buffer;
    }
    return s - start;
}

/*
 * store data byte 'c' from the remote host at 'p', converting it from
 * the connection's charset to UTF-8; returns the new 'p'
 */
static byte *put_data(connsess *conn, byte *p, byte c)
{
    return p + charset_decode_byte(conn->charset, &conn->u8dec, c, (char *)p);
}

/* flush any partial UTF-8 character */
static byte *flush_data(connsess *conn, byte *p)
{
    return p + charset_decode_flush(&conn->u8dec, (char *)p);
}

/*
 * return true if the 'len' bytes at 's' are the start of an MPI message
 * header without its end: the introducer, the type, the digits of the
 * length and \r, without the \n
 */
static bool mpi_header_cut(const byte *s, size_t len)
{
    if (len > MPI_HEAD_MAX || memcmp(s, MPI, len < MPILEN ? len : MPILEN) != 0)
        return false;
    for (size_t i = MPILEN + 1; i < len; ++i) {
        if (!isdigit(s[i]) && !(s[i] == '\r' && i == len - 1))
            return false;
    }
    return true;
}

static_assert(((TCP_READ_MIN - 1 - CHARSET_DECODE_MAX) / TCP_READ_EXPANSION
               > MPI_HEAD_MAX),
              "tcp_read() has no room to read after an MPI header kept");

/*
 * keep the 'len' bytes at 's' for the next read, before those kept already
 */
static void keep_rest(connsess *conn, const byte *s, int len)
{
    if (conn->rest == NULL)
        conn->rest = xmalloc(BUFSIZE);
    memmove(conn->rest + len, conn->rest, conn->restlen);
    memcpy(conn->rest, s, len);
    conn->restlen += len;
}

/*
 * write to the #capture --telnet and --pcap files the bytes from 'from' to
 * 'to', which read_telnet() parsed, as received from the main connection
 */
static void log_parsed(connsess *conn, const byte *from, const byte *to)
{
    if (conn == main_connection && !conn->spawn && to > from) {
        log_telnet(from, to - from);
        log_pcap(pcapfile, conn->fd, false, from, to - from);
    }
}

/* the work of tcp_read(), which holds the replies this writes */
static int read_telnet(connsess *conn, void *buffer, size_t maxsize)
{
    static byte rawbuf[BUFSIZE];

    /*
     * each byte read may become up to three bytes of UTF-8 (U+FFFD);
     * leave room for a pending \r and a pending partial character
     */
    assert(maxsize >= TCP_READ_MIN);
    maxsize = ((maxsize - 1 - CHARSET_DECODE_MAX)
               / TCP_READ_EXPANSION);
    if (maxsize > sizeof rawbuf)
        maxsize = sizeof rawbuf;

    /* read after the start of an MPI message header kept */
    int held = conn->mpi_headlen;
    memcpy(rawbuf, conn->mpi_head, held);
    int i;
    /* the bytes after a GA that ended a prompt, read already */
    if (conn->restlen != 0) {
        i = MIN2(conn->restlen, (int)maxsize - held);
        memcpy(rawbuf + held, conn->rest, i);
        conn->restlen -= i;
        memmove(conn->rest, conn->rest + i, conn->restlen);
    } else if (conn->ended) {
        i = conn->end_errno == 0 ? 0 : -1;
        errno = conn->end_errno;
    } else {
        while ((i = conn->fns->read(conn, rawbuf + held, maxsize - held)) < 0
               && errno == EINTR)
            ;
    }

    /* e.g., a TLS record without data, such as a session ticket */
    if (i < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        return 0;
    /*
     * the end, or an error such as a reset connection, which Cygwin also
     * reports when a #spawn command exits: show the start of an MPI
     * message header kept as text, and report the end on the next call
     */
    bool ending = i <= 0;
    if (ending && held != 0) {
        conn->ended = true;
        conn->end_errno = i < 0 ? errno : 0;
        i = 0;
    } else if (ending) {
        if (i < 0 && errno != EINVAL)
            errmsg("cannot read from connection \"%s\"", conn->id);
        conn->state = TELNET_NORMAL;
        tcp_close(NULL);
        return 0;
    }
    i += held;
    conn->mpi_headlen = 0;

    enum telnet_state state = conn->state;
    enum telnet_state old_state = conn->old_state;

    /*
     * scan through the buffer,
     * interpret telnet protocol escapes and MUME MPI messages
     */
    byte *p = buffer;
    byte *linestart = p;
    /* MPI messages are accepted only at the start of a line */
    bool midline = conn->midline;
    /* this read comes after a prompt, or another unterminated line, also
     * one kept over MPI messages */
    bool after_prompt = midline || conn->prompt_kept;
    bool kept = false;
    /* where the text ends that a GA ended as a prompt, or NULL */
    byte *ga_end = NULL;
    /*
     * the bytes from s on, i of them, are left to parse; those parsed are
     * written to the #capture files at the end, except those held, which
     * were written in the read that kept them
     */
    byte *s;
    for (s = rawbuf; i != 0; ++s, --i) {
        switch (state) {
        case TELNET_NORMAL:
        case TELNET_ALT_NORMAL:
        case TELNET_GOT_CR:
        case TELNET_GOT_LF:
            /*
             * Some servers like to send NULs and other funny chars.
             * Clean up as much as possible.
             */
            switch (*s) {
            case IAC:
                /* remember state to return to after IAC processing */
                old_state = state;
                state = TELNET_GOT_IAC;
                break;
            case '\r':
                p = flush_data(conn, p);
                /* start counting \r, unless just got \n */
                if (state == TELNET_NORMAL || state == TELNET_ALT_NORMAL) {
                    /*
                     * TELNET_ALT_NORMAL is safe here: \r cannot be in an MPI
                     * header, and any previous MPI header has already been
                     * rejected
                     */
                    state = TELNET_GOT_CR;
                } else if (state == TELNET_GOT_LF) {
                    /* after \n\r, we forbid MPI messages */
                    state = TELNET_ALT_NORMAL;
                }
                break;
            case '\n':
                p = flush_data(conn, p);
                state = TELNET_GOT_LF;
                *p++ = *s;
                linestart = p;
                midline = false;
                break;
            case '\0':
                /* skip NULs */
                p = flush_data(conn, p);
                break;
            default:
                /*
                 * keep the start of an MPI message header at the end of
                 * the read for the next one, which may have the rest
                 */
                if (!ending && !midline && p == linestart
                    && state != TELNET_GOT_CR && conn->ideditor
                    && mpi_header_cut(s, i)) {
                    memcpy(conn->mpi_head, s, i);
                    conn->mpi_headlen = i;
                    /* written now, with what this read parsed */
                    s += i;
                    i = 0;
                    goto end;
                }

                /* first, flush any missing \r */
                if (state == TELNET_GOT_CR)
                    *p++ = '\r';

                p = put_data(conn, p, *s);

                /* check for MUME MPI messages: */
                if (!ending && !midline && p - linestart == MPILEN
                    && memcmp(linestart, MPI, MPILEN) == 0) {
                    if (!conn->ideditor) {
                        wrap_printf("#warning: ignored an MPI message"
                                    " without #request editor");
                    } else if (state == TELNET_ALT_NORMAL) {
                        /* no MPI messages after \n\r */
                        wrap_printf("#warning: ignored an MPI message that"
                                    " may be spoofed");
                    } else {
                        /*
                         * the newline before a message right after a
                         * prompt only starts the line of the message:
                         * not text, so that the prompt stays, and is drawn
                         * again after the message
                         */
                        if (after_prompt && linestart == (byte *)buffer + 1
                            && *(byte *)buffer == '\n') {
                            linestart = buffer;
                            kept = true;
                        }
                        unsigned generation = conn->generation;
                        int used = process_message(conn, (char *)s + 1,
                                                   i - 1);
                        /* a command it ran may have closed conn */
                        if (conn->generation != generation) {
                            log_parsed(conn, rawbuf + held, s + i);
                            return (char *)linestart - (char *)buffer;
                        }
                        /* no +MPILEN here, as it was already processed. */
                        s += used;
                        i -= used;
                        p = linestart;
                    }
                }

                if (state != TELNET_ALT_NORMAL)
                    state = TELNET_NORMAL;
                break;
            }
            break;

        case TELNET_GOT_IAC:
            conn->telnet = true;
            switch (*s) {
            case WILL:
                state = TELNET_GOT_WILL;
                break;
            case WONT:
                state = TELNET_GOT_WONT;
                break;
            case DO:
                state = TELNET_GOT_DO;
                break;
            case DONT:
                state = TELNET_GOT_DONT;
                break;
            case SB:
                state = TELNET_GOT_SB;
                conn->subchars = 0;
                break;
            case IAC:
                p = put_data(conn, p, IAC);
                state = old_state;
                break;
            case GA:
                p = flush_data(conn, p);
                state = old_state;
                /*
                 * a GA after text ends a prompt: what comes after it is
                 * read next time, to start a line of its own
                 */
                if (midline || p != linestart) {
                    ga_end = p;
                    if (i > 1) {
                        keep_rest(conn, s + 1, i - 1);
                        i = 1;
                    }
                }
                break;
            default:
                /* ignore the rest of the telnet commands */
#ifdef TELOPTS
                tty_printf("[skipped IAC <%d>]\n", *s);
#endif
                state = old_state;
                break;
            }
            break;

        case TELNET_GOT_WILL:
#ifdef TELOPTS
            tty_printf("[got WILL %s]\n", telopt_name(*s));
#endif
            switch (*s) {
            case TELOPT_ECHO:
                /* host echoes, turn off echo here
                 * but only for main connection, since we do not want
                 * subsidiary connection password entries to block anything
                 * in the main connection
                 */
                if (conn == main_connection) {
                    linemode |= LM_NOECHO;
                    hidden_mode_changed();
                }
                sendopt(conn, DO, *s);
                break;
            case TELOPT_SGA:
                /* this can't hurt */
                linemode |= LM_CHAR;
                hidden_mode_changed();
                tty_special_keys();
                sendopt(conn, DO, *s);
                break;
            case TELOPT_CHARSET:
                /* let the server send REQUESTs, and offer to send our own */
                if (!(conn->cs_flags & CS_SRV_WILL))
                    sendopt(conn, DO, *s);
                conn->cs_flags |= CS_SRV_WILL;
                if (!(conn->cs_flags & CS_WILL_SENT)) {
                    sendopt(conn, WILL, *s);
                    conn->cs_flags |= CS_WILL_SENT;
                }
                maybe_send_charset_request(conn);
                break;
            case TELOPT_COMPRESS2:
                /* MCCP2: the MUD may compress what it sends; a WILL that
                 * answers a DO gets no answer */
                conn->mccp_offered = true;
                if (conn->mccp_asked)
                    conn->mccp_asked = false;
                else if (!opt_compress)
                    sendopt(conn, DONT, *s);
                else if (!conn->mccp_do_sent) {
                    sendopt(conn, DO, *s);
                    conn->mccp_do_sent = true;
                }
                break;
            default:
                /* don't accept other options */
                sendopt(conn, DONT, *s);
                break;
            }
            state = old_state;
            break;

        case TELNET_GOT_WONT:
#ifdef TELOPTS
            tty_printf("[got WONT %s]\n", telopt_name(*s));
#endif
            if (*s == TELOPT_ECHO) {
                /* host no longer echoes, we do it instead */
                linemode &= ~LM_NOECHO;
                hidden_mode_changed();
            }
            if (*s == TELOPT_CHARSET) {
                /* only acknowledge if it was enabled */
                if (conn->cs_flags & CS_SRV_WILL)
                    sendopt(conn, DONT, *s);
                conn->cs_flags &= ~CS_SRV_WILL;
                state = old_state;
                break;
            }
            if (*s == TELOPT_COMPRESS2) {
                /* only acknowledge if it was enabled, and not if it
                 * refuses a DO */
                if (conn->mccp_do_sent && !conn->mccp_asked)
                    sendopt(conn, DONT, *s);
                conn->mccp_do_sent = false;
                conn->mccp_asked = false;
                state = old_state;
                break;
            }
            /* accept any WONT */
            sendopt(conn, DONT, *s);
            state = old_state;
            break;

        case TELNET_GOT_DO:
#ifdef TELOPTS
            tty_printf("[got DO %s]\n", telopt_name(*s));
#endif
            switch (*s) {
            case TELOPT_SGA:
                linemode |= LM_CHAR;
                hidden_mode_changed();
                tty_special_keys();
                sendopt(conn, WILL, *s);
                break;
            case TELOPT_TTYPE:
                /* the list of terminal types starts again */
                conn->ttype_sent = 0;
                sendopt(conn, WILL, *s);
                break;
            case TELOPT_NEW_ENVIRON:
                if (!conn->new_environ) {
                    sendopt(conn, WILL, *s);
                    conn->new_environ = true;
                    environ_announce(conn);
                }
                break;
            case TELOPT_NAWS:
                sendopt(conn, WILL, *s);
                conn->naws = true;
                tcp_write_tty_size(conn);
                break;
            case TELOPT_CHARSET:
                if (!(conn->cs_flags & CS_WILL_SENT))
                    sendopt(conn, WILL, *s);
                conn->cs_flags |= CS_WILL_SENT | CS_DO_RCVD;
                maybe_send_charset_request(conn);
                break;
            default:
                /* accept nothing else */
                sendopt(conn, WONT, *s);
                break;
            }
            state = old_state;
            break;

        case TELNET_GOT_DONT:
#ifdef TELOPTS
            tty_printf("[got DONT %s]\n", telopt_name(*s));
#endif
            if (*s == TELOPT_SGA) {
                linemode &= ~LM_CHAR;
                hidden_mode_changed();
                tty_special_keys();
            }
            if (*s == TELOPT_NAWS)
                conn->naws = false;
            if (*s == TELOPT_TTYPE)
                conn->ttype_sent = 0;
            if (*s == TELOPT_NEW_ENVIRON) {
                conn->new_environ = false;
                conn->environ_links = false;
            }
            if (*s == TELOPT_CHARSET) {
                /* only acknowledge if it was enabled; a refusal of our
                 * unsolicited WILL needs no answer */
                if (conn->cs_flags & CS_DO_RCVD)
                    sendopt(conn, WONT, *s);
                conn->cs_flags &= ~(CS_WILL_SENT | CS_DO_RCVD
                                    | CS_REQ_PENDING);
                state = old_state;
                break;
            }
            sendopt(conn, WONT, *s);
            state = old_state;
            break;

        case TELNET_GOT_SB:
            if (*s == IAC)
                state = TELNET_GOT_SB_IAC;
            else if (conn->subchars < MAX_SUBOPT)
                conn->subopt[conn->subchars++] = *s;
            break;

        case TELNET_GOT_SB_IAC:
            if (*s == IAC) {
                if (conn->subchars < MAX_SUBOPT)
                    conn->subopt[conn->subchars++] = IAC;
                state = TELNET_GOT_SB;
            } else if (*s == SE && conn->subchars == 1
                       && conn->subopt[0] == TELOPT_COMPRESS2) {
                /*
                 * MCCP2: the bytes after this SE, and those kept after a
                 * GA, are compressed, even if the MUD started before it
                 * got a DONT; they are read again through the layer that
                 * decompresses, which main.c sees can read
                 */
#ifdef TELOPTS
                tty_printf("[got SB COMPRESS2]\n");
#endif
                if (conn->mccp == NULL) {
                    keep_rest(conn, s + 1, i - 1);
                    i = 1;
                    mccp_start(conn, conn->rest, conn->restlen);
                    conn->restlen = 0;
                }
                state = old_state;
            } else if (*s == SE) {
                dosubopt(conn, conn->subopt, conn->subchars);
                state = old_state;
            } else {
                /* problem! I haven't the foggiest idea of what to do here.
                 * I'll just ignore it and hope it goes away. */
                wrap_printf("#telnet: got IAC <%d> instead of IAC SE",
                            (int)*s);
                state = old_state;
            }
            break;
        }
    }
 end:
    /* the rest of the read after a GA is written when it is parsed */
    log_parsed(conn, rawbuf + held, s + i);
    conn->state = state;
    conn->old_state = old_state;
    /* also a GA alone, after the text of an earlier read */
    if (ga_end != NULL && p == ga_end)
        conn->ga_prompt = true;
    else if (p != (byte *)buffer)
        conn->ga_prompt = false;
    conn->midline = midline || p != linestart || state == TELNET_GOT_CR;
    conn->prompt_kept = p == (byte *)buffer && (kept || conn->prompt_kept);

    if (!conn->spawn)
        log_write(buffer, (char *)p - (char *)buffer, false, conn->charset);

    return (char *)p - (char *)buffer;
}

/*
 * read from remote host using the telnet protocol, and store at most
 * maxsize bytes of UTF-8 text in buffer. return bytes stored.
 */
int tcp_read(connsess *conn, void *buffer, size_t maxsize)
{
    holding = true;
    int n = read_telnet(conn, buffer, maxsize);
    holding = false;
    flush_held();
    return n;
}

void tcp_raw_write(connsess *conn, const void *data, size_t len)
{
    tcp_flush();
    internal_tcp_raw_write(conn, data, len);
}

/* write data, escape any IACs */
void tcp_write_escape_iac(connsess *conn, const void *data, size_t len)
{
    tcp_flush();

    for (;;) {
        const char *iac = memchr(data, IAC, len);
        size_t l = len;
        if (iac != NULL)
            l = iac - (const char *)data + 1;
        internal_tcp_raw_write(conn, data, l);
        if (iac == NULL)
            return;
        internal_tcp_raw_write(conn, iac, 1);
        len -= l;
        data = iac + 1;
    }
}

/*
 * whether the text sent to 'conn' must have the line ends of telnet: if it
 * is a MUD that sent a telnet command
 */
static bool telnet_text(const connsess *conn)
{
    return conn->telnet && !conn->spawn;
}

/*
 * write to 'out', with room for 2 * 'len' bytes, the 'len' bytes at 'data'
 * with the line ends of telnet (RFC 854): LF, and CR LF, as CR LF, and any
 * other CR as CR NUL; return the length written
 */
static size_t telnet_line_ends(const char *data, size_t len, char *out)
{
    char *o = out;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == '\n') {
            *o++ = '\r';
            *o++ = '\n';
        } else if (data[i] == '\r') {
            *o++ = '\r';
            if (i + 1 < len && data[i + 1] == '\n') {
                *o++ = '\n';
                ++i;
            } else {
                *o++ = '\0';
            }
        } else {
            *o++ = data[i];
        }
    }
    return o - out;
}

/*
 * send characters typed in character mode: convert them to the
 * connection's charset, with the line ends of telnet to a MUD that speaks
 * it, and escape IACs, but add no newline
 */
void tcp_write_chars(connsess *conn, const char *data, size_t len)
{
    char enc[len + 1];
    len = charset_encode(conn->charset, data, len, enc);
    if (telnet_text(conn)) {
        char tel[2 * len + 1];
        len = telnet_line_ends(enc, len, tel);
        tcp_write_escape_iac(conn, tel, len);
    } else {
        tcp_write_escape_iac(conn, enc, len);
    }
}

/*
 * Send current terminal size to conn (RFC 1073)
 */
void tcp_write_tty_size(connsess *conn)
{
    static const char head[] = { IAC, SB, TELOPT_NAWS };
    tcp_raw_write(conn, head, sizeof head);

    char size[] = { cols >> 8, cols & 0xff, lines >> 8, lines & 0xff };
    tcp_write_escape_iac(conn, size, sizeof size);

    static const char tail[] = { IAC, SE };
    tcp_raw_write(conn, tail, sizeof tail);

#ifdef TELOPTS
    tty_printf("[sent term size %d %d]\n", cols, lines);
#endif
}

/*
 * send a string to the main connection on the remote host
 */
void tcp_main_write(const char *data)
{
    tcp_write(main_connection, data);
}

static char output_buffer[BUFSIZE];
static int output_len = 0;  /* number of characters in output_buffer */
static connsess *output_connection; /* to which socket buffer should be sent */

static void warn_no_output(void)
{
    wrap_printf("#no open connections; use '#connect <host> <port>' to "
                "open a connection");
}

/*
 * put data in the output buffer for transmission to the remote host, with
 * a newline after it; to a MUD that speaks telnet, with its line ends,
 * where a CR at the end and the newline after it are one CR LF
 */
void tcp_write(connsess *conn, const char *data)
{
    if (conn == NULL) {
        warn_no_output();
        return;
    }

    size_t len = strlen(data);

    if (main_connection != NULL && main_connection == conn) {
        /* a line with a password or a secret is logged as an empty line,
         * and reprinted with <redacted> in place of the password or the
         * secrets, which keeps the next lines reprinted after the prompts
         * that come before their answers */
        char *redacted = xmalloc(SECRET_REDACT_SIZE(len));
        if (linemode & LM_NOECHO) {
            log_write("", 0, true, conn->charset);
            reprint_writeline(SECRET_REDACTED);
        } else if (secret_redact(data, redacted, NULL)) {
            log_write("", 0, true, conn->charset);
            reprint_writeline(redacted);
        } else {
            log_write(data, len, true, conn->charset);
            reprint_writeline(data);
        }
        free(redacted);
    }

    /* the encoded data is never longer than the original */
    char enc[conn->charset != CS_UTF8 ? len + 1 : 1];
    if (conn->charset != CS_UTF8) {
        len = charset_encode(conn->charset, data, len, enc);
        data = enc;
    }

    bool telnet = telnet_text(conn);
    char *tel = NULL;
    if (telnet) {
        if (len > 0 && data[len - 1] == '\r')
            --len;
        tel = xmalloc(2 * len + 1);
        len = telnet_line_ends(data, len, tel);
        data = tel;
    }

    /* must be AFTER reprint_writeline() */
    if (conn->spawn)
        status(1);
    else
        status(-1);

    if (conn != output_connection) {
        /* if data to another socket, then flush it */
        tcp_flush();
        output_connection = conn;
    }

    char *out = output_buffer + output_len;
    size_t space = BUFSIZE - output_len;

    while (len != 0) {
        const char *iacs = memchr(data, IAC, len);
        size_t iacp = iacs != NULL ? (size_t)(iacs - data) : len;

        if (iacp == 0) {
            /* we're at the IAC, send it */
            if (space < 2) {
                tcp_flush();
                out = output_buffer;
                space = BUFSIZE;
            }
            *out++ = (char)IAC;
            *out++ = (char)IAC;
            output_len += 2;
            space -= 2;
            ++data;
            --len;
            continue;
        }

        while (space < iacp) {
            memcpy(out, data, space);
            data += space;
            len -= space;
            iacp -= space;
            output_len = BUFSIZE;

            tcp_flush();
            out = output_buffer;
            space = BUFSIZE;
        }

        if (iacp != 0 /* && space >= iacp */) {
            memcpy(out, data, iacp);
            out += iacp;
            output_len += iacp;
            space -= iacp;
            data += iacp;
            len -= iacp;
        }
    }
    free(tel);
    const char *newline = telnet ? "\r\n" : "\n";
    size_t newline_len = strlen(newline);
    if (space < newline_len) {
        tcp_flush();
        out = output_buffer;
    }
    memcpy(out, newline, newline_len);
    output_len += newline_len;
}

/*
 * send all buffered data to the remote host
 */
void tcp_flush(void)
{
    /* the lines go after the replies held */
    if (output_len != 0)
        flush_held();
    if (output_len != 0 && output_connection == NULL) {
        clear_input_line(true);
        warn_no_output();
        output_len = 0;
        return;
    }

    if (output_len == 0)
        return;

    char *p = output_buffer;
    while (output_len != 0) {
        int n;
        while ((n = conn_write(output_connection, p, output_len)) < 0
               && errno == EINTR)
            ;
        if (n < 0) {
            output_len = 0;
            errmsg("cannot write to connection \"%s\"",
                   output_connection->id);
            return;
        }
        sent += n;
        p += n;
        output_len -= n;
    }

    if (output_connection->spawn) {
        status(1);
    } else {
        /* sent stuff, so we expect a prompt */
        status(-1);
    }
}

/*
 * Below are multiple-connection support functions:
 */

/*
 * return connection's fd given id,
 * or -1 if null or invalid id is given
 */
connsess *tcp_find_connection(const char *id)
{
    for (int i = 0; i < conn_max_index; ++i) {
        if (CONN_INDEX(i).id != NULL && strcmp(CONN_INDEX(i).id, id) == 0)
            return &CONN_INDEX(i);
    }
    return NULL;
}

/*
 * show list of open connections
 */
void tcp_show(void)
{
    int count = tcp_count + tcp_attachcount;
    message_printf("#%s connection%s opened%s\n",
                   count != 0 ? "the following" : "no",
                   count == 1 ? " is" : "s are", count != 0 ? ":" : "");

    /* the ids padded with spaces to the longest, to align what follows */
    int id_width = 0;
    for (int i = 0; i < conn_max_index; ++i) {
        const connsess *c = &CONN_INDEX(i);
        if (c->id != NULL && (int)strlen(c->id) > id_width)
            id_width = (int)strlen(c->id);
    }

    /* the MUDs, then the commands that #spawn runs */
    for (int i = 0; i < conn_max_index; ++i) {
        const connsess *c = &CONN_INDEX(i);
        if (c->id == NULL || c->spawn)
            continue;
        /* while compressed, how much */
        char mccp[32] = "";
        double ratio;
        if (mccp_ratio(c, &ratio))
            snprintf(mccp, sizeof mccp, ", MCCP %.1f:1", ratio);
        tty_printf("MUD %sactive %s ##%-*s (%s %d, %s%s)\n",
                   c->active ? "   " : "non",
                   c == main_connection ? "(default)" : "         ",
                   id_width, c->id, c->host, c->port,
                   charset_name(c->charset), mccp);
    }
    for (int i = 0; i < conn_max_index; ++i) {
        const connsess *c = &CONN_INDEX(i);
        if (c->id == NULL || !c->spawn)
            continue;
        tty_printf("CMD %sactive %s ##%-*s (%s, %s)\n",
                   c->active ? "   " : "non",
                   c == main_connection ? "(default)" : "         ",
                   id_width, c->id, c->host, charset_name(c->charset));
    }
}

/*
 * permanently change main connection
 */
void tcp_set_main(connsess *conn)
{
    main_connection = conn;
    if (linemode & LM_CHAR) {
        linemode = 0;
        tty_special_keys();
    } else {
        linemode = 0;
    }
    hidden_mode_changed();
    status(-1);
    reprint_clear();
}

void tcp_log_read(const connsess *conn, const void *buf, ssize_t len)
{
    if (len > 0 && conn == main_connection && !conn->spawn)
        log_pcap(rawpcapfile, conn->fd, false, buf, len);
}

static ssize_t tcp_conn_read(connsess *conn, void *buf, size_t count)
{
    ssize_t l = read(conn->fd, buf, count);
    tcp_log_read(conn, buf, l);
    return l;
}

static ssize_t tcp_conn_write(connsess *conn, const void *buf,
                              size_t count)
{
    return write(conn->fd, buf, count);
}

static int tcp_conn_close(connsess *conn)
{
    return close(conn->fd);
}

static bool tcp_conn_can_read(connsess *conn)
{
    return false;
}

static const struct io_fns tcp_io_fns = {
    .read     = tcp_conn_read,
    .write    = tcp_conn_write,
    .close    = tcp_conn_close,
    .can_read = tcp_conn_can_read
};

/*
 * open another connection; return whether it opened
 */
bool tcp_open(const char *id, char *initstring, const char *host,
              int port, const struct tls_options *tlsopt, bool utf8)
{
    if (tcp_count + tcp_attachcount >= MAX_CONNECTS) {
        message_printf("#too many open connections\n");
        return false;
    }
    if (tcp_find_connection(id) != NULL) {
        wrap_printf("#connection \"%s\" already open", id);
        return false;
    }

    /* find a free slot */
    int i = 0;
    while (i < MAX_CONNECTS && CONN_INDEX(i).id != NULL)
        ++i;
    if (i == MAX_CONNECTS) {
        wrap_printf("#internal error, connection table full :(");
        return false;
    }

    char *conn_host = xstrdup(host);
    char *conn_id = xstrdup(id);

    /* dial the number by moving the right index in small circles */
    int newtcp_fd = tcp_connect(host, port, tlsopt->use_tls ? "TLS" : "TCP");
    if (newtcp_fd < 0) {
        free(conn_host);
        free(conn_id);
        return false;
    }

    update_now();
    CONN_INDEX(i) = (connsess){
        .last_sent   = now,
        .host        = conn_host,
        .id          = conn_id,
        .active      = true,
        .state       = TELNET_NORMAL,
        .old_state   = TELNET_NORMAL,
        .port        = port,
        .fd          = newtcp_fd,
        .fns         = &tcp_io_fns,
        .prefer_utf8 = utf8,
        .charset     = utf8 ? CS_UTF8 : CS_LATIN1
    };

    if (tlsopt->use_tls && !tls_upgrade(&CONN_INDEX(i), tlsopt)) {
        current_connection = &CONN_INDEX(i);
        tcp_close(NULL);
        return false;
    }

    if (tcp_max_fd < newtcp_fd)
        tcp_max_fd = newtcp_fd;
    if (conn_max_index <= i)
        conn_max_index = i + 1;

    FD_SET(newtcp_fd, &fdset);      /* add socket to select() set */
    ++tcp_count;

    tcp_set_fdmode(newtcp_fd);

    /* only when it was another connection */
    if (opt_info && tcp_count > 1)
        wrap_printf("#default connection is now \"%s\"", id);
    current_connection = &CONN_INDEX(i);
    tcp_set_main(current_connection);
    if (opt_sendsize)
        tcp_write_tty_size(current_connection);

    if (initstring != NULL) {
        parse_instruction(initstring, false, false, true);
        history_done = 0;
    }
    return true;
}

/*
 * #setvar keepalive: send a telnet NOP to each MUD that sent a telnet
 * command, and that nothing was sent to for 'keepalive' seconds, so that
 * a router or firewall that forgets idle connections keeps it, and a
 * dead one is found; return the milliseconds until the next one is due,
 * or -1 if none is
 */
int tcp_keepalive(void)
{
    if (keepalive <= 0)
        return -1;
    update_now();
    long next = -1;
    for (int i = 0; i < conn_max_index; ++i) {
        connsess *conn = &CONN_INDEX(i);
        if (conn->id == NULL || conn->spawn || !conn->telnet)
            continue;
        vtime due = conn->last_sent;
        due.tv_sec += keepalive;
        long left = diff_vtime(&due, &now);
        if (left <= 0) {
            static const char nop[] = { IAC, NOP };
            tcp_raw_write(conn, nop, sizeof nop);
            /* also if it failed, not again at once */
            conn->last_sent = now;
            left = keepalive * (long)mSEC_PER_SEC;
        }
        if (next < 0 || left < next)
            next = left;
    }
    return (int)next;
}

/*
 * close a connection
 */
void tcp_close(const char *id)
{
    status(1);
    tty_puts(edattrend);
    /*
     * because we may be called from get_remote_input()
     * if tcp_read gets an EOF, before edattrend is
     * printed by get_remote_input() itself.
     */

    connsess *conn = current_connection;
    if (id != NULL) {           /* #zap cmd */
        conn = tcp_find_connection(id);
        if (conn == NULL) {
            message_wrap(WRAP_CONT, "#no such connection: \"%s\"", id);
            return;
        }
    }

    /* the replies held for it are not sent */
    if (held_conn == conn)
        held_len = 0;
    conn->fns->close(conn);

    abort_edit_fd(conn);

    message_wrap(WRAP_CONT, "#connection on \"%s\" closed", conn->id);

    if (conn == main_connection) { /* main connection closed */
        if (tcp_count == 1) { /* was last connection */
            if (opt_exit)
                exit_powwow();
            message_wrap(WRAP_CONT,
                         "#no connections left; type #quit to quit");
            main_connection = NULL;
            current_connection = NULL;
        } else {
            /* must find another connection and promote it to main */
            for (int i = 0; i < conn_max_index; ++i) {
                if (CONN_INDEX(i).id == NULL || &CONN_INDEX(i) == conn
                    || CONN_INDEX(i).spawn)
                    continue;
                message_wrap(WRAP_CONT, "#default connection is now \"%s\"",
                             CONN_INDEX(i).id);
                main_connection = &CONN_INDEX(i);
                break;
            }
            if (conn == main_connection) {
                tty_message("#panic: internal error in tcp_close();"
                            " quitting\n");
                syserr(NULL);
            }
        }
        tcp_set_main(main_connection);
    }

    if (current_connection == conn) {
        /* no further I/O allowed on sfd, as we just closed it */
        current_connection = NULL;
    }

    FD_CLR(conn->fd, &fdset);
    if (conn->spawn)
        --tcp_attachcount;
    else
        --tcp_count;
    conn->active = false;
    conn->spawn = false;
    conn->ideditor = false;
    conn->ideditor_utf8 = false;
    conn->naws = false;
    conn->ttype_sent = 0;
    conn->new_environ = false;
    conn->environ_links = false;
    conn->telnet = false;
    conn->mccp_offered = false;
    conn->mccp_do_sent = false;
    conn->mccp_asked = false;
    conn->mccp_in = 0;
    conn->mccp_out = 0;
    conn->state = TELNET_NORMAL;
    conn->old_state = TELNET_NORMAL;
    conn->mpi_headlen = 0;
    conn->midline = false;
    conn->prompt_kept = false;
    conn->ga_prompt = false;
    conn->restlen = 0;
    conn->ended = false;
    conn->port = 0;
    free(conn->host);
    conn->host = NULL;
    free(conn->id);
    conn->id = NULL;
    ++conn->generation;
    free(conn->fragment);
    conn->fragment = NULL;

    /* recalculate conn_max_index */
    int last = conn - conn_list;
    if (last + 1 == conn_max_index) {
        do {
            --last;
        } while (last >= 0 && CONN_INDEX(last).id == NULL);
        conn_max_index = last + 1;
    }

    /* recalculate tcp_max_fd */
    tcp_max_fd = 0;
    for (int i = 0; i < conn_max_index; ++i) {
        if (CONN_INDEX(i).id != NULL && tcp_max_fd < CONN_INDEX(i).fd)
            tcp_max_fd = CONN_INDEX(i).fd;
    }
}

/*
 * toggle output display from another connection
 */
void tcp_togglesnoop(const char *id)
{
    connsess *conn = tcp_find_connection(id);
    if (conn != NULL) {
        conn->active = !conn->active;
        if (opt_info) {
            message_printf("#connection %s is now %sactive\n",
                           conn->id, conn->active ? "" : "non");
        }
    } else {
        wrap_printf("#no such connection: %s", id);
    }
}

void tcp_spawn(const char *id, char *cmd)
{
    if (tcp_find_connection(id) != NULL) {
        wrap_printf("#connection \"%s\" already open", id);
        return;
    }
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0) {
        errmsg("cannot create a connection to the command");
        return;
    }
    if (sockets[0] >= FD_SETSIZE) {
        message_wrap(WRAP_CONT, "#spawn: #error: too many open connections");
        close(sockets[0]);
        close(sockets[1]);
        return;
    }
    unescape(cmd);

    int childpid = fork();
    switch (childpid) {
    case 0:
        /* child */
        close(0);
        close(1);
        close(2);
        setsid();
        dup2(sockets[1], 0);
        dup2(sockets[1], 1);
        dup2(sockets[1], 2);
        close(sockets[0]);
        close(sockets[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        exec_failed("/bin/sh");
        break;
    case -1:
        close(sockets[0]);
        close(sockets[1]);
        errmsg("cannot start the command");
        return;
    }
    close(sockets[1]);

    /* Again, we don't want children to inherit sockets */
    fcntl(sockets[0], F_SETFD, FD_CLOEXEC);

    /* now find a free slot */
    int i = 0;
    while (i < MAX_CONNECTS && CONN_INDEX(i).id != NULL)
        ++i;
    if (i == MAX_CONNECTS) {
        wrap_printf("#internal error, connection table full :(");
        close(sockets[0]);
        return;
    }

    CONN_INDEX(i).host = xstrdup(cmd);
    CONN_INDEX(i).id = xstrdup(id);
    CONN_INDEX(i).active = true;
    CONN_INDEX(i).spawn = true;
    CONN_INDEX(i).ideditor = false;
    CONN_INDEX(i).ideditor_utf8 = false;
    CONN_INDEX(i).naws = false;
    CONN_INDEX(i).ttype_sent = 0;
    CONN_INDEX(i).new_environ = false;
    CONN_INDEX(i).environ_links = false;
    CONN_INDEX(i).telnet = false;
    CONN_INDEX(i).mccp = NULL;
    CONN_INDEX(i).mccp_offered = false;
    CONN_INDEX(i).mccp_do_sent = false;
    CONN_INDEX(i).mccp_asked = false;
    CONN_INDEX(i).mccp_in = 0;
    CONN_INDEX(i).mccp_out = 0;
    CONN_INDEX(i).state = TELNET_NORMAL;
    CONN_INDEX(i).old_state = TELNET_NORMAL;
    CONN_INDEX(i).mpi_headlen = 0;
    CONN_INDEX(i).midline = false;
    CONN_INDEX(i).ga_prompt = false;
    CONN_INDEX(i).restlen = 0;
    CONN_INDEX(i).ended = false;
    CONN_INDEX(i).port = 0;
    CONN_INDEX(i).fd = sockets[0];
    CONN_INDEX(i).fns = &tcp_io_fns;
    CONN_INDEX(i).cs_flags = 0;
    CONN_INDEX(i).prefer_utf8 = hostinfo.utf8;
    CONN_INDEX(i).charset = hostinfo.utf8 ? CS_UTF8 : CS_LATIN1;
    utf8_decoder_reset(&CONN_INDEX(i).u8dec);

    FD_SET(sockets[0], &fdset);     /* add socket to select() set */
    ++tcp_attachcount;

    if (tcp_max_fd < sockets[0])
        tcp_max_fd = sockets[0];
    if (conn_max_index <= i)
        conn_max_index = i + 1;

    if (opt_info)
        wrap_printf("#successfully spawned \"%s\" with pid %d", id, childpid);

    /*
     * when the child exits we also get an EOF on the socket,
     * so no special care is needed by the SIGCHLD handler.
     */
}
