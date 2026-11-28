#include "ec_internal.h"

#define EC_UTF8_REPLACEMENT 0xFFFDu

bool ec_utf8_is_cont(unsigned char byte) {
    return (byte & 0xC0u) == 0x80u;
}

size_t ec_utf8_char_len(unsigned char lead_byte) {
    if (lead_byte < 0x80u) {
        return 1;
    }
    if (lead_byte >= 0xC2u && lead_byte <= 0xDFu) {
        return 2;
    }
    if (lead_byte >= 0xE0u && lead_byte <= 0xEFu) {
        return 3;
    }
    if (lead_byte >= 0xF0u && lead_byte <= 0xF4u) {
        return 4;
    }
    return 0;
}

size_t ec_utf8_decode(const char *buf, size_t len, uint32_t *out_cp) {
    unsigned char b0;
    size_t expected;
    uint32_t cp;

    if (buf == NULL || len == 0) {
        if (out_cp != NULL) {
            *out_cp = 0;
        }
        return 0;
    }

    b0 = (unsigned char)buf[0];
    if (b0 < 0x80u) {
        if (out_cp != NULL) {
            *out_cp = (uint32_t)b0;
        }
        return 1;
    }

    expected = ec_utf8_char_len(b0);
    if (expected == 0 || expected > len) {
        if (out_cp != NULL) {
            *out_cp = EC_UTF8_REPLACEMENT;
        }
        return 1;
    }

    if (expected == 2) {
        unsigned char b1 = (unsigned char)buf[1];
        if (!ec_utf8_is_cont(b1)) {
            if (out_cp != NULL) {
                *out_cp = EC_UTF8_REPLACEMENT;
            }
            return 1;
        }
        cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
        if (out_cp != NULL) {
            *out_cp = cp;
        }
        return 2;
    }

    if (expected == 3) {
        unsigned char b1 = (unsigned char)buf[1];
        unsigned char b2 = (unsigned char)buf[2];
        if (!ec_utf8_is_cont(b1) || !ec_utf8_is_cont(b2)) {
            if (out_cp != NULL) {
                *out_cp = EC_UTF8_REPLACEMENT;
            }
            return 1;
        }
        /* Reject overlong 3-byte sequences and UTF-16 surrogates. */
        if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
            if (out_cp != NULL) {
                *out_cp = EC_UTF8_REPLACEMENT;
            }
            return 1;
        }
        cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(b1 & 0x3Fu) << 6) |
             (uint32_t)(b2 & 0x3Fu);
        if (out_cp != NULL) {
            *out_cp = cp;
        }
        return 3;
    }

    /* expected == 4 */
    {
        unsigned char b1 = (unsigned char)buf[1];
        unsigned char b2 = (unsigned char)buf[2];
        unsigned char b3 = (unsigned char)buf[3];
        if (!ec_utf8_is_cont(b1) || !ec_utf8_is_cont(b2) ||
            !ec_utf8_is_cont(b3)) {
            if (out_cp != NULL) {
                *out_cp = EC_UTF8_REPLACEMENT;
            }
            return 1;
        }
        /* Reject overlong 4-byte sequences and codepoints > U+10FFFF. */
        if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 > 0x8Fu)) {
            if (out_cp != NULL) {
                *out_cp = EC_UTF8_REPLACEMENT;
            }
            return 1;
        }
        cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(b1 & 0x3Fu) << 12) |
             ((uint32_t)(b2 & 0x3Fu) << 6) | (uint32_t)(b3 & 0x3Fu);
        if (out_cp != NULL) {
            *out_cp = cp;
        }
        return 4;
    }
}

size_t ec_utf8_encode(uint32_t cp, char out[4]) {
    if (out == NULL || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return 0;
    }
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

bool ec_utf8_validate(const char *buf, size_t len, size_t *out_err_offset) {
    size_t i = 0;

    if (buf == NULL && len > 0) {
        if (out_err_offset != NULL) {
            *out_err_offset = 0;
        }
        return false;
    }

    while (i < len) {
        unsigned char b0 = (unsigned char)buf[i];
        size_t expected;
        uint32_t cp = 0;
        size_t consumed;

        if (b0 < 0x80u) {
            i++;
            continue;
        }

        expected = ec_utf8_char_len(b0);
        if (expected == 0 || i + expected > len) {
            if (out_err_offset != NULL) {
                *out_err_offset = i;
            }
            return false;
        }

        consumed = ec_utf8_decode(buf + i, len - i, &cp);
        if (consumed != expected) {
            if (out_err_offset != NULL) {
                *out_err_offset = i;
            }
            return false;
        }
        i += consumed;
    }
    return true;
}

size_t ec_utf8_align_down(const char *buf, size_t offset) {
    size_t steps = 0;
    if (buf == NULL || offset == 0) {
        return 0;
    }
    while (offset > 0 && steps < 3 && ec_utf8_is_cont((unsigned char)buf[offset])) {
        offset--;
        steps++;
    }
    return offset;
}

size_t ec_utf8_prev_boundary(const char *buf, size_t offset) {
    size_t steps = 0;
    if (buf == NULL || offset == 0) {
        return 0;
    }
    offset--;
    while (offset > 0 && steps < 3 && ec_utf8_is_cont((unsigned char)buf[offset])) {
        offset--;
        steps++;
    }
    return offset;
}

size_t ec_utf8_next_boundary(const char *buf, size_t len, size_t offset) {
    size_t step;
    if (buf == NULL || offset >= len) {
        return len;
    }
    step = ec_utf8_decode(buf + offset, len - offset, NULL);
    return offset + (step > 0 ? step : 1);
}

size_t ec_utf8_count_codepoints(const char *buf, size_t len) {
    size_t i = 0;
    size_t count = 0;
    if (buf == NULL) {
        return 0;
    }
    while (i < len) {
        size_t step = ec_utf8_decode(buf + i, len - i, NULL);
        i += (step > 0 ? step : 1);
        count++;
    }
    return count;
}
