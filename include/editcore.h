#ifndef EDITCORE_H
#define EDITCORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EC_VERSION_MAJOR 0
#define EC_VERSION_MINOR 1
#define EC_VERSION_PATCH 0

/* --------------------------------------------------------------------------
 * Status codes & core value types
 * -------------------------------------------------------------------------- */

typedef enum ec_status {
    EC_OK = 0,
    EC_ERR_NOMEM = 1,
    EC_ERR_INVALID_ARG = 2,
    EC_ERR_OUT_OF_RANGE = 3,
    EC_ERR_TX_ACTIVE = 4,
    EC_ERR_NO_TX = 5,
    EC_ERR_EMPTY = 6,
    EC_ERR_NOT_FOUND = 7
} ec_status;

typedef struct ec_allocator {
    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t old_size, size_t new_size);
    void (*free)(void *ctx, void *ptr, size_t size);
    void *ctx;
} ec_allocator;

typedef struct ec_slice {
    const char *ptr;
    size_t len;
} ec_slice;

/* Half-open byte range [start, end). */
typedef struct ec_range {
    size_t start;
    size_t end;
} ec_range;

/* 0-based line index and 0-based byte offset within that line. */
typedef struct ec_pos {
    size_t line;
    size_t col;
} ec_pos;

/* Returns the default libc-backed allocator. */
ec_allocator ec_default_allocator(void);

/* --------------------------------------------------------------------------
 * UTF-8 utilities (stateless, zero-allocation)
 * -------------------------------------------------------------------------- */

/* Returns true if byte is a UTF-8 continuation byte (10xxxxxx). */
bool ec_utf8_is_cont(unsigned char byte);

/* Returns expected byte length (1..4) for lead_byte, or 0 if invalid. */
size_t ec_utf8_char_len(unsigned char lead_byte);

/* Decodes one UTF-8 codepoint at buf[0..len). Returns bytes consumed (1..4),
 * or 0 if len == 0. On malformed bytes, consumes 1 byte and writes U+FFFD. */
size_t ec_utf8_decode(const char *buf, size_t len, uint32_t *out_cp);

/* Encodes Unicode scalar value cp into out[4]. Returns bytes written (1..4),
 * or 0 if cp is out of range or a UTF-16 surrogate. */
size_t ec_utf8_encode(uint32_t cp, char out[4]);

/* Validates UTF-8 across buf[0..len). If invalid and out_err_offset != NULL,
 * stores the byte offset of the first invalid sequence. */
bool ec_utf8_validate(const char *buf, size_t len, size_t *out_err_offset);

/* Snaps offset down to the start of its UTF-8 codepoint (at most 3 bytes). */
size_t ec_utf8_align_down(const char *buf, size_t offset);

/* Steps backward from offset to the previous UTF-8 codepoint boundary. */
size_t ec_utf8_prev_boundary(const char *buf, size_t offset);

/* Steps forward from offset to the next UTF-8 codepoint boundary within len. */
size_t ec_utf8_next_boundary(const char *buf, size_t len, size_t offset);

/* Counts codepoints (including replacement steps for malformed bytes). */
size_t ec_utf8_count_codepoints(const char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* EDITCORE_H */
