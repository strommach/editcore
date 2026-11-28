#ifndef EDITCORE_HELPER_ORACLE_H
#define EDITCORE_HELPER_ORACLE_H

#include "editcore.h"

/* Trivial flat-array reference document for differential fuzz testing. */
typedef struct ec_oracle {
    char *data;
    size_t len;
    size_t cap;
} ec_oracle;

void ec_oracle_init(ec_oracle *o);
void ec_oracle_free(ec_oracle *o);
void ec_oracle_set(ec_oracle *o, const char *data, size_t len);
void ec_oracle_insert(ec_oracle *o, size_t off, const char *data, size_t len);
void ec_oracle_delete(ec_oracle *o, size_t off, size_t len);
size_t ec_oracle_line_count(const ec_oracle *o);
ec_pos ec_oracle_byte_to_pos(const ec_oracle *o, size_t off);
size_t ec_oracle_pos_to_byte(const ec_oracle *o, ec_pos pos);
ec_range ec_oracle_line_range(const ec_oracle *o, size_t line,
                              bool include_newline);

#endif /* EDITCORE_HELPER_ORACLE_H */
