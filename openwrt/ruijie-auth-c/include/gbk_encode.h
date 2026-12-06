/*
 * UTF-8 to GBK encoding for credentials and the service name.
 *
 * The decoder table shipped with the protocol core is GBK-to-Unicode; this
 * builds the reverse index on first use. Four-byte GB18030 sequences are not
 * produced (the core decoder rejects them too).
 */
#ifndef RUIJIE_GBK_ENCODE_H
#define RUIJIE_GBK_ENCODE_H

#include <stddef.h>
#include <stdint.h>

/* Returns 0 on success, -1 when a rune has no two-byte GBK mapping or the
 * output buffer is too small. */
int gbk_encode(const char *text, size_t len, uint8_t *out, size_t outcap,
               size_t *outlen);
/* Error text for the last failed gbk_encode call ("encoding: invalid UTF-8"
 * or "encoding: rune not supported by encoding."). */
const char *gbk_encode_error(void);

#endif /* RUIJIE_GBK_ENCODE_H */
