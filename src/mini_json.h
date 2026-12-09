#ifndef MINI_JSON_H
#define MINI_JSON_H

#include <stddef.h>
#include <stdio.h>

typedef enum {
    MJSON_NULL = 0,
    MJSON_BOOL,
    MJSON_NUMBER,
    MJSON_STRING,
    MJSON_ARRAY,
    MJSON_OBJECT
} MJsonType;

typedef struct MJsonVal MJsonVal;

MJsonVal *mjson_parse(const char *text);
MJsonVal *mjson_parse_file(const char *path);
void      mjson_free(MJsonVal *v);

MJsonType       mjson_type(const MJsonVal *v);
int             mjson_is_object(const MJsonVal *v);
int             mjson_is_array(const MJsonVal *v);
int             mjson_is_true(const MJsonVal *v);
const char     *mjson_as_string(const MJsonVal *v);
double          mjson_as_number(const MJsonVal *v);
long long       mjson_as_int(const MJsonVal *v);

size_t          mjson_array_size(const MJsonVal *v);
MJsonVal       *mjson_array_get(const MJsonVal *v, size_t idx);

MJsonVal       *mjson_object_get(const MJsonVal *v, const char *key);
const char     *mjson_object_get_str(const MJsonVal *v, const char *key);
long long       mjson_object_get_int(const MJsonVal *v, const char *key, long long def);
int             mjson_object_get_bool(const MJsonVal *v, const char *key, int def);

// Escritura segura de cadenas escapadas en archivo JSON
void            mjson_fputs_escaped(FILE *f, const char *str);

#endif // MINI_JSON_H
