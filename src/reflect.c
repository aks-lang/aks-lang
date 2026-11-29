// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "reflect.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SBuf;

static void SBufAppend(SBuf *b, const char *s) {
    if (!s) return;
    size_t sl = strlen(s);
    if (b->len + sl + 1 >= b->cap) {
        size_t ncap = (b->cap == 0) ? 256 : b->cap * 2;
        while (ncap <= b->len + sl + 1) ncap *= 2;
        b->data = (char *)realloc(b->data, ncap);
        b->cap = ncap;
    }
    memcpy(b->data + b->len, s, sl);
    b->len += sl;
    b->data[b->len] = '\0';
}

static void AppendJsonValue(SBuf *b, AKSValue v) {
    char num[64];
    switch (ValKind(v)) {
    case VALINT:
        snprintf(num, sizeof(num), "%lld", (long long)ValToInt(v));
        SBufAppend(b, num);
        break;
    case VALFLOAT:
        snprintf(num, sizeof(num), "%g", ValToFloat(v));
        SBufAppend(b, num);
        break;
    case VALBOOL:
        SBufAppend(b, ValToBool(v) ? "true" : "false");
        break;
    case VALNULL:
        SBufAppend(b, "null");
        break;
    case VALSTR: {
        AKSString *st = ValToStrPtr(v);
        SBufAppend(b, "\"");
        if (st && st->data) {
            for (size_t i = 0; st->data[i]; i++) {
                char c = st->data[i];
                if (c == '"' || c == '\\') {
                    char esc[3] = { '\\', c, '\0' };
                    SBufAppend(b, esc);
                } else if (c == '\n') {
                    SBufAppend(b, "\\n");
                } else {
                    char ch[2] = { c, '\0' };
                    SBufAppend(b, ch);
                }
            }
        }
        SBufAppend(b, "\"");
        break;
    }
    case VALARR: {
        AKSArray *arr = ValToArr(v);
        SBufAppend(b, "[");
        if (arr) {
            for (int i = 0; i < arr->count; i++) {
                if (i > 0) SBufAppend(b, ",");
                AppendJsonValue(b, arr->items[i]);
            }
        }
        SBufAppend(b, "]");
        break;
    }
    case VALSTRUCT: {
        AKSStruct *st = ValToObj(v);
        SBufAppend(b, "{");
        if (st) {
            int first = 1;
            for (int i = 0; i < st->fieldcount; i++) {
                if (!st->fieldnames[i] || st->fieldnames[i][0] == '$') continue;
                if (!first) SBufAppend(b, ",");
                first = 0;
                SBufAppend(b, "\"");
                SBufAppend(b, st->fieldnames[i]);
                SBufAppend(b, "\":");
                AppendJsonValue(b, st->fieldvals[i]);
            }
        }
        SBufAppend(b, "}");
        break;
    }
    default:
        SBufAppend(b, "null");
        break;
    }
}

AKSValue ReflectToJson(AKSValue val) {
    SBuf b = { NULL, 0, 0 };
    AppendJsonValue(&b, val);
    AKSValue res = ValStr(b.data ? b.data : "{}");
    free(b.data);
    return res;
}

static void AppendDebugValue(SBuf *b, AKSValue v) {
    char num[64];
    if (ValKind(v) == VALSTRUCT) {
        AKSStruct *st = ValToObj(v);
        SBufAppend(b, (st && st->typename) ? st->typename : "Struct");
        SBufAppend(b, " { ");
        if (st) {
            int first = 1;
            for (int i = 0; i < st->fieldcount; i++) {
                if (!st->fieldnames[i] || st->fieldnames[i][0] == '$') continue;
                if (!first) SBufAppend(b, ", ");
                first = 0;
                SBufAppend(b, st->fieldnames[i]);
                SBufAppend(b, ": ");
                AppendDebugValue(b, st->fieldvals[i]);
            }
        }
        SBufAppend(b, " }");
    } else if (ValKind(v) == VALINT) {
        snprintf(num, sizeof(num), "%lld", (long long)ValToInt(v));
        SBufAppend(b, num);
    } else if (ValKind(v) == VALFLOAT) {
        snprintf(num, sizeof(num), "%g", ValToFloat(v));
        SBufAppend(b, num);
    } else if (ValKind(v) == VALBOOL) {
        SBufAppend(b, ValToBool(v) ? "true" : "false");
    } else if (ValKind(v) == VALSTR) {
        AKSString *s = ValToStrPtr(v);
        SBufAppend(b, "\"");
        if (s && s->data) SBufAppend(b, s->data);
        SBufAppend(b, "\"");
    } else {
        SBufAppend(b, "null");
    }
}

AKSValue ReflectDebugStr(AKSValue val) {
    SBuf b = { NULL, 0, 0 };
    AppendDebugValue(&b, val);
    AKSValue res = ValStr(b.data ? b.data : "");
    free(b.data);
    return res;
}

static uint64_t HashValueFNV(AKSValue v, uint64_t h) {
    switch (ValKind(v)) {
    case VALINT: {
        int64_t x = ValToInt(v);
        for (int i = 0; i < 8; i++) {
            h ^= (uint8_t)((x >> (i * 8)) & 0xFF);
            h *= 1099511628211ULL;
        }
        break;
    }
    case VALFLOAT: {
        double d = ValToFloat(v);
        uint64_t x = 0;
        memcpy(&x, &d, 8);
        for (int i = 0; i < 8; i++) {
            h ^= (uint8_t)((x >> (i * 8)) & 0xFF);
            h *= 1099511628211ULL;
        }
        break;
    }
    case VALBOOL:
        h ^= (uint8_t)(ValToBool(v) ? 1 : 0);
        h *= 1099511628211ULL;
        break;
    case VALSTR: {
        AKSString *s = ValToStrPtr(v);
        if (s && s->data) {
            for (size_t i = 0; s->data[i]; i++) {
                h ^= (uint8_t)s->data[i];
                h *= 1099511628211ULL;
            }
        }
        break;
    }
    case VALARR: {
        AKSArray *arr = ValToArr(v);
        if (arr) {
            for (int i = 0; i < arr->count; i++) h = HashValueFNV(arr->items[i], h);
        }
        break;
    }
    case VALSTRUCT: {
        AKSStruct *st = ValToObj(v);
        if (st) {
            for (int i = 0; i < st->fieldcount; i++) {
                if (!st->fieldnames[i] || st->fieldnames[i][0] == '$') continue;
                h = HashValueFNV(st->fieldvals[i], h);
            }
        }
        break;
    }
    default:
        break;
    }
    return h;
}

AKSValue ReflectHash(AKSValue val) {
    uint64_t h = HashValueFNV(val, 14695981039346656037ULL);
    return ValInt((int64_t)(h & 0x7FFFFFFFFFFFFFFFULL));
}

static void ReflectPushByte(AKSArray *arr, uint8_t b) {
    if (!arr) return;
    if (arr->count >= arr->capacity) {
        int ncap = (arr->capacity > 0) ? arr->capacity * 2 : 16;
        AKSValue *ni = (AKSValue *)realloc(arr->items, (size_t)ncap * sizeof(AKSValue));
        if (!ni) return;
        arr->items = ni;
        arr->capacity = ncap;
    }
    arr->items[arr->count++] = ValInt((int64_t)b);
}

static void PushBytesForVal(AKSArray *arr, AKSValue v) {
    switch (ValKind(v)) {
    case VALINT: {
        int64_t x = ValToInt(v);
        for (int i = 0; i < 8; i++) ReflectPushByte(arr, (uint8_t)((x >> (i * 8)) & 0xFF));
        break;
    }
    case VALBOOL:
        ReflectPushByte(arr, ValToBool(v) ? 1 : 0);
        break;
    case VALSTR: {
        AKSString *s = ValToStrPtr(v);
        if (s && s->data) {
            for (size_t i = 0; s->data[i]; i++) ReflectPushByte(arr, (uint8_t)s->data[i]);
        }
        break;
    }
    case VALSTRUCT: {
        AKSStruct *st = ValToObj(v);
        if (st) {
            for (int i = 0; i < st->fieldcount; i++) {
                if (!st->fieldnames[i] || st->fieldnames[i][0] == '$') continue;
                PushBytesForVal(arr, st->fieldvals[i]);
            }
        }
        break;
    }
    default:
        break;
    }
}

AKSValue ReflectToBytes(AKSValue val) {
    AKSValue arr_val = ValArr(16);
    AKSArray *arr = ValToArr(arr_val);
    PushBytesForVal(arr, val);
    return arr_val;
}
