/*
 *  tls.c  --  TLS connections for powwow, using GnuTLS
 *
 *  Copyright (C) the powwow authors
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "defines.h"
#include "main.h"
#include "tls.h"
#include "tty.h"
#include "utils.h"

#ifdef USE_TLS

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <gnutls/gnutls.h>

#include "tcp.h"

struct tls {
    const struct io_fns *old_fns, **fnp;
    gnutls_session_t session;
    gnutls_certificate_credentials_t xcred;
    gnutls_anon_client_credentials_t anon_cred;
    bool session_ok;
    struct tls_options tlsopt;
    int fd;
    gnutls_transport_ptr_t fd_ptr;      /* 'fd' as GnuTLS takes it */
    unsigned char greeting[256];        /* what the MUD sent first */
    size_t greeting_len;
};

static void tls_nofail(int error, const char *file, int line, const char *func)
{
    if (error >= 0)
        return;
    wrap_printf("#%s:%d: %s: %s", file, line, func, gnutls_strerror(error));
    tty_flush();
    abort();
}

#define tls_nofail(expr) tls_nofail((expr), __FILE__, __LINE__, __func__)

/*
 * end the session: send our close_notify, then read and discard what the
 * MUD sends until its close_notify, so that the connection closes cleanly,
 * but for at most a second, as the MUD may not reply, or keep sending;
 * gnutls_bye(GNUTLS_SHUT_RDWR) could wait forever for either
 */
static void tls_bye(gnutls_session_t session)
{
    int res;
    do
        res = gnutls_bye(session, GNUTLS_SHUT_WR);
    while (res == GNUTLS_E_AGAIN || res == GNUTLS_E_INTERRUPTED);
    if (res < 0)
        return;

    struct timeval end;
    gettimeofday(&end, NULL);
    end.tv_sec += 1;
    for (;;) {
        struct timeval t;
        gettimeofday(&t, NULL);
        long ms = (end.tv_sec - t.tv_sec) * 1000
            + (end.tv_usec - t.tv_usec) / 1000;
        if (ms <= 0)
            return;
        gnutls_record_set_timeout(session, ms);
        char buf[4096];
        ssize_t len = gnutls_record_recv(session, buf, sizeof buf);
        if (len == 0 || (len < 0 && gnutls_error_is_fatal(len)))
            return;
    }
}

static int tls_close(connsess *conn)
{
    if (conn->tls->session_ok) {
        tls_bye(conn->tls->session);
        conn->tls->session_ok = false;
    }
    gnutls_deinit(conn->tls->session);
    int (*close_fn)(connsess *conn) = conn->tls->old_fns->close;
    *conn->tls->fnp = conn->tls->old_fns;
    free(conn->tls);
    conn->tls = NULL;
    return close_fn(conn);
}

static ssize_t tls_write(connsess *conn, const void *data, size_t len)
{
    ssize_t l = gnutls_record_send(conn->tls->session, data, len);
    if (l < 0) {
        if (!gnutls_error_is_fatal(l)) {
            errno = EAGAIN;
        } else {
            conn->tls->session_ok = false;
            errno = EINVAL;
        }
    }
    return l;
}

static ssize_t tls_read(connsess *conn, void *data, size_t len)
{
    ssize_t l = gnutls_record_recv(conn->tls->session, data, len);
    tcp_log_read(conn, data, l);
    if (l < 0) {
        if (!gnutls_error_is_fatal(l)) {
            errno = EAGAIN;
        } else {
            conn->tls->session_ok = false;
            errno = EINVAL;
        }
    }
    return l;
}

static bool tls_can_read(connsess *conn)
{
    return gnutls_record_check_pending(conn->tls->session) != 0;
}

static const struct io_fns tls_io_fns = {
    .read     = tls_read,
    .write    = tls_write,
    .close    = tls_close,
    .can_read = tls_can_read
};

/*
 * read from the socket for GnuTLS, keeping what the MUD sends first, for
 * the message when the handshake fails
 */
static ssize_t tls_pull(gnutls_transport_ptr_t ptr, void *data, size_t len)
{
    struct tls *tls = ptr;
    ssize_t l = recv(tls->fd, data, len, 0);
    if (l > 0 && !tls->session_ok) {
        size_t n = MIN2((size_t)l,
                        sizeof tls->greeting - tls->greeting_len);
        memcpy(tls->greeting + tls->greeting_len, data, n);
        tls->greeting_len += n;
    }
    return l;
}

static int tls_pull_timeout(gnutls_transport_ptr_t ptr, unsigned ms)
{
    const struct tls *tls = ptr;
    return gnutls_system_recv_timeout(tls->fd_ptr, ms);
}

/*
 * put in 'buf' of 'size' bytes the first line of text in the 'len' bytes
 * at 'data', without telnet commands, escape sequences such as those of
 * ANSI colors, and other control characters, with tabs as spaces, up to
 * the first byte that is not ASCII, whose charset is not known, and
 * without the spaces at its end
 */
static void greeting_text(char *buf, size_t size, const unsigned char *data,
                          size_t len)
{
    enum { IAC = 255, SB = 250, SE = 240, WILL = 251, DONT = 254 };
    size_t n = 0;
    for (size_t i = 0; i < len && n + 1 < size; ++i) {
        unsigned char c = data[i];
        if (c == IAC && i + 1 < len) {
            unsigned char cmd = data[++i];
            if (cmd == SB) {
                while (i + 1 < len && !(data[i] == IAC && data[i + 1] == SE))
                    ++i;
                ++i;
            } else if (cmd >= WILL && cmd <= DONT) {
                ++i;
            }
        } else if (c == '\033' && i + 1 < len && data[i + 1] == '[') {
            for (i += 2; i < len && (data[i] < 0x40 || data[i] > 0x7e); ++i)
                ;
        } else if (c == '\r' || c == '\n') {
            if (n > 0)
                break;
        } else if (c > '~') {
            break;
        } else if (c == '\t' || c >= ' ') {
            buf[n++] = c == '\t' ? ' ' : c;
        }
    }
    while (n > 0 && buf[n - 1] == ' ')
        --n;
    buf[n] = '\0';
}

/*
 * was 'conn' opened for the #host of the definition file by powwow that
 * the launcher started, where the MUD's settings in the launcher set it?
 * The launcher sets $POWWOWLAUNCHER, and on Windows starts powwow with
 * --windows, as only it does
 */
static bool launcher_host(const connsess *conn)
{
    return ((windows_mode || getenv("POWWOWLAUNCHER") != NULL)
            && strcmp(conn->host, hostinfo.name) == 0
            && conn->port == hostinfo.port);
}

/*
 * tell why the handshake of 'conn' failed with the error 'res' of
 * GnuTLS: if what the MUD sent first is no TLS record, the MUD does not
 * speak TLS, and how to connect without it
 */
static void handshake_failed(const connsess *conn, int res)
{
    struct tls *tls = conn->tls;
    /* the content types of TLS records: change_cipher_spec to heartbeat */
    enum { FIRST_RECORD_TYPE = 20, LAST_RECORD_TYPE = 24 };
    if (tls->greeting_len == 0
        || (tls->greeting[0] >= FIRST_RECORD_TYPE
            && tls->greeting[0] <= LAST_RECORD_TYPE)) {
        wrap_printf("#TLS handshake failed: %s", gnutls_strerror(res));
        return;
    }
    /* GnuTLS stopped at the header of the first record, which is the
     * start of the text; read the rest that has come, for a moment */
    char rest[sizeof tls->greeting];
    while (tls->greeting_len < sizeof tls->greeting
           && tls_pull_timeout(tls, 100) > 0
           && tls_pull(tls, rest, sizeof rest) > 0)
        ;
    char text[64];
    greeting_text(text, sizeof text, tls->greeting, tls->greeting_len);
    const char *fix = (launcher_host(conn)
                       ? "edit this MUD in the launcher and turn off"
                         " \"Encrypt connection (TLS)\""
                       : "use " NO_TLS_FLAG " for unencrypted telnet");
    if (text[0] != '\0')
        wrap_printf("#TLS handshake failed: the server sent \"%s\"; %s",
                    text, fix);
    else
        wrap_printf("#TLS handshake failed: the server does not speak TLS;"
                    " %s", fix);
}

static void tls_log(int level, const char *msg)
{
    message_printf("#TLS log %d: %s", level, msg);
}

/* the audit log of GnuTLS, of what the MUD did wrong, which the message
 * when the handshake fails tells better */
static void tls_audit_log(gnutls_session_t session, const char *msg)
{
}

/* the name of the server that the certificate must be for */
static const char *tls_host(const connsess *conn)
{
    const char *host = conn->tls->tlsopt.hostname;
    return host != NULL ? host : conn->host;
}

/* is 'host' an IPv4 or IPv6 address, not a name? */
static bool is_address(const char *host)
{
    unsigned char addr[sizeof(struct in6_addr)];
    return (inet_pton(AF_INET, host, addr) == 1
            || inet_pton(AF_INET6, host, addr) == 1);
}

static int cert_verify_callback(gnutls_session_t session)
{
    if (current_connection->tls->tlsopt.no_verify_ca)
        return 0;

    const char *host = tls_host(current_connection);

    gnutls_typed_vdata_st data[] = {
        { .type = GNUTLS_DT_DNS_HOSTNAME, .data = (void *)host }
    };
    unsigned cert_status = 0;
    int rc = gnutls_certificate_verify_peers(
        session, data, sizeof data / sizeof data[0], &cert_status);
    if (rc == GNUTLS_E_NO_CERTIFICATE_FOUND) {
        message_printf("#peer did not send any certificate\n");
        return -1;
    }
    if (rc < 0) {
        wrap_printf("#failed to verify certificate: %s", gnutls_strerror(rc));
        return -1;
    }

    if (cert_status != 0) {
        assert(cert_status & GNUTLS_CERT_INVALID);
        gnutls_certificate_type_t type = gnutls_certificate_type_get(session);
        gnutls_datum_t out;
        tls_nofail(gnutls_certificate_verification_status_print(
                       cert_status, type, &out, 0));
        wrap_printf("#failed to verify certificate: %s", out.data);
        gnutls_free(out.data);
        return -1;
    }

    return 0;
}

/* the CA certificates of common systems, for when GnuTLS finds none of
   the system, such as without the trust module of p11-kit */
static const char *const ca_files[] = {
    "/etc/pki/tls/certs/ca-bundle.crt",
    "/etc/ssl/certs/ca-certificates.crt"
};

bool tls_upgrade(struct connsess *conn, const struct tls_options *tlsopt)
{
    static bool did_init;
    if (!did_init) {
        tls_nofail(gnutls_global_init());
        gnutls_global_set_log_function(tls_log);
        gnutls_global_set_audit_log_function(tls_audit_log);
        did_init = true;
    }

    struct tls *tls = xmalloc(sizeof *tls);
    *tls = (struct tls){
        .old_fns = conn->fns,
        .fnp     = &conn->fns,
        .tlsopt  = *tlsopt
    };
    conn->fns = &tls_io_fns;
    conn->tls = tls;

    tls_nofail(gnutls_certificate_allocate_credentials(&tls->xcred));
    /* without them, the certificates of servers cannot be verified */
    int certs = gnutls_certificate_set_x509_system_trust(tls->xcred);
    int error = certs;
    for (size_t i = 0;
         certs <= 0 && i < sizeof ca_files / sizeof ca_files[0];
         ++i) {
        certs = gnutls_certificate_set_x509_trust_file(
            tls->xcred, ca_files[i], GNUTLS_X509_FMT_PEM);
    }
    if (certs <= 0 && error < 0) {
        wrap_printf("#warning: cannot load the CA certificates of the"
                    " system: %s", gnutls_strerror(error));
    } else if (certs <= 0) {
        wrap_printf("#warning: found no CA certificates of the system");
    }
    tls_nofail(gnutls_anon_allocate_client_credentials(&tls->anon_cred));

    tls_nofail(gnutls_init(&tls->session, GNUTLS_CLIENT));
    /* the name of the server, which servers of several names need to
     * choose their certificate; an address is not one */
    const char *host = tls_host(conn);
    if (!is_address(host)) {
        tls_nofail(gnutls_server_name_set(tls->session, GNUTLS_NAME_DNS,
                                          host, strlen(host)));
    }
    /* the default priorities may come from a configuration file of the
       system, which can be missing */
    int prio = gnutls_set_default_priority(tls->session);
    if (prio < 0) {
        wrap_printf("#warning: cannot set the default TLS priorities: %s",
                    gnutls_strerror(prio));
        tls_nofail(gnutls_priority_set_direct(tls->session, "NORMAL", NULL));
    }
    tls_nofail(gnutls_credentials_set(
                   tls->session, GNUTLS_CRD_ANON, tls->anon_cred));
    tls_nofail(gnutls_credentials_set(
                   tls->session, GNUTLS_CRD_CERTIFICATE, tls->xcred));

    gnutls_certificate_set_verify_function(tls->xcred, cert_verify_callback);

    /* GnuTLS writes to the socket itself, and reads it with tls_pull */
    gnutls_transport_set_int(tls->session, conn->fd);
    gnutls_transport_ptr_t send_ptr;
    gnutls_transport_get_ptr2(tls->session, &tls->fd_ptr, &send_ptr);
    tls->fd = conn->fd;
    gnutls_transport_set_ptr2(tls->session, tls, send_ptr);
    gnutls_transport_set_pull_function(tls->session, tls_pull);
    gnutls_transport_set_pull_timeout_function(tls->session,
                                               tls_pull_timeout);
    gnutls_handshake_set_timeout(tls->session, 0); /* disable timeout */

    for (;;) {
        connsess *old_conn = current_connection;
        current_connection = conn;
        int res = gnutls_handshake(tls->session);
        current_connection = old_conn;
        if (res >= 0) {
            tls->session_ok = true;
            return true;
        }
        if (!gnutls_error_is_fatal(res))
            continue;
        handshake_failed(conn, res);
        return false;
    }
}

#else  /* ! USE_TLS */

bool tls_upgrade(struct connsess *conn, const struct tls_options *tlsopt)
{
    return false;
}

#endif  /* ! USE_TLS */

static const char f_tls[] = "--tls";

/* the options of --tls=, which the completion of the command line lists */
#ifdef USE_TLS
static const char f_no_verify[] = "no-verify";
static const char f_host[] = "host=";
const char *const tls_option_names[] = { f_no_verify, f_host, NULL };
#else
const char *const tls_option_names[] = { NULL };
#endif

#define TLSOPT_SEP ':'          /* update documentation if this changes */

/* returns false if invalid options;
   returns true and sets 'dst->use_tls' if present */
bool parse_tls_flag(struct tls_options *dst, const char **argp,
                    bool require_prefix)
{
    const char *arg = skipspace(*argp);
    if (require_prefix) {
        if (strncmp(arg, f_tls, sizeof f_tls - 1) != 0)
            return true;
        arg += sizeof f_tls - 1;
        if (*arg == '=')
            ++arg;
        else if (*arg != '\0')
            return true;
    }

#ifdef USE_TLS

    while (*arg != '\0') {
        if (strncmp(f_no_verify, arg, sizeof f_no_verify - 1) == 0) {
            arg += sizeof f_no_verify - 1;
            dst->no_verify_ca = true;
        } else if (strncmp(f_host, arg, sizeof f_host - 1) == 0) {
            arg += sizeof f_host - 1;
            const char *end = arg;
            while (*end != '\0' && *end != TLSOPT_SEP && *end != ' ')
                ++end;
            size_t len = end - arg;
            free(dst->hostname);
            dst->hostname = xmalloc(len + 1);
            memcpy(dst->hostname, arg, len);
            dst->hostname[len] = '\0';
            arg = end;
        } else {
            return false;
        }
        if (*arg == '\0')
            break;
        if (*arg != TLSOPT_SEP)
            return false;
        ++arg;
    }

    dst->use_tls = true;
    return true;

#else  /* ! USE_TLS */

    wrap_printf("#%s is not supported in this version of powwow", f_tls);
    return true;

#endif /* ! USE_TLS */
}

const char *tlsopt_str(const struct tls_options *tlsopt)
{
    if (!tlsopt->use_tls)
        return " " NO_TLS_FLAG;

    static char *buf;
    free(buf);
    buf = xmalloc(32 + (tlsopt->hostname != NULL
                        ? strlen(tlsopt->hostname)
                        : 0));
    char *p = buf;
    p += sprintf(p, " %s", f_tls);
    char prefix = '=';
    if (tlsopt->no_verify_ca) {
        p += sprintf(p, "%cno-verify", prefix);
        prefix = TLSOPT_SEP;
    }
    if (tlsopt->hostname != NULL) {
        p += sprintf(p, "%chost=%s", prefix, tlsopt->hostname);
        prefix = TLSOPT_SEP;
    }
    return buf;
}
