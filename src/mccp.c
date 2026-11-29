/*
 *  mccp.c  --  MCCP2: decompress what the MUD sends compressed
 *
 *  Copyright (C) the powwow authors
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <arpa/telnet.h>

#include <zlib.h>

#include "defines.h"
#include "mccp.h"
#include "tcp.h"
#include "utils.h"

/*
 * a layer of the functions of a connection, on top of TCP or TLS, which
 * inflates what they read, from IAC SB COMPRESS2 IAC SE to the end of the
 * zlib stream
 */
struct mccp {
    const struct io_fns *old_fns;
    z_stream strm;
    bool more;                  /* the last inflate filled its output, and
                                 * zlib may have more without input */
    bool ended;                 /* the stream ended: the input left is
                                 * plain, for the reads to pass on */
    unsigned char in[BUFSIZE];  /* what the old functions read */
};

/* the stream ended, or the connection closes: back to the old functions */
static void mccp_end(connsess *conn)
{
    struct mccp *m = conn->mccp;
    inflateEnd(&m->strm);
    conn->fns = m->old_fns;
    conn->mccp = NULL;
    free(m);
}

/* pass on the plain bytes after the end of the stream */
static ssize_t mccp_read_ended(connsess *conn, void *buf, size_t count)
{
    struct mccp *m = conn->mccp;
    size_t n = m->strm.avail_in < count ? m->strm.avail_in : count;
    memcpy(buf, m->strm.next_in, n);
    m->strm.next_in += n;
    m->strm.avail_in -= n;
    if (m->strm.avail_in == 0)
        mccp_end(conn);
    return n;
}

/*
 * whether the stream stopped without its end: at the boundary of a block,
 * on that of a byte, before an IAC, as no block starts with 255, which has
 * a reserved type; MUME stops so on DONT COMPRESS2, and sends WONT
 */
static bool mccp_stopped(const struct mccp *m)
{
    return (m->strm.data_type & 128) != 0 && (m->strm.data_type & 7) == 0
        && m->strm.avail_in != 0 && *m->strm.next_in == IAC;
}

static ssize_t mccp_read(connsess *conn, void *buf, size_t count)
{
    struct mccp *m = conn->mccp;
    if (m->ended)
        return mccp_read_ended(conn, buf, count);

    if (m->strm.avail_in == 0 && !m->more) {
        ssize_t l = m->old_fns->read(conn, m->in, sizeof m->in);
        if (l <= 0)
            return l;
        m->strm.next_in = m->in;
        m->strm.avail_in = l;
    }

    m->strm.next_out = buf;
    m->strm.avail_out = count;
    uInt avail_in = m->strm.avail_in;
    /* a block at a time, to see where the stream stops */
    int ret;
    do {
        ret = mccp_stopped(m) ? Z_STREAM_END : inflate(&m->strm, Z_BLOCK);
    } while (ret == Z_OK && m->strm.avail_out != 0 && m->strm.avail_in != 0);
    size_t got = count - m->strm.avail_out;
    conn->mccp_in += avail_in - m->strm.avail_in;
    conn->mccp_out += got;
    m->more = m->strm.avail_out == 0;

    if (ret == Z_STREAM_END) {
        m->more = false;
        if (m->strm.avail_in == 0)
            mccp_end(conn);
        else
            m->ended = true;
        if (got == 0 && conn->mccp != NULL)
            return mccp_read_ended(conn, buf, count);
    } else if (ret != Z_OK && ret != Z_BUF_ERROR) {
        wrap_printf("#cannot decompress connection \"%s\" (MCCP): %s",
                    conn->id, m->strm.msg != NULL ? m->strm.msg
                    : "unknown error");
        errno = EINVAL;
        return -1;
    }

    /* zlib needs more input: nothing this time, but not the end */
    if (got == 0) {
        errno = EAGAIN;
        return -1;
    }
    return got;
}

static ssize_t mccp_write(connsess *conn, const void *buf, size_t count)
{
    return conn->mccp->old_fns->write(conn, buf, count);
}

static int mccp_close(connsess *conn)
{
    mccp_end(conn);
    return conn->fns->close(conn);
}

static bool mccp_can_read(connsess *conn)
{
    struct mccp *m = conn->mccp;
    return m->strm.avail_in != 0 || m->more || m->old_fns->can_read(conn);
}

static const struct io_fns mccp_io_fns = {
    .read     = mccp_read,
    .write    = mccp_write,
    .close    = mccp_close,
    .can_read = mccp_can_read
};

bool mccp_ratio(const connsess *conn, double *ratio)
{
    if (conn->mccp == NULL || conn->mccp_in == 0)
        return false;
    *ratio = (double)conn->mccp_out / conn->mccp_in;
    return true;
}

void mccp_start(connsess *conn, const void *data, size_t len)
{
    assert(conn->mccp == NULL && len <= BUFSIZE);

    struct mccp *m = xmalloc(sizeof *m);
    *m = (struct mccp){
        .old_fns = conn->fns
    };
    memcpy(m->in, data, len);
    m->strm.next_in = m->in;
    m->strm.avail_in = len;
    if (inflateInit(&m->strm) != Z_OK)
        syserr("cannot start decompressing (MCCP)");

    conn->mccp = m;
    conn->fns = &mccp_io_fns;
}
