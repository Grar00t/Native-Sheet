/* Minimal JSON DOM, parser and writer.
 *
 * Objects keep insertion order and allow lookup by key (linear scan; objects
 * in this program are small). Strings are UTF-8 with explicit length so they
 * may contain NUL. The parser rejects nesting deeper than 256 levels. */
#ifndef NS_JSON_H
#define NS_JSON_H

#include "ns_base.h"

typedef enum { NJ_NULL, NJ_BOOL, NJ_NUM, NJ_STR, NJ_ARR, NJ_OBJ } NsJsonType;

typedef struct NsJson {
    NsJsonType      type;
    bool            b;
    double          n;
    char           *s;
    size_t          slen;
    struct NsJson **items;
    char          **keys;
    size_t          count;
    size_t          cap;
} NsJson;

NsJson *nj_parse(const char *s, size_t len, char *err, size_t errlen);
void    nj_free(NsJson *j);
NsJson *nj_clone(const NsJson *j);
bool    nj_equal(const NsJson *a, const NsJson *b);

NsJson *nj_null(void);
NsJson *nj_bool(bool b);
NsJson *nj_num(double n);
NsJson *nj_str(const char *s);
NsJson *nj_strn(const char *s, size_t n);
NsJson *nj_arr(void);
NsJson *nj_obj(void);

NsJson     *nj_get(const NsJson *obj, const char *key);
NsJson     *nj_at(const NsJson *arr, size_t i);
double      nj_get_num(const NsJson *obj, const char *key, double def);
long long   nj_get_int(const NsJson *obj, const char *key, long long def);
bool        nj_get_bool(const NsJson *obj, const char *key, bool def);
const char *nj_get_str(const NsJson *obj, const char *key, const char *def);
double      nj_as_num(const NsJson *j, double def);
const char *nj_as_str(const NsJson *j, const char *def);

void    nj_set(NsJson *obj, const char *key, NsJson *val); /* takes ownership, replaces */
void    nj_push(NsJson *arr, NsJson *val);                 /* takes ownership */
void    nj_insert(NsJson *arr, size_t index, NsJson *val);
void    nj_remove_key(NsJson *obj, const char *key);
void    nj_remove_at(NsJson *arr, size_t index);
NsJson *nj_take_at(NsJson *arr, size_t index);              /* detaches */
NsJson *nj_ensure_obj(NsJson *obj, const char *key);
NsJson *nj_ensure_arr(NsJson *obj, const char *key);

void nj_write(NsBuf *b, const NsJson *j);
char *nj_to_string(const NsJson *j);

/* Streaming helpers for building responses without a DOM. */
void nj_write_str(NsBuf *b, const char *s, size_t len);
void nj_write_cstr(NsBuf *b, const char *s);
void nj_write_num(NsBuf *b, double n);

#endif
