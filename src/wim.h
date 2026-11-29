/* public things from wim.c */

#ifndef _WIM_H_
#define _WIM_H_

#include <stddef.h>
#include <stdint.h>

/* turn win32-input-mode of Windows Terminal on and off */
#define WIM_ON  "\033[?9001h"
#define WIM_OFF "\033[?9001l"

/* the longest start of an event kept for the next read: ESC [, six
 * numbers of up to five digits, five ; and the _ make 38 bytes */
#define WIM_PARTIAL_MAX 40

struct wim_decoder {
    char     partial[WIM_PARTIAL_MAX]; /* an event cut by a read */
    size_t   npartial;                 /* bytes in partial */
    uint32_t high;                     /* a UTF-16 high surrogate typed */
};

/*
 * turn the win32-input-mode events in the 'len' bytes read at 'buf' into
 * what a terminal sends for the keys otherwise, in place, and return how
 * many bytes there are now; 'buf' must have room for WIM_PARTIAL_MAX
 * bytes more. Other bytes, such as a paste, are kept as they are, and the
 * start of an event at the end is kept in 'dec' for the next call
 */
size_t wim_decode(struct wim_decoder *dec, char *buf, size_t len);

#endif /* _WIM_H_ */
