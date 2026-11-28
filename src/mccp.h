/* MCCP2: decompress what the MUD sends compressed */

#ifndef _MCCP_H_
#define _MCCP_H_

#include <stddef.h>

struct connsess;

/* the telnet option COMPRESS2 */
#define TELOPT_COMPRESS2 86

/*
 * start decompressing what 'conn' reads: the 'len' bytes at 'data', at
 * most BUFSIZE, come first, before what the next reads get
 */
void mccp_start(struct connsess *conn, const void *data, size_t len);

#endif  /* _MCCP_H_ */
