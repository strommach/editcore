#include "helper_oracle.h"

#include <stdlib.h>
#include <string.h>

void ec_oracle_init(ec_oracle *o) {
    o->data = NULL;
    o->len = 0;
    o->cap = 0;
}

void ec_oracle_free(ec_oracle *o) {
    free(o->data);
    o->data = NULL;
    o->len = 0;
    o->cap = 0;
}

static void ec_oracle_reserve(ec_oracle *o, size_t need) {
    if (need <= o->cap) {
        return;
    }
    {
        size_t ncap = o->cap == 0 ? 64 : o->cap;
        while (ncap < need) {
            ncap *= 2;
        }
        o->data = (char *)realloc(o->data, ncap);
        o->cap = ncap;
    }
}

void ec_oracle_set(ec_oracle *o, const char *data, size_t len) {
    ec_oracle_reserve(o, len);
    if (len > 0) {
        memcpy(o->data, data, len);
    }
    o->len = len;
}

void ec_oracle_insert(ec_oracle *o, size_t off, const char *data, size_t len) {
    if (len == 0) {
        return;
    }
    ec_oracle_reserve(o, o->len + len);
    if (off < o->len) {
        memmove(o->data + off + len, o->data + off, o->len - off);
    }
    memcpy(o->data + off, data, len);
    o->len += len;
}

void ec_oracle_delete(ec_oracle *o, size_t off, size_t len) {
    if (len == 0) {
        return;
    }
    if (off + len < o->len) {
        memmove(o->data + off, o->data + off + len, o->len - (off + len));
    }
    o->len -= len;
}

size_t ec_oracle_line_count(const ec_oracle *o) {
    size_t i;
    size_t lines = 1;
    for (i = 0; i < o->len; i++) {
        if (o->data[i] == '\n') {
            lines++;
        }
    }
    return lines;
}

ec_pos ec_oracle_byte_to_pos(const ec_oracle *o, size_t off) {
    size_t i;
    ec_pos p = {0, 0};
    for (i = 0; i < off; i++) {
        if (o->data[i] == '\n') {
            p.line++;
            p.col = 0;
        } else {
            p.col++;
        }
    }
    return p;
}

ec_range ec_oracle_line_range(const ec_oracle *o, size_t line,
                              bool include_newline) {
    size_t cur_line = 0;
    size_t start = 0;
    size_t i = 0;
    ec_range r = {0, 0};

    while (i < o->len && cur_line < line) {
        if (o->data[i] == '\n') {
            cur_line++;
            start = i + 1;
        }
        i++;
    }

    r.start = start;
    while (i < o->len && o->data[i] != '\n') {
        i++;
    }
    if (include_newline && i < o->len && o->data[i] == '\n') {
        i++;
    }
    r.end = i;
    return r;
}

size_t ec_oracle_pos_to_byte(const ec_oracle *o, ec_pos pos) {
    ec_range r = ec_oracle_line_range(o, pos.line, false);
    size_t llen = r.end - r.start;
    return r.start + (pos.col < llen ? pos.col : llen);
}
