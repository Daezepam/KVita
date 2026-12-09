#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#include "mini_json.h"

struct MJsonPair {
    char *key;
    MJsonVal *val;
};

struct MJsonVal {
    MJsonType type;
    union {
        int boolean;
        double number;
        char *str;
        struct {
            MJsonVal **items;
            size_t count;
            size_t cap;
        } arr;
        struct {
            struct MJsonPair *pairs;
            size_t count;
            size_t cap;
        } obj;
    } u;
};

static MJsonVal *alloc_val(MJsonType t) {
    MJsonVal *v = (MJsonVal *)calloc(1, sizeof(MJsonVal));
    if (v) v->type = t;
    return v;
}

static void skip_ws(const char **p) {
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') {
        (*p)++;
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex4(const char **p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val((*p)[i]);
        if (h < 0) return -1;
        v = (v << 4) | (uint32_t)h;
    }
    *p += 4;
    *out = v;
    return 0;
}

static char *parse_string_raw(const char **p) {
    if (**p != '\"') return NULL;
    (*p)++;

    size_t cap = 64, len = 0;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;

    while (**p && **p != '\"') {
        unsigned char c = (unsigned char)**p;
        if (c == '\\') {
            (*p)++;
            char esc = **p;
            if (!esc) break;
            (*p)++;
            char decoded = esc;
            if (esc == 'n') decoded = '\n';
            else if (esc == 'r') decoded = '\r';
            else if (esc == 't') decoded = '\t';
            else if (esc == 'b') decoded = '\b';
            else if (esc == 'f') decoded = '\f';
            else if (esc == 'u') {
                uint32_t cp = 0;
                if (parse_hex4(p, &cp) == 0) {
                    // Manejar surrogate pair UTF-16 si existe
                    if (cp >= 0xD800 && cp <= 0xDBFF && (*p)[0] == '\\' && (*p)[1] == 'u') {
                        const char *save = *p;
                        *p += 2;
                        uint32_t low = 0;
                        if (parse_hex4(p, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else {
                            *p = save;
                        }
                    }
                    if (len + 6 >= cap) {
                        cap *= 2;
                        char *nb = (char *)realloc(out, cap);
                        if (!nb) { free(out); return NULL; }
                        out = nb;
                    }
                    if (cp < 0x80) {
                        out[len++] = (char)cp;
                    } else if (cp < 0x800) {
                        out[len++] = (char)(0xC0 | (cp >> 6));
                        out[len++] = (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        out[len++] = (char)(0xE0 | (cp >> 12));
                        out[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[len++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        out[len++] = (char)(0xF0 | (cp >> 18));
                        out[len++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        out[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[len++] = (char)(0x80 | (cp & 0x3F));
                    }
                    continue;
                }
            }
            if (len + 2 >= cap) {
                cap *= 2;
                char *nb = (char *)realloc(out, cap);
                if (!nb) { free(out); return NULL; }
                out = nb;
            }
            out[len++] = decoded;
        } else {
            if (len + 2 >= cap) {
                cap *= 2;
                char *nb = (char *)realloc(out, cap);
                if (!nb) { free(out); return NULL; }
                out = nb;
            }
            out[len++] = (char)c;
            (*p)++;
        }
    }

    if (**p == '\"') (*p)++;
    out[len] = '\0';
    return out;
}

static MJsonVal *parse_value(const char **p, int depth);

static MJsonVal *parse_array(const char **p, int depth) {
    (*p)++; // skip '['
    MJsonVal *arr = alloc_val(MJSON_ARRAY);
    if (!arr) return NULL;

    skip_ws(p);
    if (**p == ']') {
        (*p)++;
        return arr;
    }

    while (**p) {
        MJsonVal *elem = parse_value(p, depth + 1);
        if (!elem) {
            mjson_free(arr);
            return NULL;
        }
        if (arr->u.arr.count >= arr->u.arr.cap) {
            size_t ncap = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
            MJsonVal **ni = (MJsonVal **)realloc(arr->u.arr.items, ncap * sizeof(MJsonVal *));
            if (!ni) { mjson_free(elem); mjson_free(arr); return NULL; }
            arr->u.arr.items = ni;
            arr->u.arr.cap = ncap;
        }
        arr->u.arr.items[arr->u.arr.count++] = elem;

        skip_ws(p);
        if (**p == ',') {
            (*p)++;
            skip_ws(p);
        } else if (**p == ']') {
            (*p)++;
            return arr;
        } else {
            mjson_free(arr);
            return NULL;
        }
    }

    mjson_free(arr);
    return NULL;
}

static MJsonVal *parse_object(const char **p, int depth) {
    (*p)++; // skip '{'
    MJsonVal *obj = alloc_val(MJSON_OBJECT);
    if (!obj) return NULL;

    skip_ws(p);
    if (**p == '}') {
        (*p)++;
        return obj;
    }

    while (**p) {
        skip_ws(p);
        char *key = parse_string_raw(p);
        if (!key) {
            mjson_free(obj);
            return NULL;
        }
        skip_ws(p);
        if (**p != ':') {
            free(key);
            mjson_free(obj);
            return NULL;
        }
        (*p)++;

        MJsonVal *val = parse_value(p, depth + 1);
        if (!val) {
            free(key);
            mjson_free(obj);
            return NULL;
        }

        if (obj->u.obj.count >= obj->u.obj.cap) {
            size_t ncap = obj->u.obj.cap ? obj->u.obj.cap * 2 : 8;
            struct MJsonPair *np = (struct MJsonPair *)realloc(obj->u.obj.pairs, ncap * sizeof(struct MJsonPair));
            if (!np) { free(key); mjson_free(val); mjson_free(obj); return NULL; }
            obj->u.obj.pairs = np;
            obj->u.obj.cap = ncap;
        }
        obj->u.obj.pairs[obj->u.obj.count].key = key;
        obj->u.obj.pairs[obj->u.obj.count].val = val;
        obj->u.obj.count++;

        skip_ws(p);
        if (**p == ',') {
            (*p)++;
        } else if (**p == '}') {
            (*p)++;
            return obj;
        } else {
            mjson_free(obj);
            return NULL;
        }
    }

    mjson_free(obj);
    return NULL;
}

static MJsonVal *parse_value(const char **p, int depth) {
    if (depth > 64) return NULL;
    skip_ws(p);
    char c = **p;
    if (!c) return NULL;

    if (c == '{') return parse_object(p, depth);
    if (c == '[') return parse_array(p, depth);
    if (c == '\"') {
        char *s = parse_string_raw(p);
        if (!s) return NULL;
        MJsonVal *v = alloc_val(MJSON_STRING);
        if (!v) { free(s); return NULL; }
        v->u.str = s;
        return v;
    }
    if (strncmp(*p, "true", 4) == 0) {
        *p += 4;
        MJsonVal *v = alloc_val(MJSON_BOOL);
        if (v) v->u.boolean = 1;
        return v;
    }
    if (strncmp(*p, "false", 5) == 0) {
        *p += 5;
        MJsonVal *v = alloc_val(MJSON_BOOL);
        if (v) v->u.boolean = 0;
        return v;
    }
    if (strncmp(*p, "null", 4) == 0) {
        *p += 4;
        return alloc_val(MJSON_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char *endp = NULL;
        double d = strtod(*p, &endp);
        if (endp == *p) return NULL;
        *p = endp;
        MJsonVal *v = alloc_val(MJSON_NUMBER);
        if (v) v->u.number = d;
        return v;
    }
    return NULL;
}

MJsonVal *mjson_parse(const char *text) {
    if (!text) return NULL;
    const char *p = text;
    return parse_value(&p, 0);
}

MJsonVal *mjson_parse_file(const char *path) {
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    MJsonVal *v = mjson_parse(buf);
    free(buf);
    return v;
}

void mjson_free(MJsonVal *v) {
    if (!v) return;
    if (v->type == MJSON_STRING) {
        free(v->u.str);
    } else if (v->type == MJSON_ARRAY) {
        for (size_t i = 0; i < v->u.arr.count; i++) {
            mjson_free(v->u.arr.items[i]);
        }
        free(v->u.arr.items);
    } else if (v->type == MJSON_OBJECT) {
        for (size_t i = 0; i < v->u.obj.count; i++) {
            free(v->u.obj.pairs[i].key);
            mjson_free(v->u.obj.pairs[i].val);
        }
        free(v->u.obj.pairs);
    }
    free(v);
}

MJsonType mjson_type(const MJsonVal *v) { return v ? v->type : MJSON_NULL; }
int mjson_is_object(const MJsonVal *v) { return v && v->type == MJSON_OBJECT; }
int mjson_is_array(const MJsonVal *v)  { return v && v->type == MJSON_ARRAY; }
int mjson_is_true(const MJsonVal *v)   { return v && v->type == MJSON_BOOL && v->u.boolean; }
const char *mjson_as_string(const MJsonVal *v) { return (v && v->type == MJSON_STRING) ? v->u.str : NULL; }
double mjson_as_number(const MJsonVal *v) { return (v && v->type == MJSON_NUMBER) ? v->u.number : 0.0; }
long long mjson_as_int(const MJsonVal *v) { return (v && v->type == MJSON_NUMBER) ? (long long)v->u.number : 0; }

size_t mjson_array_size(const MJsonVal *v) {
    return (v && v->type == MJSON_ARRAY) ? v->u.arr.count : 0;
}

MJsonVal *mjson_array_get(const MJsonVal *v, size_t idx) {
    if (!v || v->type != MJSON_ARRAY || idx >= v->u.arr.count) return NULL;
    return v->u.arr.items[idx];
}

MJsonVal *mjson_object_get(const MJsonVal *v, const char *key) {
    if (!v || v->type != MJSON_OBJECT || !key) return NULL;
    for (size_t i = 0; i < v->u.obj.count; i++) {
        if (strcmp(v->u.obj.pairs[i].key, key) == 0) {
            return v->u.obj.pairs[i].val;
        }
    }
    return NULL;
}

const char *mjson_object_get_str(const MJsonVal *v, const char *key) {
    return mjson_as_string(mjson_object_get(v, key));
}

long long mjson_object_get_int(const MJsonVal *v, const char *key, long long def) {
    MJsonVal *f = mjson_object_get(v, key);
    return (f && f->type == MJSON_NUMBER) ? (long long)f->u.number : def;
}

int mjson_object_get_bool(const MJsonVal *v, const char *key, int def) {
    MJsonVal *f = mjson_object_get(v, key);
    return (f && f->type == MJSON_BOOL) ? f->u.boolean : def;
}

void mjson_fputs_escaped(FILE *f, const char *str) {
    fputc('\"', f);
    if (str) {
        for (const unsigned char *p = (const unsigned char *)str; *p; p++) {
            unsigned char c = *p;
            if (c == '\"') fputs("\\\"", f);
            else if (c == '\\') fputs("\\\\", f);
            else if (c == '\n') fputs("\\n", f);
            else if (c == '\r') fputs("\\r", f);
            else if (c == '\t') fputs("\\t", f);
            else if (c < 0x20) fprintf(f, "\\u%04x", c);
            else fputc(c, f);
        }
    }
    fputc('\"', f);
}
